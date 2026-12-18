#include "Parser/AST/Expressions/List.hpp"

#include "ASM.hpp"
#include "CodeGenerator/CodeGenerator.hpp"
#include "CodeGenerator/Expr.hpp"
#include "CodeGenerator/Scope/ScopeManager.hpp"
#include "CodeGenerator/Utils.hpp"
#include "ModuleId.hpp"
#include "Parser/AST.hpp"
#include "Parser/Parser.hpp"

namespace ast {
List::List(links::LinkedList<lex::Token *> &tokens, parse::Parser &parser) {
  tokens.pop(); // pop the opening '['
  do {
    if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr &&
        dynamic_cast<lex::OpSym *>(tokens.peek())->Sym == ']') {
      tokens.pop(); // pop the closing ']'
      break;
    }
    auto item = parser.parseExpr(tokens);
    this->items.push_back(item);
    if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr &&
        dynamic_cast<lex::OpSym *>(tokens.peek())->Sym == ',') {
      tokens.pop(); // pop the comma
    }
  } while (true);
}

namespace {

// A list literal is a `raw_buffer::<T>` (language decision, Dec 17):
// the compiler allocates the backing store at exact capacity, constructs
// each element in its final slot, and wraps the allocation in a
// raw_buffer: the shell is default-constructed and takes the backing
// through its `__adopt__` compiler-contract method. Collections convert
// from the buffer at typed boundaries through their `__from__`
// overloads.
//
// Between the allocation and the wrap, the partially built buffer is
// owned by nobody: raw_buffer by design does not track live slots, so
// its own destructor cannot clean up a half-built literal. The window
// is covered by cleanup nodes registered on the enclosing function's
// stack-cleanup list -- the same runtime list that carries stack
// objects' destructors, walked by every return path (including the
// early return a bubbled `!` expands to):
//
//   * one node whose destructor is `af_free` itself, registered first
//     so it runs last, releasing the backing store;
//   * for unique element types, one node per constructed element,
//     carrying the element class's `del` and the element's slot
//     address, so the constructed prefix is destroyed in reverse
//     construction order before the backing is freed.
//
// Once the raw_buffer shell exists it owns the backing (and its own
// registered cleanup owns the shell), so every window node is disabled
// before the wrap is generated. Panics need no coverage here: a panic
// exits the process without running any destructor, for any value in
// the language.
//
// emitWindowNodeRegistration links a reserved node into the current
// cleanup frame's list. The object address arrives in %rax; the
// destructor is named by its link symbol. This mirrors
// CodeGenerator::emitStackCleanupRegistration, which can only register
// frame slots -- a literal's elements live in a heap allocation, so
// their addresses are runtime values.
void emitWindowNodeRegistration(gen::CodeGenerator &generator, asmc::File &file,
                                const gen::CodeGenerator::StackCleanup &cleanup,
                                const std::string &destructorSymbol,
                                int logicalLine) {
  const int headOffset = generator.stackCleanupHeadOffset();
  const std::string rax = generator.registers()["%rax"]->get(asmc::QWord);
  const std::string rcx = generator.registers()["%rcx"]->get(asmc::QWord);
  auto movTo = [&](const std::string &from, const std::string &to) {
    auto *mov = new asmc::Mov();
    mov->logicalLine = logicalLine;
    mov->size = asmc::QWord;
    mov->from = from;
    mov->to = to;
    file.text << mov;
  };
  auto *push = new asmc::Push();
  push->logicalLine = logicalLine;
  push->op = rax;
  file.text << push;
  auto *leaNode = new asmc::Lea();
  leaNode->logicalLine = logicalLine;
  leaNode->from = "-" + std::to_string(cleanup.nodeOffset) + "(%rbp)";
  leaNode->to = rax;
  file.text << leaNode;
  movTo("-" + std::to_string(headOffset) + "(%rbp)", rcx);
  movTo(rcx, "(" + rax + ")");
  auto *pop = new asmc::Pop();
  pop->logicalLine = logicalLine;
  pop->op = rcx;
  file.text << pop;
  movTo(rcx, "8(" + rax + ")");
  auto *leaDtor = new asmc::Lea();
  leaDtor->logicalLine = logicalLine;
  leaDtor->from = destructorSymbol + "(%rip)";
  leaDtor->to = rcx;
  file.text << leaDtor;
  movTo(rcx, "16(" + rax + ")");
  movTo(rax, "-" + std::to_string(headOffset) + "(%rbp)");
}

// Disable a window node now that the raw_buffer shell owns what it
// protected: zeroing the node's destructor slot is the transfer the
// cleanup machinery already defines for consumed stack objects.
void emitWindowNodeDisable(gen::CodeGenerator &generator, asmc::File &file,
                           const gen::CodeGenerator::StackCleanup &cleanup) {
  gen::Expr marker;
  marker.stackCleanupNodeOffset = cleanup.nodeOffset;
  file << generator.emitStackCleanupTransfer(marker);
}

// The address of element `index`'s slot: head + index * elementSize, as
// an expression. Pure (a variable read and an add), so it may be
// generated wherever the address is needed.
ast::Compound *slotAddress(const std::string &headName, std::int64_t offset,
                           int logicalLine) {
  auto *addr = new ast::Compound();
  addr->logicalLine = logicalLine;
  addr->op = ast::Plus;
  auto *head = new ast::Var();
  head->logicalLine = logicalLine;
  head->Ident = headName;
  addr->expr1 = head;
  auto *off = new ast::IntLiteral();
  off->logicalLine = logicalLine;
  off->val = offset;
  addr->expr2 = off;
  return addr;
}

ast::Var *headVariable(const std::string &headName, int logicalLine) {
  auto *var = new ast::Var();
  var->logicalLine = logicalLine;
  var->Ident = headName;
  return var;
}

} // namespace

