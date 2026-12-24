#include "CodeGenerator/CodeGenerator.hpp"
#include "CodeGenerator/Scope/ScopeManager.hpp"
#include "CodeGenerator/Utils.hpp"
#include "ModuleId.hpp"

using namespace gen::utils;

namespace gen {

asmc::File *CodeGenerator::deScope(gen::Symbol &sym) {
  // if the symbol has been sold (moved) or is being returned do not clean it up
  if (sym.sold != -1 || sym.returned)
    return nullptr;

  // Heap values require ownership to be released. Stack-constructed values
  // still require their destructor, but never an af_free of stack storage.
  if (!sym.owned && !sym.needsDrop)
    return nullptr;

  // primitives do not need to be cleaned up
  if (parse::PRIMITIVE_TYPES.find(sym.type.typeName) !=
      parse::PRIMITIVE_TYPES.end())
    return nullptr;

  auto type = typeList()[sym.type.typeName];
  if (type == nullptr) {
    // The symbol's type may be spelled bare or semi-qualified
    // ("option<main$Value>" from a function's toExpr); match the
    // registered instantiation by bare-normalized name. Pure lookup:
    // cleanup never instantiates.
    const std::string wanted = moduleid::bareTypeName(sym.type.typeName);
    std::string foundIdent;
    int matches = 0;
    for (auto *entry : typeList()) {
      if (entry != nullptr && moduleid::bareTypeName(entry->Ident) == wanted &&
          entry->Ident != foundIdent) {
        type = typeList()[entry->Ident];
        foundIdent = entry->Ident;
        matches++;
      }
    }
    if (matches != 1)
      type = nullptr;
  }
  if (type == nullptr)
    return nullptr;

  auto methodLabel = [&](ast::Function *method) {
    std::string scopeName =
        method->scopeName != "global" ? method->scopeName : sym.type.typeName;
    return "pub_" + scopeName + "_" + method->ident.ident;
  };

  auto emitObjectCleanup = [&](const std::string &function) {
    auto file = new asmc::File();

    auto pushRax = new asmc::Push();
    pushRax->logicalLine = logicalLine();
    pushRax->op = registers()["%rax"]->get(asmc::QWord);
    file->text << pushRax;

    auto pushRdi = new asmc::Push();
    pushRdi->logicalLine = logicalLine();
    pushRdi->op = registers()["%rdi"]->get(asmc::QWord);
    file->text << pushRdi;

    auto pushRdx = new asmc::Push();
    pushRdx->logicalLine = logicalLine();
    pushRdx->op = registers()["%rdx"]->get(asmc::QWord);
    file->text << pushRdx;

    auto lea = new asmc::Lea();
    lea->logicalLine = logicalLine();
    lea->from = "-" + std::to_string(sym.byteMod) + "(%rbp)";
    lea->to = registers()["%rax"]->get(asmc::QWord);
    file->text << lea;

    auto load = new asmc::Mov();
    load->logicalLine = logicalLine();
    load->size = asmc::QWord;
    load->from = "(" + registers()["%rax"]->get(asmc::QWord) + ")";
    load->to = registers()["%rdi"]->get(asmc::QWord);
    file->text << load;

    // A null pointer is "no object": disposing of it must be a no-op.
    // Sink parameters can legitimately hold NULL -- optionWrapper's
    // sink overload receives NULL exactly when it produces None, and
    // its exit disposal otherwise ran the payload destructor on
    // address 0 (finding #23). Guard every lifecycle/free call this
    // cleanup emits the same way `delete nullptr` is guarded in C++.
    const std::string skipLabel =
        ".descope_null_skip_" + std::to_string(labelCount()++);
    auto *nullCheck = new asmc::Cmp();
    nullCheck->logicalLine = logicalLine();
    nullCheck->from = "$0";
    nullCheck->to = registers()["%rdi"]->get(asmc::QWord);
    nullCheck->size = asmc::QWord;
    file->text << nullCheck;

    auto *skipJump = new asmc::Je();
    skipJump->logicalLine = logicalLine();
    skipJump->to = skipLabel;
    file->text << skipJump;

    auto call = new asmc::Call();
    call->logicalLine = logicalLine();
    call->function = function;
    file->text << call;

    auto *skipTarget = new asmc::Label();
    skipTarget->logicalLine = logicalLine();
    skipTarget->label = skipLabel;
    file->text << skipTarget;

    auto popRdx = new asmc::Pop();
    popRdx->logicalLine = logicalLine();
    popRdx->op = registers()["%rdx"]->get(asmc::QWord);
    file->text << popRdx;

    auto popRdi = new asmc::Pop();
    popRdi->logicalLine = logicalLine();
    popRdi->op = registers()["%rdi"]->get(asmc::QWord);
    file->text << popRdi;

    auto popRax = new asmc::Pop();
    popRax->logicalLine = logicalLine();
    popRax->op = registers()["%rax"]->get(asmc::QWord);
    file->text << popRax;

    return file;
  };

  const bool stackObject = sym.storageOrigin == StorageOrigin::Stack;

  if (sym.transferred) {
    // A successful __transfer_to__ consumed this value: its fields
    // were moved into the destination and invalidated, so `del` (and
    // `endScope`) must not run -- they would destroy resources the
    // destination now owns, through nulled fields. Only the heap
    // shell itself remains ours to release, mirroring how a sold
    // value skips cleanup entirely.
    if (stackObject)
      return nullptr;
    if (!(*type)->uniqueType)
      return nullptr;
    return emitObjectCleanup("af_free");
  }

  // Direct constructors register their stack slots with the enclosing
  // function. That registry owns the one eventual del call.
  if (stackObject && !sym.type.isLocal)
    return nullptr;

  if (stackObject) {
    auto *classType = dynamic_cast<Class *>(*type);
    if (classType == nullptr || !sym.owned)
      return nullptr;
    // Dead-destructor elision: destruction of a trivially destructible
    // type is a no-op, so emit no call (and do not materialize the
    // destructor body just to not call it).
    if (isTriviallyDestructible(classType))
      return nullptr;
    auto *file = new asmc::File();
    ensureGenericLifecycleMethod(classType, *file);
    if (auto *destructor = classType->nameTable["del"]) {
      auto *cleanup = emitObjectCleanup(methodLabel(destructor));
      *file << *cleanup;
      delete cleanup;
    }
    return file;
  }

  if (!(*type)->uniqueType) {
    auto classType = dynamic_cast<Class *>(*type);
    if (classType == nullptr)
      return nullptr;
    auto endScope = classType->nameTable["endScope"];
    if (endScope != nullptr) {
      auto file = new asmc::File();
      ensureGenericLifecycleMethod(classType, *file);
      auto cleanup = emitObjectCleanup(methodLabel(endScope));
      *file << *cleanup;
      delete cleanup;
      return file;
    }
    // No author lifecycle: scope exit is equivalent to an explicit
    // delete -- run the (possibly synthesized) field destructor and
    // release the heap shell. This branch previously emitted nothing,
    // so every owned shared local leaked its shell, and through it the
    // fields the shell owned. Classes that manage their own lifetime
    // opt out by writing `endScope` (an empty one declares the class
    // unmanaged), exactly as before.
    auto file = new asmc::File();
    if (!isTriviallyDestructible(classType)) {
      ensureGenericMethod(classType, "del", *file);
      if (auto destructor = classType->nameTable["del"]) {
        auto cleanup = emitObjectCleanup(methodLabel(destructor));
        *file << *cleanup;
        delete cleanup;
      }
    }
    if (nameTable()["af_free"] != nullptr) {
      auto freeFile = emitObjectCleanup("af_free");
      *file << *freeFile;
      delete freeFile;
    }
    return file;
  }

  auto file = new asmc::File();

  if (auto classType = dynamic_cast<Class *>(*type)) {
    // Dead-destructor elision: skip the `del` call for a trivially
    // destructible type. The af_free below still runs -- the heap shell
    // itself is a real allocation regardless of how empty its
    // destruction is (mirrors the transferred-value path above).
    if (!isTriviallyDestructible(classType)) {
      ensureGenericLifecycleMethod(classType, *file);
      if (auto destructor = classType->nameTable["del"]) {
        delete file;
        file = emitObjectCleanup(methodLabel(destructor));
      }
    }
  }

  if (!stackObject && nameTable()["af_free"] != nullptr) {
    auto freeFile = emitObjectCleanup("af_free");
    *file << *freeFile;
    delete freeFile;
  }

  return file;
}

void CodeGenerator::pushEnv() {
  EnvState state;
  state.SymbolTable = std::move(SymbolTable());
  state.GlobalSymbolTable = std::move(GlobalSymbolTable());
  state.includedMemo = std::move(includedMemo());
  state.includedClasses = std::move(includedClasses());
  state.activeImports = std::move(activeImports());
  state.completedClassImports = std::move(completedClassImports());
  state.genericTypeConversions = std::move(genericTypeConversions());
  state.transforms = std::move(transforms());
  state.inFunction = inFunction();
  state.globalScope = globalScope();
  state.lambdaReturns = lambdaReturns();
  state.lambdaSize = lambdaSize();
  state.tempCount = tempCount();
  state.currentFunction = currentFunction();
  state.scope = scope();
  state.returnType = returnType();
  state.matchScope = matchScope();
  envStack().push_back(std::move(state));

  SymbolTable() = links::LinkedList<Symbol>();
  GlobalSymbolTable() = links::LinkedList<Symbol>();
  includedMemo() = HashMap<ast::Statement *>();
  includedClasses() = HashMap<ast::Statement *>();
  activeImports().clear();
  completedClassImports().clear();
  genericTypeConversions().clear();
  transforms().clear();
  currentFunction() = nullptr;
  inFunction() = false;
  globalScope() = false;
  scope() = nullptr;
  returnType() = ast::Type();
  lambdaReturns() = "";
  matchScope() = nullptr;
}

void CodeGenerator::popEnv() {
  if (envStack().empty())
    return;
  EnvState state = std::move(envStack().back());
  envStack().pop_back();

  SymbolTable() = std::move(state.SymbolTable);
  GlobalSymbolTable() = std::move(state.GlobalSymbolTable);
  includedMemo() = std::move(state.includedMemo);
  includedClasses() = std::move(state.includedClasses);
  activeImports() = std::move(state.activeImports);
  completedClassImports() = std::move(state.completedClassImports);
  genericTypeConversions() = std::move(state.genericTypeConversions);
  transforms() = std::move(state.transforms);
  inFunction() = state.inFunction;
  globalScope() = state.globalScope;
  lambdaReturns() = state.lambdaReturns;
  lambdaSize() = state.lambdaSize;
  tempCount() = state.tempCount;
  currentFunction() = state.currentFunction;
  scope() = state.scope;
  returnType() = state.returnType;
  matchScope() = state.matchScope;
}

} // namespace gen
