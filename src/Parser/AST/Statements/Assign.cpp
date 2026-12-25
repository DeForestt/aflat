#include "Parser/AST/Statements/Assign.hpp"

#include "CodeGenerator/CodeGenerator.hpp"
#include "CodeGenerator/Conversions.hpp"
#include "CodeGenerator/Expr.hpp"
#include "CodeGenerator/Scope/ScopeManager.hpp"
#include "CodeGenerator/Utils.hpp"
#include "Parser/Parser.hpp"

namespace ast {
Assign::Assign(const std::string &ident,
               const links::LinkedList<ast::Expr *> &indices,
               links::LinkedList<std::string> modList,
               links::LinkedList<lex::Token *> &tokens, parse::Parser &parser) {
  this->logicalLine = lex::tokenLine(tokens.peek());
  if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr) {
    auto s2 = dynamic_cast<lex::OpSym *>(tokens.peek());
    if (s2->Sym == ':') {
      this->reference = true;
      tokens.pop();
    }
  } else if (dynamic_cast<lex::Symbol *>(tokens.peek()) != nullptr) {
    auto s2 = dynamic_cast<lex::Symbol *>(tokens.peek());
    if (s2->meta == ">") {
      this->to = true;
      tokens.pop();
    }
  }

  this->Ident = ident;
  this->modList = modList;
  this->expr = parser.parseExpr(tokens);
  this->indices = indices;
}

