#include <boost/uuid/random_generator.hpp>
#include <boost/uuid/uuid.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <chrono>
#include <iostream>

#include "CodeGenerator/CodeGenerator.hpp"
#include "CodeGenerator/GenerationResult.hpp"
#include "CodeGenerator/Scope/ScopeManager.hpp"
#include "CodeGenerator/Utils.hpp"

using namespace gen::utils;

namespace gen {
ast::Expr *gen::CodeGenerator::imply(ast::Expr *expr, std::string typeName,
                                     bool panic) {
  // find the type
  // find the type of the expression
  //
  // The generation here is a probe: it only learns the expression's
  // type, and the caller generates the converted expression (which
  // contains `expr`) for real afterwards. The probe must not commit
  // ownership effects -- a `$` sell inside it would mark the symbol
  // sold, and the real generation's sell would then be rejected as a
  // re-use of a sold variable. Probe with effects suppressed and the
  // ownership state restored, the same discipline Return uses for its
  // type probe, so the caller's generation is the one and only
  // effective generation of `expr`.
  asmc::File file;
  const auto ownershipBeforeProbe =
      gen::scope::ScopeManager::getInstance()->captureOwnershipState();
  const int asyncStateBeforeProbe =
      this->currentFunction() != nullptr
          ? this->currentFunction()->asyncStateCounter
          : 0;
  const bool savedSuppressLazy = this->suppressLazyMethodEmission();
  const bool savedSuppressOwnership = this->suppressOwnershipEffects();
  this->suppressLazyMethodEmission() = true;
  this->suppressOwnershipEffects() = true;
  gen::Expr exprResult;
  try {
    // The probe carries the conversion target as its type hint, the
    // same discipline DecAssign's probe uses (it probes the
    // initializer with the declared type). A hint-sensitive
    // expression -- a list literal above all -- is then typed under
    // the target's own spelling: generic instantiation identity is
    // spelling-keyed in this compiler, so an unhinted probe of
    // `[10, 20, 30]` infers the canonical i32 element type and could
    // never match the raw_buffer<int> parameter of a vector<int>
    // __from__, even though the hinted real generation produces
    // exactly that type.
    exprResult = this->GenExpr(expr, file, asmc::AUTO, typeName);
  } catch (...) {
    gen::scope::ScopeManager::getInstance()->restoreOwnershipState(
        ownershipBeforeProbe);
    if (this->currentFunction() != nullptr)
      this->currentFunction()->asyncStateCounter = asyncStateBeforeProbe;
    this->suppressOwnershipEffects() = savedSuppressOwnership;
    this->suppressLazyMethodEmission() = savedSuppressLazy;
    throw;
  }
  gen::scope::ScopeManager::getInstance()->restoreOwnershipState(
      ownershipBeforeProbe);
  if (this->currentFunction() != nullptr)
    this->currentFunction()->asyncStateCounter = asyncStateBeforeProbe;
  this->suppressOwnershipEffects() = savedSuppressOwnership;
  this->suppressLazyMethodEmission() = savedSuppressLazy;
  std::string exprType = exprResult.type;

  auto type = typeList()[typeName];
  if (type != nullptr) {
    auto cl = dynamic_cast<gen::Class *>(*type);
    if (cl != nullptr) {
      // check if the class has a function called "__from__"
      std::string fromFuncName = "__from__";
      // Implicit conversions stay infallible: a `__from__` overload that
      // returns a result (`-> Self!`) is explicit-only, so skip fallible
      // candidates and use the first infallible overload, if one exists.
      // With no infallible candidate there is no implicit conversion:
      // control falls through to the "Cannot imply type" panic below.
      //
      // Candidates are matched to the expression's type by class
      // identity, not by comparing type-name strings: both sides are
      // resolved through the type list to their registered Class, so a
      // match means "the same class", however either side happened to
      // spell it (qualified identity vs a name recorded before its
      // class finished registering). When either side does not resolve
      // to a registered class (e.g. a primitive source), fall back to
      // the name comparison.
      auto resolveClass = [this,
                           &file](const std::string &name) -> gen::Class * {
        if (name.empty())
          return nullptr;
        gen::Type **entry = typeList()[name];
        if (entry == nullptr && name.find('$') == std::string::npos &&
            name.find('<') == std::string::npos)
          entry = this->findTypeByBareName(name);
        if (entry != nullptr && *entry != nullptr)
          return dynamic_cast<gen::Class *>(*entry);
        // A generic name spelled as written in a class body (the
        // parameter type of an instantiated __from__, e.g.
        // `raw_buffer<int>`) is not a typeList key until something
        // instantiates it under that spelling. getType performs that
        // instantiation -- the same resolution DecAssign relies on for
        // declared types. Without it the identity match silently
        // depends on which spelling the source expression's type
        // happened to be produced under, and stack-produced sources
        // (whose type is the registered qualified name) never match a
        // parameter recorded in source spelling. Only generic-shaped
        // names are probed: a plain name that missed both lookups is
        // a primitive or alias, not a class, and probing it would
        // raise (and print) a spurious "type not found" alert. A
        // failed probe restores the error flag, as DecAssign's probe
        // discipline does -- alert sets it before throwing.
        if (name.find('<') != std::string::npos) {
          const bool errorFlagBeforeProbe = errorFlag();
          try {
            gen::Type **instantiated = getType(name, file);
            if (instantiated != nullptr && *instantiated != nullptr)
              return dynamic_cast<gen::Class *>(*instantiated);
          } catch (...) {
            errorFlag() = errorFlagBeforeProbe;
          }
        }
        return nullptr;
      };
      gen::Class *exprClass = resolveClass(exprType);
      ast::Function *fromFunc = nullptr;
      for (int ovl = 0; ovl <= 9; ovl++) {
        const std::string candidateName =
            ovl == 0 ? fromFuncName
                     : fromFuncName + "_ovl" + std::to_string(ovl);
        ast::Function *candidate = cl->nameTable[candidateName];
        if (candidate == nullptr)
          break;
        if (candidate->error || candidate->argTypes.size() != 1)
          continue;
        const ast::Type &paramType = candidate->argTypes[0];
        gen::Class *paramClass = resolveClass(paramType.typeName);
        if (paramClass == nullptr)
          paramClass = resolveClass(paramType.keyName);
        const bool matches = (exprClass != nullptr && paramClass != nullptr)
                                 ? exprClass == paramClass
                                 : paramType.typeName == exprType;
        if (matches) {
          fromFunc = candidate;
          break;
        }
      }
      if (fromFunc && fromFunc->returnsLocal) {
        // A `-> local Self` `__from__` produces its result in
        // caller-provided stack storage, so deliver it as a regular
        // function call, the way any local-returning function is
        // called: `publify` names the class whose name table resolves
        // the call, and `slick` marks the hidden storage argument.
        // This is the only delivery that can satisfy a `-> local`
        // return or a local binding, where a heap allocation cannot.
        ast::Call *call = new ast::Call();
        call->logicalLine = logicalLine();
        call->ident = fromFunc->ident.ident;
        call->publify = cl->Ident;
        call->slick = true;
        call->preferLocalReturn = true;
        call->Args.push(expr);
        ast::CallExpr *callExpr = new ast::CallExpr();
        callExpr->logicalLine = logicalLine();
        callExpr->call = call;
        return callExpr;
      }
      if (fromFunc && (cl->dynamic || cl->uniqueType)) {
        // Deliver the conversion the way construction is delivered for
        // unique/dynamic classes: a NewExpr whose init function is the
        // selected `__from__` overload. A plain Call to the bare name
        // `__from__` resolves nowhere outside the class, so the
        // conversion has to ride the constructor path. Non-unique
        // (shared) targets have no equivalent delivery yet and fall
        // through to the panic below, as they never used `__from__`
        // under the old lookup either.
        ast::NewExpr *newExpr = new ast::NewExpr();
        newExpr->initFuncName = fromFunc->ident.ident;
        newExpr->logicalLine = logicalLine();
        newExpr->type.typeName = typeName;
        newExpr->type.safeType = cl->safeType;
        newExpr->type.opType = asmc::Hard;
        newExpr->type.size = asmc::QWord;
        newExpr->args.push(expr);
        return newExpr;
      }
      if (!cl->dynamic && !cl->uniqueType) {
        // Shared targets are converted by their constructor, exactly as
        // under the old lookup: a plain Call named by the type. This is
        // how a function value becomes a Function (the compiler packs
        // the closure's captures into the constructor call), and it is
        // not the removed unique-class init fallback: shared classes
        // never took the NewExpr path.
        ast::Call *init = new ast::Call();
        init->logicalLine = logicalLine();
        init->ident = typeName;
        init->Args.push(expr);
        ast::CallExpr *call = new ast::CallExpr();
        call->logicalLine = logicalLine();
        call->call = init;
        return call;
      }
    }
  }
  if (panic) {
    this->alert("Cannot imply type " + typeName +
                    " from expression of type at line " +
                    std::to_string(expr->logicalLine),
                true, __FILE__, __LINE__);
  }
  return nullptr;
}
} // namespace gen
