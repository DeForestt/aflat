#include "Parser/AST/Statements/Return.hpp"

#include "ASM.hpp"
#include "CodeGenerator/CodeGenerator.hpp"
#include "CodeGenerator/Conversions.hpp"
#include "CodeGenerator/Scope/ScopeManager.hpp"
#include "CodeGenerator/Utils.hpp"
#include "ModuleId.hpp"
#include "Parser/AST.hpp"
#include "Parser/AST/Statements/Call.hpp"
#include "Parser/Parser.hpp"

#include <unordered_set>

namespace ast {
namespace {

bool containsLoanedUnionPayload(gen::CodeGenerator &generator,
                                const std::string &typeName,
                                std::unordered_set<std::string> &seen) {
  if (!seen.insert(typeName).second)
    return false;

  auto **entry = generator.typeList()[typeName];
  if (entry == nullptr) {
    // The same instantiation is spelled both with its qualified base
    // (Utils$option$option<...>) and with a bare one (option<...>);
    // accept a unique registered entry whose normalized name matches.
    const std::string wanted = moduleid::bareTypeName(typeName);
    int matches = 0;
    std::string foundIdent;
    for (auto *candidate : generator.typeList()) {
      if (candidate == nullptr)
        continue;
      if (moduleid::bareTypeName(candidate->Ident) == wanted &&
          candidate->Ident != foundIdent) {
        entry = generator.typeList()[candidate->Ident];
        foundIdent = candidate->Ident;
        ++matches;
      }
    }
    if (matches != 1)
      entry = nullptr;
  }
  if (entry == nullptr)
    return false;

  auto *unionType = dynamic_cast<gen::Union *>(*entry);
  if (unionType == nullptr)
    return false;

  for (const auto &alias : unionType->aliases) {
    if (!std::holds_alternative<ast::Type *>(alias.value))
      continue;
    const auto *payload = std::get<ast::Type *>(alias.value);
    if (payload->isLoan)
      return true;
    if (containsLoanedUnionPayload(generator, payload->typeName, seen))
      return true;
  }
  return false;
}

bool containsLoanedUnionPayload(gen::CodeGenerator &generator,
                                const std::string &typeName) {
  std::unordered_set<std::string> seen;
  return containsLoanedUnionPayload(generator, typeName, seen);
}

} // namespace
/*
 * @brief This will parse a return statement
 * @param tokens The tokens to parse
 * @param pa
 */
Return::Return(links::LinkedList<lex::Token *> &tokens, parse::Parser &parser) {
  const auto line = lex::tokenLine(tokens.peek());
  if (!(dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr &&
        dynamic_cast<lex::OpSym *>(tokens.peek())->Sym == ';')) {
    this->expr = parser.parseExpr(tokens);
    if (this->expr != nullptr) {
      this->logicalLine = this->expr->logicalLine;
      return;
    }

    // An incomplete `return` is common while editing. Keep the AST valid so
    // diagnostics can report the missing expression instead of dereferencing
    // a null expression.
    this->empty = true;
  } else {
    this->empty = true;
  }

  auto nu = new ast::Var();
  nu->Ident = "**void_type**";
  nu->logicalLine = line;
  this->expr = nu;
  this->logicalLine = line;
}

gen::GenerationResult const Return::generate(gen::CodeGenerator &generator) {
  asmc::File file;

  if (implicit && generator.matchScope() &&
      generator.matchScope()->expressionContext) {
    resolver = true;
  }

  if (resolver) {
    if (generator.matchScope() == nullptr) {
      generator.alert(
          "cannot use a resolver return outside of a match statement", true,
          __FILE__, __LINE__);
      return {file, std::nullopt};
    }
    auto from = generator.GenExpr(this->expr, file, asmc::AUTO,
                                  generator.matchScope()->returns.typeName);
    if (generator.matchScope()->returns.typeName == "void") {
      auto it = parse::PRIMITIVE_TYPES.find(from.type);
      auto size = asmc::QWord;
      if (it != parse::PRIMITIVE_TYPES.end()) {
        size = gen::utils::toSize(it->second);
      }
      generator.matchScope()->returns.typeName = from.type;
      generator.matchScope()->returns.size = size;
    } else if (!generator.canAssign(
                   generator.matchScope()->returns, from.type,
                   "the return type of the match statement is {} but "
                   "the resolver returns {}",
                   false, false)) {
      auto imo = generator.imply(
          this->expr, generator.matchScope()->returns.typeName, false);
      if (imo == nullptr)
        // No implicit conversion exists: surface this site's own
        // return-type diagnostic, as the panicking canAssign did
        // before the imply attempt was possible here.
        generator.canAssign(generator.matchScope()->returns, from.type,
                            "the return type of the match statement is {} but "
                            "the resolver returns {}");
      if (imo != nullptr) {
        auto prev = from;
        from = generator.GenExpr(imo, file);
        from.adoptImmutableRequirement(prev);
      }
    }
    // if this is a resolver, we just need to put the expression into %rax
    if (from.op != asmc::Float) {
      auto mov = new asmc::Mov();
      mov->logicalLine = this->logicalLine;
      mov->from = from.access;
      mov->to = generator.registers()["%rax"]->get(from.size);
      mov->size = from.size;
      mov->op = from.op;
      file.text << mov;
    } else {
      auto mov = new asmc::Mov();
      mov->logicalLine = this->logicalLine;
      mov->from = from.access;
      mov->to = generator.registers()["%xmm0"]->get(from.size);
      mov->size = from.size;
      mov->op = from.op;
      file.text << mov;
    }
    return {file, std::nullopt};
  }

  if (generator.currentFunction() == nullptr) {
    generator.alert("cannot return outside of a function", true, __FILE__,
                    __LINE__);
    return {file, std::nullopt};
  }

  auto mov = new asmc::Mov();
  mov->logicalLine = this->logicalLine;

  auto trashFile = asmc::File();

  const bool localReturn = generator.currentFunction()->returnsLocal;

  const auto ownershipBeforeProbe =
      gen::scope::ScopeManager::getInstance()->captureOwnershipState();
  const int asyncStateBeforeProbe =
      generator.currentFunction()->asyncStateCounter;
  const bool savedSuppressLazy = generator.suppressLazyMethodEmission();
  const bool savedSuppressOwnership = generator.suppressOwnershipEffects();
  generator.suppressLazyMethodEmission() = true;
  generator.suppressOwnershipEffects() = true;
  gen::Expr from;
  try {
    from = generator.GenExpr(this->expr, trashFile, asmc::AUTO,
                             generator.returnType().typeName, localReturn);
  } catch (...) {
    gen::scope::ScopeManager::getInstance()->restoreOwnershipState(
        ownershipBeforeProbe);
    generator.currentFunction()->asyncStateCounter = asyncStateBeforeProbe;
    generator.suppressOwnershipEffects() = savedSuppressOwnership;
    generator.suppressLazyMethodEmission() = savedSuppressLazy;
    throw;
  }
  gen::scope::ScopeManager::getInstance()->restoreOwnershipState(
      ownershipBeforeProbe);
  generator.currentFunction()->asyncStateCounter = asyncStateBeforeProbe;
  generator.suppressOwnershipEffects() = savedSuppressOwnership;
  generator.suppressLazyMethodEmission() = savedSuppressLazy;

  if (auto *var = dynamic_cast<ast::Var *>(this->expr);
      var != nullptr && var->modList.count > 0 &&
      !generator.returnType().isLoan && !generator.returnType().isReference) {
    auto resolved = generator.resolveSymbol(var->Ident, var->modList, trashFile,
                                            links::LinkedList<ast::Expr *>());
    auto *field = std::get<4>(resolved);
    if (field != nullptr && field->local)
      generator.alert("cannot return ownership of local field `" +
                      var->toString() +
                      "`; copy it into a separate object or return a loan");
  }

  bool expressionGenerated = false;
  const std::string wrapperPayloadType =
      generator.currentFunction()->returnPayloadLoan
          ? "&" + generator.returnType().typeName
          : generator.returnType().typeName;

  auto transferOwnedWrapperPayload = [&](bool successPayload) -> ast::Expr * {
    if ((successPayload && generator.currentFunction()->returnPayloadLoan) ||
        !from.owned || this->empty || from.type == "void" ||
        parse::PRIMITIVE_TYPES.find(from.type) != parse::PRIMITIVE_TYPES.end())
      return this->expr;
    auto *type = generator.getType(from.type, file);
    if (type == nullptr || (dynamic_cast<gen::Class *>(*type) == nullptr &&
                            dynamic_cast<gen::Union *>(*type) == nullptr))
      return this->expr;
    auto *transfer = new ast::Buy();
    transfer->expr = this->expr;
    transfer->logicalLine = this->logicalLine;
    return transfer;
  };

  std::string returnedSymbol;
  if (auto var = dynamic_cast<ast::Var *>(this->expr)) {
    if (var->modList.count == 0) {
      gen::Symbol *retSym =
          gen::scope::ScopeManager::getInstance()->get(var->Ident);
      if (retSym)
        retSym->returned = true;
      returnedSymbol = var->Ident;
    }
  }

  if (generator.currentFunction()->optional) {
    // if fromtype is not option.typeName, we need to convert it to
    // option.typeName
    if (moduleid::bareTypeName(from.type) !=
        "option<" + moduleid::bareTypeName(wrapperPayloadType) + ">") {
      if (!this->empty &&
          !generator.canAssign(generator.returnType(), from.type,
                               "the return type of this function is {} but the "
                               "expression returns {}",
                               false, false)) {
        auto imp =
            generator.imply(this->expr, generator.returnType().typeName, false);
        if (imp == nullptr)
          // No implicit conversion exists: surface this site's own
          // return-type diagnostic, as the panicking canAssign did
          // before the imply attempt was possible here.
          generator.canAssign(generator.returnType(), from.type,
                              "the return type of this function is {} but the "
                              "expression returns {}");
        if (imp != nullptr)
          this->expr = imp;
      }
      if (this->empty) {
        auto nu = new ast::Var();
        nu->Ident = "NULL";
        nu->logicalLine = this->logicalLine;
        this->expr = nu;
      }
      auto optionConvertion = new ast::Call();
      optionConvertion->ident = "option.optionWrapper";
      optionConvertion->preferLocalReturn = localReturn;
      optionConvertion->Args.push(transferOwnedWrapperPayload(true));
      optionConvertion->genericTypes.push_back(wrapperPayloadType);
      auto call = new ast::CallExpr();
      call->call = optionConvertion;
      call->logicalLine = this->logicalLine;
      auto prev = from;
      if (this->empty) {
        auto *none = new ast::UnionConstructor(
            ast::Type("option<" + wrapperPayloadType + ">", asmc::QWord),
            "None", nullptr, !localReturn, {});
        none->logicalLine = this->logicalLine;
        from = generator.GenExpr(none, file);
      } else {
        from = generator.GenExpr(call, file);
      }
      from.adoptImmutableRequirement(prev);
      expressionGenerated = true;
    }
  } else if (generator.currentFunction()->error) {
    // if fromtype is not result.typeName, we need to convert it to
    // result.typeName
    if (moduleid::bareTypeName(from.type) !=
        "result<" + moduleid::bareTypeName(wrapperPayloadType) + ">") {
      bool isError = false;
      if (parse::PRIMITIVE_TYPES.find(from.type) ==
          parse::PRIMITIVE_TYPES.end()) {
        if (auto t = generator.getType(from.type, file)) {
          auto type = *t;
          if (moduleid::bareClassName(type->Ident) == "Error") {
            isError = true;
          } else {
            if (auto classType = dynamic_cast<ast::Class *>(type)) {
              if (classType->ident.ident == "Error") {
                isError = true;
              } else if (moduleid::bareClassName(classType->base) == "Error") {
                isError = true;
              }
            }
          }
        }
      }

      if (isError) {
        auto reject = new ast::Call();
        reject->ident = "result.reject";
        reject->preferLocalReturn = localReturn;
        reject->Args.push(transferOwnedWrapperPayload(false));
        reject->genericTypes.push_back(wrapperPayloadType);
        auto call = new ast::CallExpr();
        call->call = reject;
        call->logicalLine = this->logicalLine;
        call->templateTypes = generator.currentFunction()->genericTypes;
        auto prev = from;
        from = generator.GenExpr(call, file);
        from.adoptImmutableRequirement(prev);
        expressionGenerated = true;
      } else {
        if (!this->empty &&
            !generator.canAssign(generator.returnType(), from.type,
                                 "the return type of this function is {} but "
                                 "the expression returns {}",
                                 false, false)) {
          auto imp = generator.imply(this->expr,
                                     generator.returnType().typeName, false);
          if (imp == nullptr)
            // No implicit conversion exists: surface this site's own
            // return-type diagnostic, as the panicking canAssign did
            // before the imply attempt was possible here.
            generator.canAssign(generator.returnType(), from.type,
                                "the return type of this function is {} but "
                                "the expression returns {}");
          if (imp != nullptr)
            this->expr = imp;
        }
        if (this->empty) {
          auto nu = new ast::Var();
          nu->Ident = "NULL";
          nu->logicalLine = this->logicalLine;
          this->expr = nu;
        }
        auto resultConvertion = new ast::Call();
        resultConvertion->ident = "result.resultWrapper";
        resultConvertion->preferLocalReturn = localReturn;
        resultConvertion->Args.push(transferOwnedWrapperPayload(true));
        resultConvertion->genericTypes.push_back(wrapperPayloadType);
        auto call = new ast::CallExpr();
        call->call = resultConvertion;
        call->logicalLine = this->logicalLine;
        auto prev = from;
        from = generator.GenExpr(call, file);
        from.adoptImmutableRequirement(prev);
        expressionGenerated = true;
      }
    }
  }

  if (from.requiresImmutableBinding &&
      !generator.currentFunction()->returnImmutable) {
    auto source = from.immutableBindingSource.empty()
                      ? std::string("this expression")
                      : from.immutableBindingSource;
    generator.alert("return value derived from `" + source +
                        "` must be bound to an immutable symbol; "
                        "mark the function's return type as immutable",
                    true, __FILE__, __LINE__);
  }

  if (generator.currentFunction()->isLambda &&
      generator.lambdaReturns() == "void") {
    // adopt the new return type
    generator.lambdaReturns() = from.type;
    generator.lambdaSize() = from.size;
    generator.returnType() = ast::Type(from.type, from.size);
  }

  if (generator.currentFunction()->autoType) {
    ast::Type inferredType(from.type, from.size);
    inferredType.opType = from.op;
    generator.currentFunction()->autoType = false;
    generator.currentFunction()->type = inferredType;
    generator.currentFunction()->useType = inferredType;

    if (generator.scope() == nullptr ||
        generator.currentFunction()->genericTypes.size() > 0 ||
        generator.currentFunction()->globalLocked) {
      if (generator.nameTable()[generator.currentFunction()->ident.ident] !=
          nullptr) {
        generator.nameTable()[generator.currentFunction()->ident.ident]->type =
            inferredType;
        generator.nameTable()[generator.currentFunction()->ident.ident]
            ->useType = inferredType;
      }
    } else {
      if (generator.scope()
              ->nameTable[generator.currentFunction()->ident.ident] ==
          nullptr) {
        generator.alert("the function " +
                            generator.currentFunction()->ident.ident +
                            " is not defined in the current scope `" +
                            generator.scope()->Ident +
                            "` , but it is being returned "
                            "from",
                        true, __FILE__, __LINE__);
      }
      generator.scope()
          ->nameTable[generator.currentFunction()->ident.ident]
          ->type = inferredType;
      generator.scope()
          ->nameTable[generator.currentFunction()->ident.ident]
          ->useType = inferredType;
      const auto pub =
          generator.scope()
              ->publicNameTable[generator.currentFunction()->ident.ident];
      if (pub != nullptr) {
        pub->type = inferredType;
        pub->useType = inferredType;
      }
    }

    generator.returnType() = inferredType;
  }

  if (!from.passable) {
    generator.alert("cannot return an lvalue reference to safe type " +
                    from.type);
  };

  if (!generator.currentFunction()->optional &&
      !generator.currentFunction()->error && !this->empty &&
      from.op != asmc::Float) {
    // An integer return the classifier rejects gets the conversion
    // diagnostic instead of the imply/cannot-assign path below.
    if (const gen::utils::IntTypeInfo *retInfo =
            gen::utils::classifiableIntType(generator.returnType().typeName)) {
      std::int64_t literalValue = 0;
      if (gen::utils::integerLiteralValue(this->expr, literalValue) &&
          !gen::utils::literalFits(literalValue, *retInfo) &&
          !(retInfo->widthBytes == 8 &&
            gen::utils::longLiteralSource(this->expr)))
        generator.alert(gen::utils::literalRangeDiagnostic(
                            literalValue, generator.returnType().typeName),
                        true, __FILE__, __LINE__);
      if (const gen::utils::IntTypeInfo *fromInfo =
              gen::utils::classifiableIntType(from.type)) {
        if (gen::utils::classifyConversion(*fromInfo, *retInfo) ==
            gen::utils::ConversionKind::CheckedRequired)
          generator.alert(gen::utils::implicitConversionDiagnostic(
                              from.type, generator.returnType().typeName),
                          true, __FILE__, __LINE__);
      }
    }
  }

  if (!generator.currentFunction()->optional &&
      !generator.currentFunction()->error &&
      !generator.canAssign(generator.returnType(), from.type,
                           "the return type of this function is {} but the "
                           "expression returns {}",
                           false, false)) {
    auto imp = generator.imply(this->expr, generator.returnType().typeName);
    auto prev = from;
    from = generator.GenExpr(imp, file, asmc::AUTO,
                             generator.returnType().typeName, localReturn);
    from.adoptImmutableRequirement(prev);
    expressionGenerated = true;
  };

  if (!expressionGenerated) {
    auto prev = from;
    from = generator.GenExpr(this->expr, file, asmc::AUTO,
                             generator.returnType().typeName, localReturn);
    from.adoptImmutableRequirement(prev);
  }

  // Widen an integer return value to the declared return width
  // before the %rax move below: the caller reads the return register
  // at the return type's width, so a narrower value is extended here
  // rather than inherited from whatever the expression left behind.
  if (!generator.currentFunction()->optional &&
      !generator.currentFunction()->error &&
      !generator.currentFunction()->returnsLocal && !this->empty &&
      from.op != asmc::Float) {
    if (const gen::utils::IntTypeInfo *retInfo =
            gen::utils::classifiableIntType(generator.returnType().typeName)) {
      const gen::utils::IntTypeInfo *fromInfo =
          gen::utils::classifiableIntType(from.type);
      gen::utils::ConversionKind retConversion =
          gen::utils::ConversionKind::NotConvertible;
      if (fromInfo != nullptr) {
        retConversion = gen::utils::classifyConversion(*fromInfo, *retInfo);
      } else if (from.type == "number") {
        // A computed value of literal provenance has i32 provenance,
        // as at the declaration boundary.
        fromInfo = gen::utils::intTypeInfo("i32");
        const gen::utils::ConversionKind asI32 =
            gen::utils::classifyConversion(*fromInfo, *retInfo);
        if (asI32 == gen::utils::ConversionKind::Lossless ||
            asI32 == gen::utils::ConversionKind::Identity)
          retConversion = asI32;
        else
          fromInfo = nullptr;
      }
      if (retConversion == gen::utils::ConversionKind::Lossless &&
          fromInfo != nullptr && fromInfo->widthBytes < retInfo->widthBytes) {
        if (!fromInfo->isSigned && fromInfo->widthBytes < 4) {
          auto *zero = new asmc::Xor();
          zero->logicalLine = this->logicalLine;
          zero->op1 = generator.registers()["%rbx"]->get(asmc::QWord);
          zero->op2 = zero->op1;
          zero->size = asmc::QWord;
          file.text << zero;
        }
        auto *stage = new asmc::Mov();
        stage->logicalLine = this->logicalLine;
        stage->size = from.size;
        stage->op = from.op;
        stage->from = from.access;
        stage->to = generator.registers()["%rbx"]->get(from.size);
        file.text << stage;
        if (fromInfo->isSigned)
          generator.emitIntegerExtension(file, "%rbx", *fromInfo, *retInfo);
        from.access =
            generator.registers()["%rbx"]->get(generator.returnType().size);
        from.size = generator.returnType().size;
      }
    }
  }

  if (from.loanProvenance == gen::LoanProvenance::Lexical &&
      containsLoanedUnionPayload(generator, from.type)) {
    generator.alert("cannot return a loan whose referent is local to the "
                    "current function",
                    true, __FILE__, __LINE__);
  }

  if (parse::PRIMITIVE_TYPES.find(from.type) == parse::PRIMITIVE_TYPES.end()) {
    if (from.storageOrigin == gen::StorageOrigin::Stack && !localReturn &&
        !generator.currentFunction()->returnLowOwnership) {
      // A stack-origin value that satisfies the consumable predicate (its
      // ownership lives in its stack cleanup record rather than the owned
      // flag: needsDrop and transferable, the same test Match uses before
      // letting an arm sink a payload) can escape a plain return by
      // heap-boxing: move the object's bytes into a fresh allocation,
      // transfer the stack cleanup record to the box, and return the heap
      // pointer as an ordinary owned value. Boxing allocates, so it is
      // never implicit: the return must sell the value (`return $value`),
      // which is what sets transferExplicit on the expression. Anything
      // else keeps the error: a value carrying a loan to a frame-local
      // referent (the loaned union payload test used below) or the
      // borrowed object itself (the FunctionInput test the local-return
      // path uses) must not escape, and a value without a transferable
      // cleanup record would be dropped twice -- once by the original
      // record and once by the caller.
      const bool boxable =
          from.needsDrop && from.transferable &&
          from.stackCleanupNodeOffset != 0 &&
          !(from.loanProvenance == gen::LoanProvenance::Lexical &&
            containsLoanedUnionPayload(generator, from.type)) &&
          !(from.loanProvenance == gen::LoanProvenance::FunctionInput &&
            !from.owned && from.stackObjectOffset == 0);
      if (!boxable)
        generator.alert("cannot return stack storage as an owned pointer; "
                        "use a local return",
                        true, __FILE__, __LINE__);
      if (!from.transferExplicit)
        generator.alert("returning this stack value as an owned value "
                        "would heap-box it; sell it explicitly "
                        "(`return $value`) or use a local return",
                        true, __FILE__, __LINE__);

      generator.heapBox(from, file);
    }
    if (!from.owned && from.type != "void" &&
        from.type != "--std--flex--function" &&
        !generator.currentFunction()->returnsLocal &&
        !generator.currentFunction()->returnLowOwnership) {
      generator.alert("cannot return a non-owned reference to a type " +
                          from.type,
                      true, __FILE__, __LINE__);
    }
  }

  if (generator.currentFunction()->returnsLocal) {
    // A local wrapper can own its storage while carrying a borrowed payload.
    // Only reject moving the borrowed object itself into the return slot.
    if (from.loanProvenance == gen::LoanProvenance::FunctionInput &&
        !from.owned && from.stackObjectOffset == 0)
      generator.alert("cannot move a borrowed parameter into a local return",
                      true, __FILE__, __LINE__);
    auto *returnedVar = dynamic_cast<ast::Var *>(this->expr);
    gen::Symbol *returned = nullptr;
    if (returnedVar != nullptr && returnedVar->modList.count == 0) {
      returned =
          gen::scope::ScopeManager::getInstance()->get(returnedVar->Ident);
    }

    const bool expressionIsStackLocal =
        from.storageOrigin == gen::StorageOrigin::Stack &&
        from.stackObjectOffset != 0;
    if ((returnedVar == nullptr || returnedVar->modList.count != 0) &&
        !expressionIsStackLocal) {
      generator.alert("a local return must return a stack-local value", true,
                      __FILE__, __LINE__);
    }
    // In a `-> local Self` `__from__`, `my` IS the caller-provided
    // stack storage the result is constructed into, so returning it
    // returns a stack allocation by construction -- it is the one
    // value this check exists to require, spelled as a receiver
    // rather than as a local variable. The emit below already handles
    // it: the symbol's slot holds the storage pointer, which is what
    // the not-stack-local branch loads into %rax.
    const bool returningMyFrom =
        returnedVar != nullptr && returnedVar->modList.count == 0 &&
        returnedVar->Ident == "my" &&
        generator.currentFunction()->ident.ident.rfind("__from__", 0) == 0;
    if (!returningMyFrom && !expressionIsStackLocal &&
        (returned == nullptr ||
         returned->storageOrigin != gen::StorageOrigin::Stack)) {
      generator.alert("a local return must return a stack allocation", true,
                      __FILE__, __LINE__);
    }

    auto **entry = generator.getType(from.type, file);
    auto *objectType = entry == nullptr ? nullptr : *entry;
    auto *unionType = dynamic_cast<gen::Union *>(objectType);
    auto *classType = dynamic_cast<gen::Class *>(objectType);
    int bytes = objectType == nullptr ? 0 : objectType->size;
    if (unionType != nullptr)
      bytes = unionType->largestSize + 4;
    else if (classType != nullptr)
      bytes = classType->instanceSize;
    if (bytes <= 0)
      generator.alert(
          "cannot determine the storage size of local return type " + from.type,
          true, __FILE__, __LINE__);

    if (classType != nullptr || unionType != nullptr) {
      if (expressionIsStackLocal &&
          from.access != generator.registers()["%rax"]->get(asmc::QWord)) {
        auto *source = new asmc::Mov();
        source->logicalLine = this->logicalLine;
        source->size = asmc::QWord;
        source->from = from.access;
        source->to = generator.registers()["%rax"]->get(asmc::QWord);
        file.text << source;
      } else if (!expressionIsStackLocal) {
        auto *source = new asmc::Mov();
        source->logicalLine = this->logicalLine;
        source->size = asmc::QWord;
        source->from = "-" + std::to_string(returned->byteMod) + "(%rbp)";
        source->to = generator.registers()["%rax"]->get(asmc::QWord);
        file.text << source;
      }
    } else {
      auto *source = new asmc::Lea();
      source->logicalLine = this->logicalLine;
      const int stackObjectOffset =
          expressionIsStackLocal ? from.stackObjectOffset : returned->byteMod;
      source->from = "-" + std::to_string(stackObjectOffset) + "(%rbp)";
      source->to = generator.registers()["%rax"]->get(asmc::QWord);
      file.text << source;
    }
    file << generator.memMove(
        generator.registers()["%rax"]->get(asmc::QWord),
        "-" +
            std::to_string(
                generator.currentFunction()->localReturnDestinationOffset) +
            "(%rbp)",
        bytes);

    file << generator.emitStackCleanupTransfer(from);
    file << generator.emitFunctionExitCleanups();
    auto *returnDestination = new asmc::Mov();
    returnDestination->logicalLine = this->logicalLine;
    returnDestination->size = asmc::QWord;
    returnDestination->from =
        "-" +
        std::to_string(
            generator.currentFunction()->localReturnDestinationOffset) +
        "(%rbp)";
    returnDestination->to = generator.registers()["%rax"]->get(asmc::QWord);
    file.text << returnDestination;
    auto *ret = new asmc::Return();
    ret->logicalLine = this->logicalLine;
    file.text << ret;
    return {file, std::nullopt};
  }

  const bool hasReturnValue = from.type != "void";
  int returnTemp = 0;
  std::string returnReg;
  if (hasReturnValue) {
    ast::Type tempType(from.type, from.size);
    returnTemp =
        gen::scope::ScopeManager::getInstance()->assign("", tempType, false);
    returnReg = (from.op == asmc::Float)
                    ? generator.registers()["%xmm0"]->get(from.size)
                    : generator.registers()["%rax"]->get(from.size);

    mov->from = from.access;
    mov->to = returnReg;
    mov->size = from.size;
    mov->op = from.op;
    file.text << mov;

    auto saveReturn = new asmc::Mov();
    saveReturn->logicalLine = this->logicalLine;
    saveReturn->from = returnReg;
    saveReturn->to = "-" + std::to_string(returnTemp) + "(%rbp)";
    saveReturn->size = from.size;
    saveReturn->op = from.op;
    file.text << saveReturn;
  }

  file << generator.emitFunctionExitCleanups();
  if (!returnedSymbol.empty()) {
    gen::Symbol *retSym =
        gen::scope::ScopeManager::getInstance()->get(returnedSymbol);
    if (retSym)
      retSym->returned = false;
  }

  if (hasReturnValue) {
    auto restoreReturn = new asmc::Mov();
    restoreReturn->logicalLine = this->logicalLine;
    restoreReturn->from = "-" + std::to_string(returnTemp) + "(%rbp)";
    restoreReturn->to = returnReg;
    restoreReturn->size = from.size;
    restoreReturn->op = from.op;
    file.text << restoreReturn;
  }

  auto re = new asmc::Return();
  re->logicalLine = this->logicalLine;
  file.text << re;
  return {file, std::nullopt};
}
} // namespace ast