gen::GenerationResult const Assign::generate(gen::CodeGenerator &generator) {
  asmc::File file;
  asmc::File targetFile;
  auto checkLoans = this->modList.count > 0;
  auto resolved = generator.resolveSymbol(this->Ident, this->modList,
                                          targetFile, this->indices);

  if (!std::get<2>(resolved)) {
    generator.alert("undefined variable:" + this->Ident);
  }

  auto symbol = &std::get<1>(resolved);

  auto fin = symbol;
  auto *binding = std::get<4>(resolved);
  const std::string bindingIdent = binding == nullptr ? "" : binding->symbol;
  auto var = dynamic_cast<ast::Var *>(this->expr);

  // Assignment to a property invokes its setter before considering replacement
  // of the object, including when a decorator is embedded as a local field.
  // Constructor/default-field initialization must still initialize storage.
  if (symbol->symbol != "my" && !this->override && !this->to) {
    auto *entry = generator.findType(symbol->type.typeName, file);
    auto *cl = entry == nullptr ? nullptr : dynamic_cast<gen::Class *>(*entry);
    if (cl != nullptr && cl->nameTable["_set"] != nullptr) {
      ast::Call setter;
      setter.ident = this->Ident;
      setter.modList = this->modList;
      setter.modList << "_set";
      setter.logicalLine = this->logicalLine;
      setter.Args.push(this->expr);
      file << generator.GenSTMT(&setter);
      return {file, std::nullopt};
    }
  }

  // A local field is embedded object storage rather than a pointer-sized
  // field. Moving a class value into it must let the source lay out its full
  // state (and invalidate itself), not overwrite the first word of storage.
  if (symbol->local) {
    if (!symbol->mutable_ && !this->override)
      generator.alert("cannot assign to immutable " + symbol->symbol);
    if (this->reference || this->to)
      generator.alert("cannot assign a reference to local field `" +
                      this->Ident + "." + this->modList.peek() + "`");
    // Initialize embedded storage directly. In particular, lowered class
    // decorators must not allocate a temporary heap wrapper just to copy it
    // into their containing object.
    auto *constructor = dynamic_cast<ast::NewExpr *>(this->expr);
    if (this->override && constructor != nullptr &&
        constructor->templateTypes.empty()) {
      auto *entry = generator.getType(constructor->type.typeName, file);
      auto *constructed =
          entry == nullptr ? nullptr : dynamic_cast<gen::Class *>(*entry);
      auto *fieldEntry = generator.getType(symbol->type.typeName, file);
      if (constructed != nullptr && fieldEntry != nullptr &&
          *fieldEntry == constructed) {
        if (constructed->nameTable[constructor->initFuncName] != nullptr) {
          ast::Call init;
          init.logicalLine = this->logicalLine;
          init.ident = this->Ident;
          init.modList = this->modList;
          init.modList.push(constructor->initFuncName);
          init.Args = constructor->args;
          ast::CallExpr initExpr;
          initExpr.logicalLine = this->logicalLine;
          initExpr.call = &init;
          // The result aliases the field; it is not a discarded owned value.
          generator.GenExpr(&initExpr, file);
        }
        return {file, std::nullopt};
      }
    }
    if (var == nullptr) {
      // Calls and other owned rvalues need a binding before they can become a
      // transfer receiver. The binding is released below just like an
      // explicitly named source variable.
      auto *temporary = new ast::DecAssign();
      temporary->logicalLine = this->logicalLine;
      temporary->declare = new ast::Declare();
      temporary->declare->logicalLine = this->logicalLine;
      temporary->declare->ident =
          "$" + std::to_string(generator.tempCount()++) + "_local_transfer";
      temporary->declare->type = ast::Type("let", asmc::AUTO);
      temporary->declare->mut = false;
      temporary->expr = this->expr;
      temporary->mute = false;
      file << generator.GenSTMT(temporary);

      // Constructor results are heap wrappers even for non-unique classes.
      // This internal binding owns the wrapper until the transfer releases it.
      if (auto *temporarySymbol = gen::scope::ScopeManager::getInstance()->get(
              temporary->declare->ident))
        temporarySymbol->owned = true;

      auto *temporaryVar = new ast::Var();
      temporaryVar->logicalLine = this->logicalLine;
      temporaryVar->Ident = temporary->declare->ident;

      ast::Assign transferAssignment;
      transferAssignment.logicalLine = this->logicalLine;
      transferAssignment.Ident = this->Ident;
      transferAssignment.modList = this->modList;
      transferAssignment.indices = this->indices;
      transferAssignment.expr = temporaryVar;
      transferAssignment.override = this->override;
      file << generator.GenSTMT(&transferAssignment);
      return {file, std::nullopt};
    }

    // The field's type may be spelled bare (a contract type named in
    // an annotation, resolved in another module); go through getType
    // so it resolves to the qualified identity.
    auto *fieldEntry = generator.getType(symbol->type.typeName, file);
    auto *fieldClass = fieldEntry == nullptr
                           ? nullptr
                           : dynamic_cast<gen::Class *>(*fieldEntry);
    if (fieldClass == nullptr)
      generator.alert("assignment to local field `" + this->Ident + "." +
                      this->modList.peek() +
                      "` requires a class with `__transfer_to__`");

    auto sourceResolved = generator.resolveSymbol(
        var->Ident, var->modList, file, links::LinkedList<ast::Expr *>());
    if (!std::get<2>(sourceResolved))
      generator.alert("undefined variable:" + var->Ident);
    auto *source = &std::get<1>(sourceResolved);
    if (source->type.typeName != symbol->type.typeName)
      generator.canAssign(symbol->type, source->type.typeName,
                          "symbol of type {} cannot be assigned to type {}");
    const bool releaseSource = var->modList.count == 0 && source->owned &&
                               !generator.suppressOwnershipEffects();
    if (fieldClass->uniqueType && var->modList.count == 0 && !source->owned)
      generator.alert("cannot transfer ownership of unowned value `" +
                      var->Ident + "`");

    auto *destination = new ast::Reference();
    destination->logicalLine = this->logicalLine;
    destination->Ident = this->Ident;
    destination->modList = this->modList;
    // The resolver already materializes an inline field as its address.
    destination->addressOf = false;

    if (fieldClass->uniqueType) {
      auto *transfer = new ast::Call();
      transfer->logicalLine = this->logicalLine;
      transfer->ident = var->Ident;
      transfer->modList = var->modList;
      transfer->modList.push("__transfer_to__");
      transfer->Args.push(destination);
      file << generator.GenSTMT(transfer);
    } else {
      auto *sourceAddress = new ast::Reference();
      sourceAddress->logicalLine = this->logicalLine;
      sourceAddress->Ident = var->Ident;
      sourceAddress->modList = var->modList;
      sourceAddress->addressOf = false;

      auto *size = new ast::IntLiteral();
      size->logicalLine = this->logicalLine;
      size->val = fieldClass->instanceSize;

      auto *copy = new ast::Call();
      copy->logicalLine = this->logicalLine;
      copy->ident = "af_memcpy";
      copy->Args.push(destination);
      copy->Args.push(sourceAddress);
      copy->Args.push(size);
      file << generator.GenSTMT(copy);
    }

    // The transfer hook has moved the source's state into the field, so
    // release the source shell without invoking `del`. A heap source owns a
    // separate wrapper that can simply be freed. A stack source has no
    // wrapper to free: disarm its frame cleanup registration instead, so
    // the emptied stack shell is not destroyed a second time at frame exit.
    if (releaseSource) {
      if (source->storageOrigin == gen::StorageOrigin::Stack) {
        gen::Expr sourceExpr;
        sourceExpr.stackCleanupNodeOffset = source->stackCleanupNodeOffset;
        file << generator.emitStackCleanupTransfer(sourceExpr);
      } else {
        auto *released = new ast::Var();
        released->logicalLine = this->logicalLine;
        released->Ident = var->Ident;
        released->selling = true;
        auto *freeCall = new ast::Call();
        freeCall->logicalLine = this->logicalLine;
        freeCall->ident = "af_free";
        freeCall->Args.push(released);
        file << generator.GenSTMT(freeCall);
      }

      // Field metadata is shared across instances, so only root bindings can
      // carry the per-value sold state.
      auto *liveSource =
          gen::scope::ScopeManager::getInstance()->get(var->Ident);
      if (liveSource != nullptr)
        liveSource->sold = this->logicalLine;
    }
    return {file, std::nullopt};
  }

  if (symbol->type.isReference && !this->override) {
    if (this->to) {
      if (!var) {
        generator.alert("A reference can only point to an lvalue");
      }
      // create a reference rather than a var
      ast::Reference *ref = new ast::Reference();
      ref->Ident = var->Ident;
      ref->modList = var->modList;
      ref->logicalLine = var->logicalLine;
      this->expr = ref;
      this->override = true; // we can set a reference even if it is const
      auto resolve =
          generator.resolveSymbol(var->Ident, var->modList, file, var->indices);
      if (!std::get<2>(resolve)) {
        generator.alert("undefined variable:" + var->Ident);
      } else {
        auto sym = &std::get<1>(resolve);
        if (!sym->mutable_ && symbol->mutable_) {
          generator.alert("A reference to the const variable " + var->Ident +
                          " cannot be assigned to a mutable variable" +
                          "it is important to keep mutability consistent");
        } else if (sym->mutable_ && symbol->mutable_) {
          gen::scope::ScopeManager::getInstance()->addAssign(sym->symbol);
        }
      }
    } else if (!(var && var->clean)) {
      this->reference = true;
    }
  }

  // check if the symbol is a class
  bool overloadedAssignment = false;
  gen::Type **t = generator.typeList()[symbol->type.typeName];
  if (t != nullptr) {
    gen::Class *cl = dynamic_cast<gen::Class *>(*t);
    if (cl != nullptr) {
      if (this->modList.count == 0 && !this->override) {
        // check if the class has an overloaded operator =
        ast::Function *func = cl->overloadTable[ast::Equ];
        if (func != nullptr) {
          // Operator lookup is keyed only by the operator kind and may return
          // any member of the overload family. Start calls at the unsuffixed
          // function so ordinary overload retry can consider every variant.
          const auto overloadSuffix = func->ident.ident.rfind("_ovl");
          if (overloadSuffix != std::string::npos) {
            const auto baseIdent = func->ident.ident.substr(0, overloadSuffix);
            if (auto *base = cl->nameTable[baseIdent])
              func = base;
          }
          // call the overloaded operator =
          ast::Var *v = new ast::Var();
          v->Ident = this->Ident;
          v->modList = this->modList;
          ast::Call *call = new ast::Call();
          call->ident = func->ident.ident;
          call->modList = this->modList;
          call->Args.push(v);
          call->Args.push(this->expr);
          call->publify = cl->Ident;
          ast::CallExpr *callExpr = new ast::CallExpr();
          callExpr->call = call;
          this->expr = callExpr;
          overloadedAssignment = true;
        };
      }
    }
  }

  asmc::Mov *mov = new asmc::Mov();
  mov->logicalLine = this->logicalLine;
  asmc::Mov *mov2 = new asmc::Mov();
  mov2->logicalLine = this->logicalLine;
  // The first generation of the right-hand side is a probe, as at the
  // other conversion sites: if the imply branch below converts it, the
  // conversion's generation is the only effective one; otherwise it is
  // generated for real just after the branch (or just before the
  // overloaded-assignment early return, which consumes the generated
  // call). Generating for real up front and again inside a conversion
  // sold a `$` right-hand side twice and ran nested calls twice.
  gen::Expr expr;
  bool rhsConverted = false;
  {
    asmc::File probeFile;
    const auto ownershipBeforeProbe =
        gen::scope::ScopeManager::getInstance()->captureOwnershipState();
    const int asyncStateBeforeProbe =
        generator.currentFunction() != nullptr
            ? generator.currentFunction()->asyncStateCounter
            : 0;
    const bool savedSuppressLazy = generator.suppressLazyMethodEmission();
    const bool savedSuppressOwnership = generator.suppressOwnershipEffects();
    generator.suppressLazyMethodEmission() = true;
    generator.suppressOwnershipEffects() = true;
    try {
      expr = generator.GenExpr(this->expr, probeFile, symbol->type.size,
                               symbol->type.typeName, symbol->type.isLocal);
    } catch (...) {
      gen::scope::ScopeManager::getInstance()->restoreOwnershipState(
          ownershipBeforeProbe);
      if (generator.currentFunction() != nullptr)
        generator.currentFunction()->asyncStateCounter = asyncStateBeforeProbe;
      generator.suppressOwnershipEffects() = savedSuppressOwnership;
      generator.suppressLazyMethodEmission() = savedSuppressLazy;
      throw;
    }
    gen::scope::ScopeManager::getInstance()->restoreOwnershipState(
        ownershipBeforeProbe);
    if (generator.currentFunction() != nullptr)
      generator.currentFunction()->asyncStateCounter = asyncStateBeforeProbe;
    generator.suppressOwnershipEffects() = savedSuppressOwnership;
    generator.suppressLazyMethodEmission() = savedSuppressLazy;
  }
  if (overloadedAssignment && !expr.owned &&
      expr.type == symbol->type.typeName) {
    // A mutating assignment operator may return a loan for chaining. That
    // loan does not replace the receiver's owning binding or its cleanup.
    if (!fin->mutable_ || fin->readOnly)
      generator.alert("cannot assign to immutable " + fin->symbol);
    expr = generator.GenExpr(this->expr, file, symbol->type.size,
                             symbol->type.typeName, symbol->type.isLocal);
    gen::scope::ScopeManager::getInstance()->addAssign(fin->symbol);
    return {file, std::nullopt};
  }
  if (symbol->type.isLocal && expr.storageOrigin != gen::StorageOrigin::Stack)
    generator.alert("a local binding requires a stack-local value", true,
                    __FILE__, __LINE__);

  auto *fieldType = generator.typeList()[symbol->type.typeName];
  const int fieldDepth =
      this->modList.count -
      (generator.nameSpaceTable().contains(this->Ident) ? 1 : 0);
  const bool assignsOwnershipBearingField =
      fieldDepth > 0 && !symbol->type.isReference && !symbol->type.isLoan &&
      fieldType != nullptr && dynamic_cast<gen::Class *>(*fieldType) != nullptr;
  const auto *sourceVar = dynamic_cast<ast::Var *>(this->expr);
  const bool assignsNull = sourceVar != nullptr && sourceVar->Ident == "NULL" &&
                           sourceVar->modList.count == 0;
  auto *sourceType = generator.typeList()[expr.type];
  const bool plainOwnershipBearingLvalue =
      sourceVar != nullptr && !assignsNull && sourceType != nullptr &&
      dynamic_cast<gen::Class *>(*sourceType) != nullptr;
  // The expr.owned correction for a plain lvalue is applied where the
  // effective expression is settled (after the conversion branch below):
  // the probe expression above is discarded when the right-hand side is
  // generated for real, so clearing owned here would lose it.

  // Integer assignments route through the conversion classifier (as
  // declarations do): a literal source is judged by value, a typed
  // integer source by range, and a lossless widening emits a real
  // extension in the store sequence below.
  gen::utils::ConversionKind assignConversion =
      gen::utils::ConversionKind::NotConvertible;
  const gen::utils::IntTypeInfo *assignSrcInfo = nullptr;
  const gen::utils::IntTypeInfo *assignDstInfo =
      gen::utils::classifiableIntType(symbol->type.typeName);
  if ((!this->reference || symbol->type.isReference) &&
      assignDstInfo != nullptr) {
    std::int64_t literalValue = 0;
    if (gen::utils::integerLiteralValue(this->expr, literalValue)) {
      if (!gen::utils::literalFits(literalValue, *assignDstInfo) &&
          !(assignDstInfo->widthBytes == 8 &&
            gen::utils::longLiteralSource(this->expr)))
        generator.alert(gen::utils::literalRangeDiagnostic(
                            literalValue, symbol->type.typeName),
                        true, __FILE__, __LINE__);
      assignConversion = gen::utils::ConversionKind::LiteralFits;
    } else if ((assignSrcInfo = gen::utils::classifiableIntType(expr.type)) !=
               nullptr) {
      assignConversion =
          gen::utils::classifyConversion(*assignSrcInfo, *assignDstInfo);
      if (assignConversion == gen::utils::ConversionKind::CheckedRequired)
        generator.alert(gen::utils::implicitConversionDiagnostic(
                            expr.type, symbol->type.typeName),
                        true, __FILE__, __LINE__);
    } else if (expr.type == "number" && expr.op != asmc::Float) {
      // A computed value of literal provenance has i32 provenance (see
      // DecAssign): classify it as i32 so a widening assignment
      // sign-extends it instead of storing a partial width.
      assignSrcInfo = gen::utils::intTypeInfo("i32");
      const gen::utils::ConversionKind asI32 =
          gen::utils::classifyConversion(*assignSrcInfo, *assignDstInfo);
      if (asI32 == gen::utils::ConversionKind::Lossless ||
          asI32 == gen::utils::ConversionKind::Identity)
        assignConversion = asI32;
      else
        assignSrcInfo = nullptr;
    }
  }

  if (!this->reference || symbol->type.isReference) {
    if (assignConversion == gen::utils::ConversionKind::NotConvertible &&
        !generator.canAssign(symbol->type, expr.type,
                             "symbol of type {} cannot be assigned to type {}",
                             false, false)) {
      auto *implied = generator.imply(this->expr, symbol->type.typeName, false);
      if (implied == nullptr)
        // No implicit conversion exists: surface this site's own
        // cannot-assign diagnostic, as the panicking canAssign did
        // before the imply attempt was possible here.
        generator.canAssign(symbol->type, expr.type,
                            "symbol of type {} cannot be assigned to type {}");
      if (implied != nullptr) {
        auto prev = expr;
        expr = generator.GenExpr(implied, file);
        expr.adoptImmutableRequirement(prev);
        rhsConverted = true;
      }
    }
  }

  if (!rhsConverted) {
    // No conversion: the probe above committed nothing, so generate
    // the right-hand side for real now -- its only effective
    // generation. A plain class-typed lvalue aliases its source; it
    // does not transfer ownership to the target.
    expr = generator.GenExpr(this->expr, file, symbol->type.size,
                             symbol->type.typeName, symbol->type.isLocal);
    if (plainOwnershipBearingLvalue)
      expr.owned = false;
  }

  // Reassignment replaces the value an owning local or an owning
  // field currently holds. That replaced value must be destroyed
  // exactly once -- the same destruction scope exit would have run
  // for it -- or every reassignment leaks it (one block per
  // reassignment for every owned kind: unique class, unique union,
  // option, result, shared class). The old pointer is staged in a
  // hidden slot before the store and destroyed after it, so a
  // right-hand side that reads the target still sees the old value.
  // A runtime pointer comparison after the store skips the
  // destruction when the stored value IS the old value
  // (self-assignment, or assignment of an alias of the same object),
  // where destroying would kill the value the target now holds.
  // Bare declarations of owned kinds zero their slot at declaration
  // (see Declare), so a first assignment on a path where the target
  // was never assigned reads a NULL "old value" and destroys
  // nothing, even though the ownership flags are generation-ordered
  // across sibling branches.
  // Construction-time initialization (override), reference rebinding,
  // and element stores are excluded; their targets hold no live
  // owned value to replace.
  gen::Symbol destroyOldState;
  asmc::File *destroyOldFile = nullptr;
  std::string destroyOldSlot;
  bool destroyOldValue = false;
  // A literal self-assignment (`x = x`) of an owning local stores
  // the same object back: the runtime guard below skips the
  // destruction, and the ownership state must also be preserved --
  // the plain-lvalue correction would otherwise strip ownership
  // from the target and leak the shell at scope exit.
  const auto *rhsPlainVar = dynamic_cast<ast::Var *>(this->expr);
  const bool selfAssign = rhsPlainVar != nullptr && !rhsPlainVar->selling &&
                          rhsPlainVar->Ident == this->Ident &&
                          rhsPlainVar->modList.count == 0 && fieldDepth == 0 &&
                          !rhsConverted;
  const bool replaceEligible =
      !this->override && !this->reference && !this->to &&
      this->indices.count == 0 && !overloadedAssignment &&
      !symbol->type.isReference && !symbol->type.isLoan;
  if (replaceEligible && fieldDepth == 0 && this->Ident != "my") {
    // Root local: the live scope binding carries the current
    // ownership state. (A global target is not found here; globals
    // are corporately owned for the program's duration.)
    gen::Symbol *live =
        bindingIdent.empty()
            ? nullptr
            : gen::scope::ScopeManager::getInstance()->get(bindingIdent);
    if (live != nullptr && live->storageOrigin != gen::StorageOrigin::Stack &&
        (live->owned || live->needsDrop) && live->sold == -1 &&
        !live->returned) {
      ast::Type slotType(symbol->type.typeName, asmc::QWord);
      const int offset =
          gen::scope::ScopeManager::getInstance()->assign("", slotType, false);
      destroyOldState = *live;
      destroyOldState.byteMod = offset;
      destroyOldFile = generator.deScope(destroyOldState);
      if (destroyOldFile != nullptr) {
        destroyOldSlot = "-" + std::to_string(offset) + "(%rbp)";
        destroyOldValue = true;
      }
    }
  } else if (replaceEligible && fieldDepth > 0 && !symbol->local) {
    // Owning field of unique type: the field owns whatever it
    // points at. Instance storage is zero-initialized, so the
    // replaced value is NULL (which the emitted cleanup skips) or a
    // live owned object. Shared-typed fields follow the shared
    // lifecycle model (hand-written endScope) and are not destroyed
    // here.
    auto *fieldEntry = generator.typeList()[symbol->type.typeName];
    auto *fieldClass = fieldEntry == nullptr
                           ? nullptr
                           : dynamic_cast<gen::Class *>(*fieldEntry);
    if (fieldClass != nullptr && fieldClass->uniqueType) {
      ast::Type slotType(symbol->type.typeName, asmc::QWord);
      const int offset =
          gen::scope::ScopeManager::getInstance()->assign("", slotType, false);
      destroyOldState = *symbol;
      destroyOldState.byteMod = offset;
      destroyOldState.owned = true;
      destroyOldState.needsDrop = false;
      destroyOldState.storageOrigin = gen::StorageOrigin::Heap;
      destroyOldState.sold = -1;
      destroyOldState.returned = false;
      destroyOldState.transferred = false;
      destroyOldFile = generator.deScope(destroyOldState);
      if (destroyOldFile != nullptr) {
        destroyOldSlot = "-" + std::to_string(offset) + "(%rbp)";
        destroyOldValue = true;
      }
    }
  }

  if (assignsOwnershipBearingField && !expr.owned && !assignsNull) {
    generator.alert("cannot bind unowned value of type `" + expr.type +
                        "` to ownership-bearing field `" + this->Ident + "." +
                        this->modList.peek() + "`",
                    true, __FILE__, __LINE__);
  }

  if (symbol->declarationScope >= 0)
    generator.validateLoanAssignment(expr, *fin);

  if (expr.requiresImmutableBinding && !symbol->readOnly) {
    auto source = expr.immutableBindingSource.empty()
                      ? std::string("this expression")
                      : expr.immutableBindingSource;
    generator.alert("value produced by `" + source +
                        "` must be bound to an immutable symbol",
                    true, __FILE__, __LINE__);
  }

  mov->op = expr.op;
  mov2->op = expr.op;
  mov->size = expr.size;
  mov2->size = expr.size;
  mov2->from = expr.access;

  if (expr.op == asmc::Float)
    mov2->to = generator.registers()["%xmm0"]->get(expr.size);
  else
    mov2->to = generator.registers()["%rbx"]->get(expr.size);
  mov->from = mov2->to;

  this->modList.invert();

  asmc::Size size;
  std::string output = std::get<0>(resolved);
  asmc::Pop *pop = nullptr;
  if (this->indices.count > 0) {
    // Index expressions can overwrite the RHS scratch register or call a
    // function. Keep the value in the frame until the target is resolved.
    ast::Type savedType(expr.type, expr.size);
    savedType.opType = expr.op;
    const int offset =
        gen::scope::ScopeManager::getInstance()->assign("", savedType, false);
    const std::string saved = "-" + std::to_string(offset) + "(%rbp)";
    auto *stage = new asmc::Mov(*mov2);
    file.text << stage;
    auto *save = new asmc::Mov();
    save->logicalLine = this->logicalLine;
    save->op = expr.op;
    save->size = expr.size;
    save->from = stage->to;
    save->to = saved;
    file.text << save;
    mov2->from = saved;
  }
  file << targetFile;
  if (this->reference == true) {
    //
    asmc::Mov *m1 = new asmc::Mov;
    m1->logicalLine = this->logicalLine;
    m1->from = output;
    m1->size = asmc::QWord;
    m1->to = generator.registers()["%r9"]->get(asmc::QWord);
    mov->to = "(" + generator.registers()["%r9"]->get(asmc::QWord) + ")";

    asmc::Push *push = new asmc::Push();
    push->logicalLine = this->logicalLine;
    push->size = asmc::QWord;
    push->op = generator.registers()["%r9"]->get(asmc::QWord);
    file.text << push;

    pop = new asmc::Pop();
    pop->logicalLine = this->logicalLine;
    pop->size = asmc::QWord;
    pop->op = generator.registers()["%r9"]->get(asmc::QWord);

    file.text << m1;
  } else {
    mov->to = output;
  };

  if ((!fin->mutable_ || fin->readOnly) && !this->override &&
      !(this->reference && !fin->type.isReference)) {
    generator.alert("cannot assign to immutable " + fin->symbol);
  }

  mov2->logicalLine = this->logicalLine;
  mov->logicalLine = this->logicalLine;
  const bool assignWiden =
      assignConversion == gen::utils::ConversionKind::Lossless &&
      assignSrcInfo != nullptr && assignDstInfo != nullptr &&
      assignSrcInfo->widthBytes < assignDstInfo->widthBytes;
  if (assignWiden) {
    mov->size = symbol->type.size;
    mov->from = generator.registers()["%rbx"]->get(symbol->type.size);
  }
  if (assignConversion == gen::utils::ConversionKind::LiteralFits &&
      gen::utils::sizeToInt(expr.size) >
          gen::utils::sizeToInt(symbol->type.size)) {
    // A `#` literal is generated at QWord regardless of the size hint;
    // a value that fits a narrower destination is stored at the
    // destination's width.
    mov->size = symbol->type.size;
    mov->from = generator.registers()["%rbx"]->get(symbol->type.size);
  }
  if (destroyOldValue) {
    // Stage the value being replaced before the store overwrites
    // it. %rcx is scratch here: the value being stored rides in
    // %rbx (mov2/mov below), and the field-address register (%r14)
    // stays live until the pops after the store.
    auto *saveOld = new asmc::Mov();
    saveOld->logicalLine = this->logicalLine;
    saveOld->size = asmc::QWord;
    saveOld->from = output;
    saveOld->to = generator.registers()["%rcx"]->get(asmc::QWord);
    file.text << saveOld;
    auto *stashOld = new asmc::Mov();
    stashOld->logicalLine = this->logicalLine;
    stashOld->size = asmc::QWord;
    stashOld->from = generator.registers()["%rcx"]->get(asmc::QWord);
    stashOld->to = destroyOldSlot;
    file.text << stashOld;
  }
  file.text << mov2;
  if (assignWiden)
    generator.emitIntegerExtension(file, "%rbx", *assignSrcInfo,
                                   *assignDstInfo);
  file.text << mov;
  if (destroyOldValue) {
    // Destroy the replaced value unless the store just wrote the
    // same object back (self-assignment or an alias of it): %rbx
    // still holds the value that was stored.
    const std::string skipLabel =
        ".assign_keep_" + std::to_string(generator.labelCount()++);
    auto *cmpOld = new asmc::Cmp();
    cmpOld->logicalLine = this->logicalLine;
    cmpOld->size = asmc::QWord;
    cmpOld->from = destroyOldSlot;
    cmpOld->to = generator.registers()["%rbx"]->get(asmc::QWord);
    file.text << cmpOld;
    auto *skipJump = new asmc::Je();
    skipJump->logicalLine = this->logicalLine;
    skipJump->to = skipLabel;
    file.text << skipJump;
    file << *destroyOldFile;
    delete destroyOldFile;
    destroyOldFile = nullptr;
    auto *skipTarget = new asmc::Label();
    skipTarget->logicalLine = this->logicalLine;
    skipTarget->label = skipLabel;
    file.text << skipTarget;
  }
  if (pop != nullptr) {
    file.text << pop;
  }
  file << std::get<3>(resolved);
  if (this->modList.count == 0)
    gen::scope::ScopeManager::getInstance()->addAssign(fin->symbol);

  if (this->modList.count == 0 && this->reference) {
    gen::scope::ScopeManager::getInstance()->get(fin->symbol);
  }
  const bool targetOwnsValue = expr.owned && !symbol->type.isLoan;
  const bool preserveSelfState = selfAssign && destroyOldValue;
  if (!preserveSelfState) {
    fin->owned = targetOwnsValue;
    fin->needsDrop = expr.needsDrop && !symbol->type.isLoan;
    fin->storageOrigin = expr.storageOrigin;
    fin->storageScope = expr.storageScope;
    fin->sold = -1;
  }
  // Field symbols are shared class-layout metadata, not per-instance runtime
  // bindings. Do not leak assignment ownership state into other methods or
  // instances of the class.
  if (!bindingIdent.empty() && fieldDepth == 0) {
    // Generating the right-hand side may append hidden temporaries to the
    // scope's symbol vector and invalidate the pointer returned by the first
    // resolveSymbol call. Re-resolve the root binding before mutating it.
    auto *liveBinding =
        gen::scope::ScopeManager::getInstance()->get(bindingIdent);
    if (liveBinding == nullptr) {
      liveBinding = generator.GlobalSymbolTable().search<std::string>(
          gen::utils::searchSymbol, bindingIdent);
    }
    if (liveBinding != nullptr && !preserveSelfState) {
      liveBinding->owned = targetOwnsValue;
      liveBinding->needsDrop = expr.needsDrop && !symbol->type.isLoan;
      liveBinding->storageOrigin = expr.storageOrigin;
      liveBinding->storageScope = expr.storageScope;
      liveBinding->stackObjectOffset = expr.stackObjectOffset;
      liveBinding->stackCleanupNodeOffset = expr.stackCleanupNodeOffset;
      liveBinding->sold = -1;
    }
  }

  if (generator.TypeList()[fin->type.typeName] == nullptr) {
    auto t = new ast::Type();
    t->typeName = fin->type.typeName;
    t->size = fin->type.size;
    t->fPointerArgs = fin->type.fPointerArgs;
    generator.TypeList().push(*t);
  }

  return {file, std::nullopt};
}
} // namespace ast