gen::GenerationResult const
List::generateExpression(gen::CodeGenerator &generator, asmc::Size size,
                         std::string typeHint) {
  asmc::File file;
  auto *scopeManager = gen::scope::ScopeManager::getInstance();

  // The element type comes from the contextual type hint when one is
  // present (the text between the hint's angle brackets, whatever
  // collection the hint names -- the literal itself is always a
  // raw_buffer), otherwise from the first element. An empty literal
  // without a hint remains an error, with its historical message.
  //
  // A hint with no angle brackets is not a collection hint at all: it
  // reaches a literal when an overload probe or a conversion probe
  // tests the literal against an unrelated parameter (vector's
  // `init(usize)` overload is the standing example -- probing a
  // literal against it used to raise this alert, and the alert's
  // error flag poisoned the whole construction even when the
  // raw_buffer conversion would have succeeded). Infer the element
  // type and let the caller's assignability check judge the pairing.
  std::string type = typeHint;
  if (!typeHint.empty() && typeHint != "let" &&
      typeHint.find('<') != std::string::npos) {
    auto start = typeHint.find('<') + 1;
    auto end = typeHint.rfind('>');
    if (end == std::string::npos || start >= end) {
      generator.alert("Vector type hint given: `" + typeHint +
                      "` is unintelligible for a vector type.");
    }
    type = typeHint.substr(start, end - start);
  } else {
    if (this->items.empty()) {
      generator.alert(
          "List is empty, cannot determine the type of an empty list, please "
          "provide an explicit type.");
    }
    // Probe the first element's type with ownership state captured and
    // restored: the probe must not consume a sell or commit any other
    // ownership effect (the discipline InferExprType's callers use).
    const auto ownershipBeforeProbe = scopeManager->captureOwnershipState();
    const int asyncBeforeProbe =
        generator.currentFunction() != nullptr
            ? generator.currentFunction()->asyncStateCounter
            : 0;
    type = generator.InferExprType(
        static_cast<ast::Expr *>(ast::deepCopy(this->items[0])));
    scopeManager->restoreOwnershipState(ownershipBeforeProbe);
    if (generator.currentFunction() != nullptr)
      generator.currentFunction()->asyncStateCounter = asyncBeforeProbe;
  }

  // Concretize the one inferred type that is not a storable element
  // type: an integer literal's inferred type is the provenance marker
  // `number`, and everywhere else in the compiler a value of literal
  // provenance is treated as i32, so the literal follows. Every other
  // spelling is kept exactly as determined -- generic instantiation
  // identity in this compiler is spelling-keyed, and the literal must
  // mint the same raw_buffer class the site's own types name (the
  // hint's spelling at a hinted site, the element's declared spelling
  // at an inferred one), exactly as a hand-written raw_buffer
  // construction with that spelling would.
  if (type == "number")
    type = "i32";

  // Resolve the element type to its storage discipline. The element
  // size is the size raw_buffer itself records for T: the primitive
  // width, or the class layout size a type name evaluates to as an
  // integer (raw_buffer's `T as int`), so slot offsets here always
  // agree with the buffer's own type_size.
  const bool primitiveElement =
      parse::PRIMITIVE_TYPES.find(type) != parse::PRIMITIVE_TYPES.end();
  gen::Class *elementClass = nullptr;
  int elementSize = 0;
  if (primitiveElement) {
    elementSize = parse::PRIMITIVE_TYPES[type];
  } else {
    gen::Type **entry = generator.getType(type, file);
    if (entry == nullptr && type.find('$') == std::string::npos &&
        type.find('<') == std::string::npos)
      entry = generator.findTypeByBareName(type);
    gen::Type *elementType = entry == nullptr ? nullptr : *entry;
    if (elementType == nullptr)
      generator.alert("List element type `" + type + "` not found", true,
                      __FILE__, __LINE__);
    elementClass = dynamic_cast<gen::Class *>(elementType);
    if (elementClass != nullptr) {
      if (elementClass->SymbolTable.head != nullptr)
        elementSize = elementClass->SymbolTable.head->data.byteMod;
      else if (auto *unionType = dynamic_cast<gen::Union *>(elementClass))
        elementSize = unionType->largestSize + 4;
      else
        elementSize = elementClass->instanceSize;
    } else {
      elementSize = elementType->size;
    }
  }
  const bool uniqueElement =
      elementClass != nullptr && elementClass->uniqueType;

  const std::size_t count = this->items.size();

  // The backing store: one exact-fit heap allocation (NULL for an
  // empty literal, matching raw_buffer's zero-capacity shape), held in
  // a hidden frame slot for the duration of the construction.
  const std::string headName =
      "$" + std::to_string(generator.tempCount()++) + "_list_head";
  const int headMod =
      scopeManager->assign(headName, ast::Type("adr", asmc::QWord), false);
  if (count > 0) {
    ast::Function *afMalloc = generator.nameTable()["af_malloc"];
    if (afMalloc == nullptr)
      generator.alert("Please import std library in order to use list "
                      "literals.\n\n -> .needs <std> \n\n",
                      true, __FILE__, __LINE__);
    auto *callMalloc = new ast::CallExpr();
    callMalloc->logicalLine = this->logicalLine;
    callMalloc->call = new ast::Call();
    callMalloc->call->logicalLine = this->logicalLine;
    callMalloc->call->ident = afMalloc->ident.ident;
    auto *bytes = new ast::IntLiteral();
    bytes->logicalLine = this->logicalLine;
    bytes->val = static_cast<std::int64_t>(count) * elementSize;
    callMalloc->call->Args.push(bytes);
    gen::Expr mallocResult = generator.GenExpr(callMalloc, file);
    auto *storeHead = new asmc::Mov();
    storeHead->logicalLine = this->logicalLine;
    storeHead->size = asmc::QWord;
    storeHead->from = mallocResult.access;
    storeHead->to = "-" + std::to_string(headMod) + "(%rbp)";
    file.text << storeHead;
  } else {
    auto *storeHead = new asmc::Mov();
    storeHead->logicalLine = this->logicalLine;
    storeHead->size = asmc::QWord;
    storeHead->from = "$0";
    storeHead->to = "-" + std::to_string(headMod) + "(%rbp)";
    file.text << storeHead;
  }

  // Arm the construction window (see the note above): the af_free node
  // is registered before any element exists, so it runs after every
  // element node. Without an active cleanup frame (a literal in a
  // global initializer) there is no return path to protect, and no
  // nodes are registered.
  std::vector<gen::CodeGenerator::StackCleanup> windowNodes;
  const bool windowArmed = count > 0 && generator.stackCleanupHeadOffset() != 0;
  if (windowArmed) {
    auto freeNode = generator.registerStackCleanup(0);
    if (freeNode.nodeOffset != 0) {
      auto *loadHead = new asmc::Mov();
      loadHead->logicalLine = this->logicalLine;
      loadHead->size = asmc::QWord;
      loadHead->from = "-" + std::to_string(headMod) + "(%rbp)";
      loadHead->to = generator.registers()["%rax"]->get(asmc::QWord);
      file.text << loadHead;
      emitWindowNodeRegistration(generator, file, freeNode, "af_free",
                                 this->logicalLine);
      windowNodes.push_back(freeNode);
    }
  }

  for (std::size_t i = 0; i < count; i++) {
    ast::Expr *item = this->items[i];

    // The sink discipline for unique elements, mirrored from the
    // rvalue-argument check in Call: a bare variable is an lvalue and
    // cannot be consumed by the literal; it must be sold explicitly.
    // (This is the error a unique lvalue element produced when the
    // literal was a push_back chain.)
    if (uniqueElement) {
      auto *var = dynamic_cast<ast::Var *>(item);
      if (var != nullptr && var->Ident != "NULL" && !var->selling)
        generator.alert("Attempted to pass an lvalue (" + var->Ident +
                            ") to an rvalue",
                        true, __FILE__, __LINE__);
    }

    // Bind the element to a hidden typed temp. The binding is the
    // per-element check the push_back argument used to apply:
    // DecAssign enforces the element type's assignability and __from__
    // conversion rules, evaluates the element exactly once, and leaves
    // the value in a frame slot -- a primitive value, a heap object
    // pointer, or the address of inline stack storage.
    const std::string tempName =
        "$" + std::to_string(generator.tempCount()++) + "_list_elem";
    auto *declare = new ast::Declare();
    declare->logicalLine = this->logicalLine;
    declare->ident = tempName;
    declare->type = ast::Type(
        type, primitiveElement ? gen::utils::toSize(elementSize) : asmc::QWord);
    declare->TypeName = type;
    declare->mut = false;
    declare->readOnly = false;
    auto *bind = new ast::DecAssign();
    bind->logicalLine = this->logicalLine;
    bind->declare = declare;
    bind->expr = static_cast<ast::Expr *>(ast::deepCopy(item));
    bind->mute = false;
    file << bind->generate(generator).file;
    gen::Symbol *temp = scopeManager->get(tempName);
    if (temp == nullptr)
      generator.alert("internal error: list element temp was not registered",
                      true, __FILE__, __LINE__);

    const std::int64_t offset = static_cast<std::int64_t>(i) * elementSize;
    if (primitiveElement || elementClass == nullptr) {
      // Primitives (and pointer-sized values such as function values)
      // are stored inline: no calls, no locks, one store per element.
      gen::Expr slotAddr = generator.GenExpr(
          slotAddress(headName, offset, this->logicalLine), file);
      auto *pushAddr = new asmc::Push();
      pushAddr->logicalLine = this->logicalLine;
      pushAddr->op = slotAddr.access;
      file.text << pushAddr;
      const bool floatElement = type == "float" || type == "double";
      const asmc::Size storeSize = gen::utils::toSize(elementSize);
      auto *load = new asmc::Mov();
      load->logicalLine = this->logicalLine;
      load->size = storeSize;
      load->op = floatElement ? asmc::Float : asmc::Hard;
      load->from = "-" + std::to_string(temp->byteMod) + "(%rbp)";
      load->to = floatElement ? generator.registers()["%xmm1"]->get(storeSize)
                              : generator.registers()["%rax"]->get(storeSize);
      file.text << load;
      auto *popAddr = new asmc::Pop();
      popAddr->logicalLine = this->logicalLine;
      popAddr->op = generator.registers()["%rcx"]->get(asmc::QWord);
      file.text << popAddr;
      auto *store = new asmc::Mov();
      store->logicalLine = this->logicalLine;
      store->size = storeSize;
      store->op = floatElement ? asmc::Float : asmc::Hard;
      store->from = load->to;
      store->to = "(" + generator.registers()["%rcx"]->get(asmc::QWord) + ")";
      file.text << store;
    } else if (uniqueElement) {
      // Unique elements move: the element's own __transfer_to__
      // protocol writes it into its final slot and invalidates the
      // source husk, exactly as raw_buffer.write's sink overload does.
      const bool consumable =
          temp->owned ||
          (temp->storageOrigin == gen::StorageOrigin::Stack && temp->needsDrop);
      if (!consumable)
        generator.alert("Attempted to pass an lvalue (" + item->toString() +
                            ") to an rvalue",
                        true, __FILE__, __LINE__);
      auto *transfer = new ast::CallExpr();
      transfer->logicalLine = this->logicalLine;
      transfer->call = new ast::Call();
      transfer->call->logicalLine = this->logicalLine;
      transfer->call->ident = tempName;
      transfer->call->modList.push("__transfer_to__");
      transfer->call->Args.push(
          slotAddress(headName, offset, this->logicalLine));
      generator.GenExpr(transfer, file);
      // The transfer consumed the temp. If the temp was a stack
      // object, its own cleanup node would destroy the husk at scope
      // exit; disable it, as Call does for stack values it consumes.
      // A heap temp's husk is released by its binding's descope, which
      // the transfer marking reduces to the shell free.
      temp = scopeManager->get(tempName);
      if (temp != nullptr && temp->stackCleanupNodeOffset != 0) {
        gen::Expr marker;
        marker.stackCleanupNodeOffset = temp->stackCleanupNodeOffset;
        file << generator.emitStackCleanupTransfer(marker);
      }
      // Register the constructed slot with the window: if a later
      // element bubbles, this element is destroyed in place.
      if (windowArmed) {
        generator.ensureGenericLifecycleMethod(elementClass, file);
        auto *del = elementClass->nameTable["del"];
        if (del != nullptr) {
          const std::string scopeName =
              del->scopeName != "global" ? del->scopeName : elementClass->Ident;
          auto node = generator.registerStackCleanup(0);
          if (node.nodeOffset != 0) {
            gen::Expr slotAddr = generator.GenExpr(
                slotAddress(headName, offset, this->logicalLine), file);
            if (slotAddr.access !=
                generator.registers()["%rax"]->get(asmc::QWord)) {
              auto *toRax = new asmc::Mov();
              toRax->logicalLine = this->logicalLine;
              toRax->size = asmc::QWord;
              toRax->from = slotAddr.access;
              toRax->to = generator.registers()["%rax"]->get(asmc::QWord);
              file.text << toRax;
            }
            emitWindowNodeRegistration(
                generator, file, node,
                "pub_" + scopeName + "_" + del->ident.ident, this->logicalLine);
            windowNodes.push_back(node);
          }
        }
      }
    } else {
      // Shared and other class elements are byte copies of the value's
      // representation, the store raw_buffer.write performs for them.
      ast::Function *afMemcpy = generator.nameTable()["af_memcpy"];
      if (afMemcpy == nullptr)
        generator.alert("Please import std library in order to use list "
                        "literals.\n\n -> .needs <std> \n\n",
                        true, __FILE__, __LINE__);
      auto *copy = new ast::CallExpr();
      copy->logicalLine = this->logicalLine;
      copy->call = new ast::Call();
      copy->call->logicalLine = this->logicalLine;
      copy->call->ident = afMemcpy->ident.ident;
      copy->call->Args.push(slotAddress(headName, offset, this->logicalLine));
      auto *tempVar = new ast::Var();
      tempVar->logicalLine = this->logicalLine;
      tempVar->Ident = tempName;
      copy->call->Args.push(tempVar);
      auto *sizeLit = new ast::IntLiteral();
      sizeLit->logicalLine = this->logicalLine;
      sizeLit->val = elementSize;
      copy->call->Args.push(sizeLit);
      generator.GenExpr(copy, file);
    }
  }

  // The wrap: the raw_buffer shell takes ownership of the backing, so
  // the window nodes are disabled first. The shell is a direct
  // construction bound to a hidden temp -- a stack object whose
  // registered cleanup releases the backing at scope exit -- then
  // __adopt__ hands it the backing, and the temp is sold into the
  // literal's result, so a literal behaves like any other freshly
  // constructed value at bindings, returns, and sells, and converts
  // to collections through __from__ at typed boundaries.
  for (auto &node : windowNodes)
    emitWindowNodeDisable(generator, file, node);

  // The raw_buffer template registers under its module-qualified name;
  // the bare name resolves only when the user imported raw_buffer
  // directly, which a literal must not require (a vector literal in a
  // module that imports only vector is the common case). Resolve the
  // template by unique bare-name match -- the fallback NewExpr uses
  // for the same situation -- and instantiate it under the element
  // type's own spelling, so the construction below names the
  // registered instantiation directly.
  ast::Class *rawBufferTemplate = nullptr;
  {
    auto direct = generator.genericTypes().find("raw_buffer");
    if (direct != generator.genericTypes().end())
      rawBufferTemplate = direct->second;
    if (rawBufferTemplate == nullptr) {
      int matches = 0;
      for (const auto &[key, value] : generator.genericTypes()) {
        if (value == nullptr)
          continue;
        if (moduleid::bareClassName(key) == "raw_buffer" &&
            value != rawBufferTemplate) {
          rawBufferTemplate = value;
          matches++;
        }
      }
      if (matches != 1)
        rawBufferTemplate = nullptr;
    }
  }
  if (rawBufferTemplate == nullptr)
    generator.alert("Please import std library in order to use list "
                    "literals.\n\n -> .needs <std> \n\n",
                    true, __FILE__, __LINE__);
  std::string instantiatedName;
  generator.instantiateGenericClass(rawBufferTemplate, {type}, instantiatedName,
                                    file);

  // Construct the shell into a hidden temp, with capacity 0 for now
  // (__adopt__ installs the real backing next). The one-argument
  // init is used because the zero-argument direct construction does
  // not resolve (a pre-existing overload-resolution gap, present
  // with and without this change); init(0) builds the same empty
  // shell init() would.
  const std::string shellName =
      "$" + std::to_string(generator.tempCount()++) + "_list_shell";
  auto *shellDeclare = new ast::Declare();
  shellDeclare->logicalLine = this->logicalLine;
  shellDeclare->ident = shellName;
  shellDeclare->type = ast::Type(instantiatedName, asmc::QWord);
  shellDeclare->TypeName = instantiatedName;
  shellDeclare->mut = false;
  shellDeclare->readOnly = false;
  auto *shellBind = new ast::DecAssign();
  shellBind->logicalLine = this->logicalLine;
  shellBind->declare = shellDeclare;
  auto *shellConstruction = new ast::CallExpr();
  shellConstruction->logicalLine = this->logicalLine;
  shellConstruction->call = new ast::Call();
  shellConstruction->call->logicalLine = this->logicalLine;
  shellConstruction->call->ident = instantiatedName;
  auto *zeroCapacity = new ast::IntLiteral();
  zeroCapacity->logicalLine = this->logicalLine;
  zeroCapacity->val = 0;
  shellConstruction->call->Args.push(zeroCapacity);
  shellBind->expr = shellConstruction;
  shellBind->mute = false;
  file << shellBind->generate(generator).file;

  // Hand the backing over: __adopt__ sets head/capacity/type_size.
  auto *adopt = new ast::CallExpr();
  adopt->logicalLine = this->logicalLine;
  adopt->call = new ast::Call();
  adopt->call->logicalLine = this->logicalLine;
  adopt->call->ident = shellName;
  adopt->call->modList.push("__adopt__");
  adopt->call->Args.push(headVariable(headName, this->logicalLine));
  auto *capacity = new ast::IntLiteral();
  capacity->logicalLine = this->logicalLine;
  capacity->val = static_cast<std::int64_t>(count);
  adopt->call->Args.push(capacity);
  generator.GenExpr(adopt, file);

  // The literal's value is the shell, sold out of its temp: the
  // consumer (binding, argument, return) takes over its cleanup
  // exactly as it would for a sold variable. The one exception is a
  // method call directly on the literal: the extention machinery
  // rebinds the receiver to its own temp and calls the method on
  // that, and it requires a non-transferred receiver -- so with an
  // extention present, the result is the shell temp itself, whose
  // symbol carries the construction's cleanup registration for the
  // extention temp to inherit.
  auto *shellVariable = new ast::Var();
  shellVariable->logicalLine = this->logicalLine;
  shellVariable->Ident = shellName;
  gen::Expr result;
  if (this->extention != nullptr) {
    result = generator.GenExpr(shellVariable, file, size, "");
  } else {
    auto *sellShell = new ast::Buy();
    sellShell->logicalLine = this->logicalLine;
    sellShell->expr = shellVariable;
    result = generator.GenExpr(sellShell, file, size, "");
  }
  return gen::GenerationResult{
      .file = file,
      .expr = result,
  };
}
} // namespace ast
