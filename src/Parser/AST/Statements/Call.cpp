#include "Parser/AST/Statements/Call.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <exception>
#include <unordered_set>

#include "CodeGenerator/CodeGenerator.hpp"
#include "CodeGenerator/Conversions.hpp"
#include "CodeGenerator/Scope/ScopeManager.hpp"
#include "CodeGenerator/Utils.hpp"
#include "Exceptions.hpp"
#include "ModuleId.hpp"
#include "Parser/Parser.hpp"

namespace {
// A 64-bit immediate cannot be stored directly to memory: the
// encoding only carries a 32-bit sign-extended immediate, and the
// assembler rejects `movq $imm64, mem` ("operand type mismatch for
// `movq'"). That is finding #10: a literal above 2^32 passed as a
// call argument was staged into its save slot with exactly that
// instruction.
bool immediateNeedsRegister(const std::string &access) {
  if (access.size() < 2 || access[0] != '$')
    return false;
  try {
    std::size_t used = 0;
    const long long value = std::stoll(access.substr(1), &used);
    if (used != access.size() - 1)
      return false;
    return value < INT32_MIN || value > INT32_MAX;
  } catch (...) {
    // A pure digit string beyond i64 (a u64 magnitude) never fits
    // imm32 as written; anything else is not an immediate at all.
    const std::string digits = access.substr(1);
    return !digits.empty() &&
           std::all_of(digits.begin(), digits.end(), [](char c) {
             return std::isdigit(static_cast<unsigned char>(c));
           });
  }
}

// Emit `exp` into a frame slot, staging an oversized immediate
// through %rax (free here: the value being saved is the immediate
// itself, and every argument is fully saved before the next one is
// generated).
void emitMovToSlot(asmc::File &file, gen::CodeGenerator &generator,
                   const gen::Expr &exp, const std::string &slot, int line) {
  if (exp.size == asmc::QWord && exp.op != asmc::Float &&
      immediateNeedsRegister(exp.access)) {
    auto *load = new asmc::Mov();
    load->logicalLine = line;
    load->size = asmc::QWord;
    load->op = exp.op;
    load->from = exp.access;
    load->to = generator.registers()["%rax"]->get(asmc::QWord);
    file.text << load;
    auto *store = new asmc::Mov();
    store->logicalLine = line;
    store->size = asmc::QWord;
    store->op = exp.op;
    store->from = load->to;
    store->to = slot;
    file.text << store;
    return;
  }
  auto *mov = new asmc::Mov();
  mov->logicalLine = line;
  mov->size = exp.size;
  mov->op = exp.op;
  mov->from = exp.access;
  mov->to = slot;
  file.text << mov;
}

int selectReturnStorageOverload(
    links::SLinkedList<ast::Function, std::string> &table,
    const std::string &ident, int firstIndex, bool preferLocal) {
  bool hasPreferred = false;
  for (int index = 0;; ++index) {
    auto *candidate =
        table[ident + (index == 0 ? "" : "_ovl" + std::to_string(index))];
    if (candidate == nullptr)
      break;
    hasPreferred |= candidate->returnsLocal == preferLocal;
  }
  for (int index = firstIndex;; ++index) {
    auto *candidate =
        table[ident + (index == 0 ? "" : "_ovl" + std::to_string(index))];
    if (candidate == nullptr || !hasPreferred ||
        candidate->returnsLocal == preferLocal)
      return index;
  }
}

struct OverloadRetry : public std::exception {
  int nextIndex;
  links::SLinkedList<ast::Function, std::string> *table;
  std::string ident;
  std::string message;
  bool fatal;
  std::optional<int> fallbackIndex;
  bool allowDiscardWarningFallback;
  bool allowBorrowingReceiverFallback;
  OverloadRetry(int idx,
                links::SLinkedList<ast::Function, std::string> *sourceTable,
                std::string functionIdent, std::string reason,
                bool fatalError = true,
                std::optional<int> fallback = std::nullopt,
                bool allowDiscardWarning = false,
                bool allowBorrowingReceiver = false)
      : nextIndex(idx), table(sourceTable), ident(std::move(functionIdent)),
        message(std::move(reason)), fatal(fatalError),
        fallbackIndex(std::move(fallback)),
        allowDiscardWarningFallback(allowDiscardWarning),
        allowBorrowingReceiverFallback(allowBorrowingReceiver) {}
  const char *what() const noexcept override { return message.c_str(); }
};

bool isConcreteGenericClassName(const std::string &typeName) {
  return typeName.find('<') != std::string::npos;
}

bool containsLoanedUnionPayload(gen::CodeGenerator &generator,
                                const std::string &typeName,
                                std::unordered_set<std::string> &seen) {
  if (!seen.insert(typeName).second)
    return false;
  static const std::string taskPrefix = "task<";
  if (typeName.rfind(taskPrefix, 0) == 0 && typeName.back() == '>') {
    const auto inner = typeName.substr(taskPrefix.size(),
                                       typeName.size() - taskPrefix.size() - 1);
    return containsLoanedUnionPayload(generator, inner, seen);
  }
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
  auto *unionType =
      entry == nullptr ? nullptr : dynamic_cast<gen::Union *>(*entry);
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

std::string lazyMethodEmissionKey(std::string label) {
  label.erase(std::remove_if(label.begin(), label.end(),
                             [](unsigned char c) { return std::isspace(c); }),
              label.end());
  return label;
}

ast::Function *findLazyConcreteGenericMethodBody(gen::Class *cls,
                                                 ast::Function *func) {
  if (cls == nullptr || func == nullptr ||
      !isConcreteGenericClassName(cls->Ident))
    return nullptr;

  for (auto &candidate : cls->nameTable) {
    if (candidate.ident.ident == func->ident.ident && candidate.hidden &&
        candidate.statement != nullptr)
      return &candidate;
  }

  if (func->statement != nullptr)
    return func;

  return nullptr;
}

void ensureLazyConcreteGenericMethod(gen::CodeGenerator &generator,
                                     gen::Class *cls, ast::Function *func,
                                     asmc::File &file) {
  func = findLazyConcreteGenericMethodBody(cls, func);
  if (func == nullptr)
    return;
  if (generator.suppressLazyMethodEmission())
    return;

  const std::string emittedLabel =
      "pub_" + cls->Ident + "_" + func->ident.ident;
  const auto emissionKey = lazyMethodEmissionKey(emittedLabel);
  if (generator.generatedLazyConcreteMethodNames().find(emissionKey) !=
      generator.generatedLazyConcreteMethodNames().end())
    return;
  generator.generatedLazyConcreteMethodNames().insert(emissionKey);

  auto *body = new ast::Function(*func, false);
  body->hidden = false;
  body->locked = false;
  body->scopeName = cls->Ident;
  body->globalLocked = false;

  auto saveReturnType = generator.returnType();
  auto *saveScope = generator.scope();
  auto savedCwd = generator.cwd();
  auto savedNameSpaceTable = generator.nameSpaceTable();
  generator.scope() = cls;
  if (cls->templateModuleRoot != nullptr) {
    if (!cls->templateModuleCwd.empty())
      generator.cwd() = cls->templateModuleCwd;
    for (const auto &[alias, target] : cls->templateNamespaceMap)
      generator.nameSpaceTable().insert(alias, target);
    generator.deferredMethods()
        << generator.ImportsOnly(cls->templateModuleRoot, true);
  }
  generator.generatedFunctionNames().erase(emissionKey);
  auto saveEmittingLazyMethod = generator.emittingLazyConcreteMethod();
  generator.emittingLazyConcreteMethod() = true;
  gen::InstantiationScope instantiationScope(
      generator, generator.makeClassInstantiationFrame(cls, func->logicalLine));
  auto bodyFile = generator.GenSTMT(body);
  generator.emittingLazyConcreteMethod() = saveEmittingLazyMethod;
  if (bodyFile.text.count == 0 && !bodyFile.hasLambda)
    generator.generatedLazyConcreteMethodNames().erase(emissionKey);
  generator.deferredMethods() << bodyFile;
  generator.nameSpaceTable() = savedNameSpaceTable;
  generator.cwd() = savedCwd;
  generator.scope() = saveScope;
  generator.returnType() = saveReturnType;
}
} // namespace

namespace ast {

gen::GenerationResult const Call::generate(gen::CodeGenerator &generator) {
  std::optional<int> forcedOverloadIndex;
  links::SLinkedList<ast::Function, std::string> *forcedTable = nullptr;
  std::string forcedIdent;
  std::string lastError;
  struct PendingRetryLog {
    std::string reason;
    bool clearOnSuccess = true;
  };
  std::vector<PendingRetryLog> pendingRetryLogs;
  struct PendingFallback {
    int index;
    links::SLinkedList<ast::Function, std::string> *table;
    std::string ident;
    bool allowDiscardWarning;
    bool allowBorrowingReceiver;
    size_t retryLogIndex;
  };
  std::optional<PendingFallback> discardWarningFallback;
  bool allowDiscardWarningForNextAttempt = false;
  bool allowBorrowingReceiverForNextAttempt = false;
  // Fallback permissions accumulate across every retry of this one call
  // resolution. Two independent checks can block the same attempt -- an
  // owned receiver that prefers a sink overload (borrowing permission)
  // and an owned temporary passed to a non-consuming parameter (discard
  // permission) -- and each registers a fallback granting only its own
  // permission. Granting one permission at a time ping-pongs forever
  // when the overload family has no sink overload for a fallback attempt
  // to land on (option/result `expect` with a primitive T, whose sink
  // variants are `when (T is not primitive)`): the attempt made with the
  // borrowing permission is blocked by the argument check, which
  // registers a discard fallback, and the attempt made with the discard
  // permission is blocked by the receiver check, which registers a
  // borrowing fallback, and so on without progress. The permission
  // space is two booleans, so accumulation saturates: an attempt
  // holding both permissions cannot register another fallback (both
  // registering checks are gated on their permission being absent),
  // and every other retry is fatal or strictly advances the overload
  // index, so this loop always terminates.
  bool accumulatedAllowDiscardWarning = false;
  bool accumulatedAllowBorrowingReceiver = false;
  std::optional<size_t> nextOverloadReasonIndex;

  while (true) {
    if (forcedTable != nullptr && forcedOverloadIndex.has_value()) {
      forcedOverloadIndex = selectReturnStorageOverload(
          *forcedTable, forcedIdent, *forcedOverloadIndex, preferLocalReturn);
      std::string candidate = forcedIdent;
      if (forcedOverloadIndex.value() > 0) {
        candidate += "_ovl" + std::to_string(forcedOverloadIndex.value());
      }
      if ((*forcedTable)[candidate] == nullptr) {
        if (discardWarningFallback.has_value()) {
          forcedOverloadIndex = discardWarningFallback->index;
          forcedTable = discardWarningFallback->table;
          forcedIdent = discardWarningFallback->ident;
          allowDiscardWarningForNextAttempt = accumulatedAllowDiscardWarning;
          allowBorrowingReceiverForNextAttempt =
              accumulatedAllowBorrowingReceiver;
          if (discardWarningFallback->retryLogIndex < pendingRetryLogs.size()) {
            pendingRetryLogs[discardWarningFallback->retryLogIndex]
                .clearOnSuccess = false;
          }
          nextOverloadReasonIndex = discardWarningFallback->retryLogIndex;
          discardWarningFallback.reset();
          continue;
        }
        generator.alert(lastError.empty()
                            ? "No matching overload for call to " + candidate
                            : lastError,
                        true, __FILE__, __LINE__);
      }
    }

    bool currentAllowDiscardWarning = allowDiscardWarningForNextAttempt;
    bool currentAllowBorrowingReceiver = allowBorrowingReceiverForNextAttempt;
    Call attempt(*this);
    attempt.allowDiscardWarning = currentAllowDiscardWarning;
    attempt.allowBorrowingReceiverFallback = currentAllowBorrowingReceiver;
    allowDiscardWarningForNextAttempt = false;
    allowBorrowingReceiverForNextAttempt = false;

    const auto ownershipBeforeAttempt =
        gen::scope::ScopeManager::getInstance()->captureOwnershipState();
    try {
      auto result = attempt.generateAttempt(generator, forcedOverloadIndex,
                                            forcedTable, forcedIdent);
      pendingRetryLogs.clear();
      nextOverloadReasonIndex.reset();
      return result;
    } catch (const OverloadRetry &retry) {
      gen::scope::ScopeManager::getInstance()->restoreOwnershipState(
          ownershipBeforeAttempt);
      pendingRetryLogs.push_back(PendingRetryLog{retry.message, true});
      size_t retryLogIndex = pendingRetryLogs.size() - 1;
      if (!retry.fatal && retry.fallbackIndex.has_value()) {
        accumulatedAllowDiscardWarning =
            accumulatedAllowDiscardWarning || retry.allowDiscardWarningFallback;
        accumulatedAllowBorrowingReceiver =
            accumulatedAllowBorrowingReceiver ||
            retry.allowBorrowingReceiverFallback;
        if (!discardWarningFallback.has_value()) {
          discardWarningFallback =
              PendingFallback{retry.fallbackIndex.value(),
                              retry.table,
                              retry.ident,
                              retry.allowDiscardWarningFallback,
                              retry.allowBorrowingReceiverFallback,
                              retryLogIndex};
        }
      } else if (retry.fatal) {
        lastError = retry.message;
      }
      nextOverloadReasonIndex = retryLogIndex;
      forcedOverloadIndex = retry.nextIndex;
      forcedTable = retry.table;
      forcedIdent = retry.ident;
      allowDiscardWarningForNextAttempt = false;
      allowBorrowingReceiverForNextAttempt = false;
      continue;
    }
  }
}

gen::GenerationResult Call::generateAttempt(
    gen::CodeGenerator &generator, std::optional<int> forcedOverloadIndex,
    links::SLinkedList<ast::Function, std::string> *forcedTable,
    const std::string &forcedIdent) {
  auto flexFunction = ast::Function();
  auto callFunction = ast::Function();
  auto shiftedFunction = ast::Function();
  auto publifyedFunction = ast::Function();
  bool immutableSymbol = false;
  auto copyReturnMetadata = [](ast::Function &dst, const ast::Function &src) {
    dst.type = src.type;
    dst.useType = src.useType.typeName.empty() ? src.type : src.useType;
    dst.optional = src.optional;
    dst.error = src.error;
    dst.returnImmutable = src.returnImmutable;
    dst.returnLowOwnership = src.returnLowOwnership;
    dst.returnPayloadLoan = src.returnPayloadLoan;
    dst.returnsLocal = src.returnsLocal;
  };

  auto file = asmc::File();
  std::vector<std::string> borrowedTemporaryOwners;
  std::string mod = "";
  ast::Function *func;
  bool checkArgs = true;
  links::SLinkedList<ast::Function, std::string> *overloadTable = nullptr;
  std::string overloadIdent;
  int currentOverloadIndex = -1;
  bool hasHiddenReceiver = false;
  bool hiddenReceiverConsumesParameter = false;
  int hiddenReceiverSlot = -1;
  std::string sinkReceiverIdent;
  bool sinkReceiverOwned = false;
  bool sinkReceiverIsField = false;
  std::string transferReceiverIdent;
  bool transferReceiverIsField = false;
  gen::LoanProvenance returnedLoanProvenance = gen::LoanProvenance::None;
  gen::scope::ScopeId returnedLoanScope = 0;
  auto includeLoanSource = [&](const gen::Expr &source) {
    if (source.loanProvenance == gen::LoanProvenance::None)
      return;
    if (returnedLoanProvenance == gen::LoanProvenance::None ||
        source.loanProvenance == gen::LoanProvenance::Lexical) {
      returnedLoanProvenance = source.loanProvenance;
      returnedLoanScope = source.loanScope;
    }
  };
  gen::Class *lazyConcreteClass = nullptr;
  ast::Function *lazyConcreteFunction = nullptr;
  this->modList.invert();
  this->modList.reset();
  std::string ident = this->ident;

  if (this->imbeddedNamespace.has_value()) {
    ident = this->imbeddedNamespace.value() + "." + this->modList.shift();
  }

  std::string nsp;
  if (generator.nameSpaceTable().contains(ident)) {
    nsp = generator.nameSpaceTable().get(ident) + ".";
    ident = nsp + this->modList.shift();
  }

  links::LinkedList<std::string> mods = links::LinkedList<std::string>();
  // first push rdx
  links::LinkedList<std::string> stack;

  generator.intArgsCounter() = 0;
  int argsCounter = 0;
  // True when func->argTypes counts the receiver as its first entry
  // (the publifyed-method path inserts it); on every other resolution
  // path argTypes holds only the callee's declared parameters.
  bool argTypesIncludeReceiver = false;
  std::string allMods = "";
  if (this->modList.pos == nullptr) {
    func = findFunctionByOverload(
        generator.nameTable(), ident, forcedOverloadIndex, forcedTable,
        forcedIdent, overloadTable, overloadIdent, currentOverloadIndex);
    if (func == nullptr) {
      auto f = findFunctionByOverload(
          generator.genericFunctions(), ident, forcedOverloadIndex, forcedTable,
          forcedIdent, overloadTable, overloadIdent, currentOverloadIndex);
      if (f != nullptr) {
        func = dynamic_cast<ast::Function *>(deepCopy(f));
        // get the argument types and create the map...
        std::unordered_map<std::string, std::string> genericMap;
        // loop through func.argTypes
        auto new_ident = func->ident.ident;

        for (int i = 0; i < this->genericTypes.size(); i++) {
          genericMap[func->genericTypes[i]] = this->genericTypes[i];
          new_ident += "." + this->genericTypes[i];
        }

        this->Args.invert();
        for (int i = 0; i < func->argTypes.size(); i++) {
          auto type = func->argTypes[i];

          for (const auto &genericType : func->genericTypes) {
            if (type.typeName == genericType &&
                genericMap.find(genericType) == genericMap.end()) {
              auto exprType = generator.InferExprType(this->Args.get(i));
              genericMap[genericType] = exprType;
              new_ident += "." + exprType;
            }
          }
        }
        this->Args.invert();

        func->replaceTypes(genericMap);
        if (func->when.has_value() &&
            !generator.whenSatisfied(func->when.value())) {
          this->requestOverloadRetry(
              generator, overloadTable, overloadIdent, currentOverloadIndex,
              "Generic constraints are not satisfied for function: " + ident);
        }
        func->ident.ident = new_ident;
        func->genericTypes.clear();
        func->scope = ast::ScopeMod::Private;
        func->globalLocked = true;
        func->wasGeneric = true;

        // Diagnostics raised while generating the specialized body
        // belong to the template's definition, not the call site:
        // carry the definition's file/source and the type map in an
        // instantiation frame for the generation below.
        gen::CodeGenerator::InstantiationFrame frame;
        {
          std::vector<std::string> orderedTypes;
          for (const auto &param : f->genericTypes) {
            auto it = genericMap.find(param);
            if (it != genericMap.end())
              orderedTypes.push_back(it->second);
          }
          frame.description =
              gen::utils::describeInstantiation(f->ident.ident, orderedTypes);
        }
        frame.definitionFile = func->definitionFile;
        frame.definitionSource = func->definitionSource;
        frame.genericMap = genericMap;
        frame.definitionLine = func->logicalLine;
        std::tie(frame.siteFile, frame.siteLine, frame.siteSource) =
            generator.instantiationSite();

        this->ident = func->ident.ident;
        if (!generator.suppressLazyMethodEmission()) {
          gen::InstantiationScope instantiationScope(generator, frame);
          bool generated = false;

          auto saveReturnType = generator.returnType();
          if (generator.generatedFunctionNames().find(new_ident) ==
              generator.generatedFunctionNames().end()) {
            gen::scope::ScopeManager::getInstance()->pushScope(true);
            // A later argument check can reject this candidate. Keep its
            // definition with the module, since it is now cached as emitted.
            generator.deferredMethods() << generator.GenSTMT(func);
            gen::scope::ScopeManager::getInstance()->popScope(&generator, file);
            generator.generatedFunctionNames().insert(new_ident);
            generated = true;
          } else {
            gen::scope::ScopeManager::getInstance()->pushScope(true);
            generator.GenSTMT(func);
            gen::scope::ScopeManager::getInstance()->popScope(&generator, file);
            generator.generatedFunctionNames().insert(new_ident);
            generated = true;
          }
          generator.returnType() = saveReturnType;

          // Get func from the name table so that it can be used with the
          // generated return type. Keep the original generic overload family
          // active so a later argument check can retry the next generic
          // overload instead of appending `_ovlN` to this concrete name.
          links::SLinkedList<ast::Function, std::string> *concreteTable =
              nullptr;
          std::string concreteIdent;
          int concreteIndex = -1;
          func = findFunctionByOverload(generator.nameTable(),
                                        func->ident.ident, forcedOverloadIndex,
                                        forcedTable, forcedIdent, concreteTable,
                                        concreteIdent, concreteIndex);
          if (func == nullptr) {
            generator.alert(
                "cannot find function after generic generation (this is a "
                "bug please report it): `" +
                    this->ident + "`" + (generated ? " (generated)" : ""),
                true, __FILE__, __LINE__);
          }
        }
        ident = this->ident;
      }
    }
    if (func == nullptr) {
      gen::Symbol *smbl = gen::scope::ScopeManager::getInstance()->get(ident);
      if (smbl == nullptr)
        smbl = generator.GlobalSymbolTable().search<std::string>(
            gen::utils::searchSymbol, ident);
      if (smbl != nullptr) {
        overloadTable = nullptr;
        overloadIdent.clear();
        currentOverloadIndex = -1;
        if (smbl->type.typeName == "adr" ||
            smbl->type.fPointerArgs.isFPointer) {
          ast::Var *var = new ast::Var();
          var->logicalLine = this->logicalLine;
          var->Ident = smbl->symbol;
          var->modList = links::LinkedList<std::string>();

          gen::Expr exp1 = generator.GenExpr(var, file);

          asmc::Mov *mov = new asmc::Mov();
          mov->logicalLine = this->logicalLine;
          mov->size = exp1.size;
          mov->from = exp1.access;
          mov->to = generator.registers()["%r11"]->get(exp1.size);
          file.text << mov;

          func = &flexFunction;
          func->logicalLine = this->logicalLine;
          func->ident.ident =
              '*' + generator.registers()["%r11"]->get(exp1.size);
          func->type.arraySize = 0;
          func->type.size = asmc::QWord;
          func->type.typeName = "--std--flex--function";
          func->useType = func->type;
          checkArgs = false;
          func->flex = true;
          if (smbl->type.fPointerArgs.returnType != nullptr) {
            func->type = *smbl->type.fPointerArgs.returnType;
            func->useType = func->type;
            func->argTypes = smbl->type.fPointerArgs.argTypes;
            func->req = smbl->type.fPointerArgs.requiredArgs;
            func->optConvertionIndices =
                smbl->type.fPointerArgs.optConvertionIndices;
            func->readOnly.assign(func->argTypes.size(), false);
            func->returnImmutable = smbl->type.fPointerArgs.returnImmutable;
            func->returnLowOwnership =
                smbl->type.fPointerArgs.returnLowOwnership;
            checkArgs = true;
          }
          func->useType = func->type;
        } else {
          // find the type of the object
          auto type = *generator.getType(smbl->type.typeName, file);
          auto cl = dynamic_cast<gen::Class *>(type);
          if (cl == nullptr)
            generator.alert("type is not a class " + smbl->type.typeName);
          auto f = findFunctionByOverload(
              cl->nameTable, "_call", forcedOverloadIndex, forcedTable,
              forcedIdent, overloadTable, overloadIdent, currentOverloadIndex);
          auto *resolvedCallClass = cl;
          auto tname = smbl->type.typeName;
          if (f == nullptr) {
            // check the parent
            auto parent = cl->parent;
            if (parent != nullptr) {
              f = findFunctionByOverload(parent->nameTable, "_call",
                                         forcedOverloadIndex, forcedTable,
                                         forcedIdent, overloadTable,
                                         overloadIdent, currentOverloadIndex);
              tname = parent->Ident;
              resolvedCallClass = parent;
              if (f == nullptr)
                generator.alert("cannot preform this on type " +
                                smbl->type.typeName +
                                " because it does not implement the "
                                "_call function");
            } else {
              generator.alert("cannot preform this on type " +
                              smbl->type.typeName +
                              " because it does not implement the _call "
                              "function");
            }
          }
          lazyConcreteClass = resolvedCallClass;
          lazyConcreteFunction = f;

          overloadTable = nullptr;
          overloadIdent.clear();
          currentOverloadIndex = -1;
          func = &callFunction;
          func->ident.ident = "pub_" + tname + "_" + f->ident.ident;
          copyReturnMetadata(*func, *f);
          func->req = f->req;
          func->optConvertionIndices = f->optConvertionIndices;
          func->argTypes = f->argTypes;
          func->readOnly = f->readOnly;
          auto var = new ast::Var();
          var->logicalLine = this->logicalLine;
          var->Ident = smbl->symbol;

          auto exp1 = generator.GenExpr(var, file);

          auto mov = new asmc::Mov();
          mov->logicalLine = this->logicalLine;
          mov->size = exp1.size;
          mov->from = exp1.access;
          mov->to = generator.intArgs()[argsCounter].get(exp1.size);
          file.text << mov;
          hasHiddenReceiver = true;
          includeLoanSource(exp1);
          argsCounter++;
        }
      };
    }
  } else {
    std::string pubname;
    gen::Symbol *sym = gen::scope::ScopeManager::getInstance()->get(ident);
    if (sym == nullptr) {
      generator.alert("cannot find object: " + ident);
    } else {
      if (sym->sold != -1) {
        generator.alert("variable " + ident + " was sold on line " +
                            std::to_string(sym->sold) + " and cannot be used",
                        true, __FILE__, __LINE__);
      }
      immutableSymbol = immutableSymbol || sym->readOnly;
      allMods += sym->symbol + ".";
    }

    ast::Type last = sym->type;
    std::string my = sym->symbol;
    // get the type of the original function

    int modCount = 0;
    while (this->modList.pos != nullptr) {
      auto type = *generator.getType(last.typeName, file);
      gen::Class *cl = dynamic_cast<gen::Class *>(type);
      if (cl != nullptr) {
        bool addPub = true;
        pubname = cl->Ident;
        std::string memberIdent = this->modList.touch();
        func = findFunctionByOverload(
            cl->nameTable, memberIdent, forcedOverloadIndex, forcedTable,
            forcedIdent, overloadTable, overloadIdent, currentOverloadIndex);
        gen::Class *resolvedMethodClass = cl;
        ast::Function *resolvedMethodFunction = func;
        gen::Class *parent = cl->parent;
        if (func == nullptr && parent) {
          func = findFunctionByOverload(
              parent->nameTable, memberIdent, forcedOverloadIndex, forcedTable,
              forcedIdent, overloadTable, overloadIdent, currentOverloadIndex);
          if (func != nullptr) {
            pubname = parent->Ident;
            resolvedMethodClass = parent;
            resolvedMethodFunction = func;
          }
        }
        bool shift = true;
        bool typedFunctionPointerField = false;
        if (func == nullptr) {
          std::string id = memberIdent;
          mods.push(id);
          sym = cl->SymbolTable.search<std::string>(gen::utils::searchSymbol,
                                                    memberIdent);
          // `adr` is AFlat's untyped function-pointer representation. Typed
          // function pointers carry argument metadata, but both forms lower to
          // an indirect call through the field value.
          if (sym != nullptr && (sym->type.fPointerArgs.isFPointer ||
                                 sym->type.typeName == "adr")) {
            typedFunctionPointerField = true;
            ast::Var *var = new ast::Var();
            var->logicalLine = this->logicalLine;
            var->Ident = ident;
            mods.invert();
            var->modList = mods;

            gen::Expr exp1 = generator.GenExpr(var, file);

            asmc::Mov *mov = new asmc::Mov();
            mov->logicalLine = this->logicalLine;
            mov->size = exp1.size;
            mov->from = exp1.access;
            mov->to = generator.registers()["%r11"]->get(exp1.size);
            file.text << mov;

            //

            overloadTable = nullptr;
            overloadIdent.clear();
            currentOverloadIndex = -1;
            func = &flexFunction;
            func->logicalLine = this->logicalLine;
            func->ident.ident =
                '*' + generator.registers()["%r11"]->get(exp1.size);
            func->type = sym->type;
            func->type.typeName = "--std--flex--function";
            checkArgs = false;
            func->type.size = asmc::QWord;
            func->flex = true;
            func->useType = func->type;

            if (sym->type.fPointerArgs.returnType != nullptr) {
              func->type = *sym->type.fPointerArgs.returnType;
              func->useType = func->type;
              func->argTypes = sym->type.fPointerArgs.argTypes;
              func->req = sym->type.fPointerArgs.requiredArgs;
              func->optConvertionIndices =
                  sym->type.fPointerArgs.optConvertionIndices;
              func->readOnly.assign(func->argTypes.size(), false);
              func->returnImmutable = sym->type.fPointerArgs.returnImmutable;
              func->returnLowOwnership =
                  sym->type.fPointerArgs.returnLowOwnership;
              checkArgs = true;
            }
            func->useType = func->type;

            addPub = false;
          } else if (sym == nullptr) {
            generator.alert("cannot find function " + memberIdent, true,
                            __FILE__, __LINE__);
          } else if (this->modList.pos->next == nullptr) {
            // find the type of the object
            if (parse::PRIMITIVE_TYPES.find(sym->type.typeName) !=
                parse::PRIMITIVE_TYPES.end())
              generator.alert(cl->Ident + "." + memberIdent +
                                  " is a field of type `" + sym->type.typeName +
                                  "` and is not callable",
                              true, __FILE__, __LINE__);
            auto objectType = *generator.getType(sym->type.typeName, file);
            auto objectClass = dynamic_cast<gen::Class *>(objectType);
            if (objectClass == nullptr)
              generator.alert(cl->Ident + "." + memberIdent +
                                  " is a field of type `" + sym->type.typeName +
                                  "` and is not callable",
                              true, __FILE__, __LINE__);
            auto f = findFunctionByOverload(
                objectClass->nameTable, "_call", forcedOverloadIndex,
                forcedTable, forcedIdent, overloadTable, overloadIdent,
                currentOverloadIndex);
            if (f == nullptr)
              generator.alert(cl->Ident + "." + memberIdent +
                                  " is a field of type `" + sym->type.typeName +
                                  "` and is not callable",
                              true, __FILE__, __LINE__);

            overloadTable = nullptr;
            overloadIdent.clear();
            currentOverloadIndex = -1;
            func = &shiftedFunction;
            func->ident = f->ident;
            copyReturnMetadata(*func, *f);
            func->req = f->req;
            func->argTypes = f->argTypes;
            func->optConvertionIndices = f->optConvertionIndices;
            func->safe = f->safe;
            func->readOnly = f->readOnly;
            pubname = sym->type.typeName;
            resolvedMethodClass = objectClass;
            resolvedMethodFunction = f;
            shift = false;
          }
        }
        if (func != nullptr) {
          if (func->sinksReceiver && !this->receiverTransfer) {
            const std::string receiverError =
                sym->owned
                    ? "sink overload `" + memberIdent +
                          "` requires ownership transfer; explicitly sell the "
                          "receiver with `$`"
                    : "sink overload `" + memberIdent +
                          "` requires an owned receiver, but the receiver is a "
                          "loan";
            this->requestOverloadRetry(generator, overloadTable, overloadIdent,
                                       currentOverloadIndex, receiverError);
          }
          if (!func->sinksReceiver && this->receiverTransfer &&
              !this->allowBorrowingReceiverFallback) {
            const bool explicitTransfer = this->receiverTransferExplicit;
            this->requestOverloadRetry(
                generator, overloadTable, overloadIdent, currentOverloadIndex,
                explicitTransfer
                    ? "explicitly transferred receiver requires a compatible "
                      "sink overload `" +
                          memberIdent + "`"
                    : "owned receiver prefers sink overload `" + memberIdent +
                          "`",
                explicitTransfer, !explicitTransfer, false, !explicitTransfer);
          }
          if (func->sinksReceiver) {
            sinkReceiverIdent = my;
            sinkReceiverOwned = sym->owned;
            sinkReceiverIsField = modCount != 0;
          }
          if (memberIdent == "__transfer_to__") {
            transferReceiverIdent = my;
            transferReceiverIsField = modCount != 0;
          }
          lazyConcreteClass = resolvedMethodClass;
          lazyConcreteFunction = resolvedMethodFunction;
          this->modList.shift();
          this->modList.invert();
          this->modList.reset();
          ast::Reference *ref = new ast::Reference();
          // Method receivers need the stored object pointer. Inline fields
          // already resolve to their embedded address in a register.
          ref->addressOf = false;
          ref->logicalLine = this->logicalLine;
          ref->Ident = my;
          ref->modList = this->modList;
          if (shift)
            ref->internal = true;
          mod = "pub_" + pubname + "_";
          if (!addPub)
            mod = "";

          if (immutableSymbol && !func->safe) {
            generator.alert("Immutable objects can only call safe functions: " +
                                allMods + mod + func->ident.ident,
                            true, __FILE__, __LINE__);
          }

          gen::Expr exp;
          exp = generator.GenExpr(ref, file);
          auto *receiverSource =
              gen::scope::ScopeManager::getInstance()->get(my);
          if (receiverSource == nullptr)
            receiverSource = sym;
          gen::Expr receiverLoan;
          receiverLoan.loanProvenance = receiverSource->loanProvenance;
          receiverLoan.loanScope = receiverSource->loanScope;
          includeLoanSource(receiverLoan);
          asmc::Movq *mov = new asmc::Movq();
          mov->logicalLine = this->logicalLine;
          asmc::Mov *mov2 = new asmc::Mov();
          mov2->logicalLine = this->logicalLine;
          asmc::Push *push = new asmc::Push();
          push->logicalLine = this->logicalLine;

          mov2->size = asmc::QWord;

          // GenExpr has already materialized register-backed receivers.  A
          // register access is the object pointer itself; dereferencing it
          // here would treat the first object field as another pointer and
          // can crash before the method is entered.
          mov->from = (!exp.access.empty() && exp.access.front() == '%')
                          ? exp.access
                          : '(' + exp.access + ')';
          mov->to = generator.registers()["%eax"]->get(asmc::QWord);
          mov2->from = generator.registers()["%eax"]->get(asmc::QWord);
          mov2->to = generator.intArgs()[argsCounter].get(asmc::QWord);
          push->op = generator.intArgs()[argsCounter].get(asmc::QWord);
          stack << generator.intArgs()[argsCounter].get(asmc::QWord);
          hasHiddenReceiver = true;
          hiddenReceiverConsumesParameter = typedFunctionPointerField;

          argsCounter++;
          file.text << push;
          file.text << mov;
          file.text << mov2;

          if (!shift) {
            this->modList.shift();
            this->modList.invert();
            this->modList.reset();
            auto var = new ast::Var();
            var->logicalLine = this->logicalLine;
            var->Ident = ident;
            var->modList = this->modList;
            var->internal = true;
            this->Args.invert();
            this->Args.push(var);
            this->Args.invert();
          }
          break;
        }
      }
      mods.push(this->modList.shift());
      immutableSymbol = immutableSymbol || sym->readOnly;
      last = sym->type;
      allMods += sym->symbol + ".";
      modCount++;
    };
  };

  if (this->publify != "") {
    func = &publifyedFunction;
    func->ident.ident = "pub_" + this->publify + "_" + ident;
    func->type.typeName = this->publify;
    func->type.size = asmc::QWord;
    func->scopeName = this->publify;
    if (ident != "init" && ident != "del" && !this->slick) {
      // find the function in the class
      gen::Class *cl =
          dynamic_cast<gen::Class *>(*generator.typeList()[this->publify]);
      if (cl != nullptr) {
        ast::Function *f = findFunctionByOverload(
            cl->nameTable, ident, forcedOverloadIndex, forcedTable, forcedIdent,
            overloadTable, overloadIdent, currentOverloadIndex);
        if (f == nullptr) {
          generator.alert("cannot find function: " + ident + " in class " +
                          this->publify);
        };
        lazyConcreteClass = cl;
        lazyConcreteFunction = f;
        func->ident.ident = "pub_" + this->publify + "_" + f->ident.ident;
        copyReturnMetadata(*func, *f);
        func->scope = f->scope;
        func->scopeName = f->scopeName;
        ast::Type t;
        t.typeName = cl->Ident;
        t.size = asmc::QWord;
        func->argTypes = f->argTypes;
        func->argTypes.insert(func->argTypes.begin(), t);
        argTypesIncludeReceiver = true;
        func->readOnly = f->readOnly;
        func->readOnly.insert(func->readOnly.begin(), true);
        func->req = f->req + 1;
        if (immutableSymbol && !f->safe) {
          generator.alert("Immutable objects can only call safe functions: " +
                              func->ident.ident,
                          true, __FILE__, __LINE__);
        }
      };
    } else {
      argsCounter++;
      hasHiddenReceiver = true;
      // find the class
      gen::Type *type = *generator.getType(this->publify, file);
      gen::Class *cl = dynamic_cast<gen::Class *>(type);
      if (cl == nullptr)
        generator.alert("not a class: " + this->publify);
      ast::Function *f = findFunctionByOverload(
          cl->nameTable, ident, forcedOverloadIndex, forcedTable, forcedIdent,
          overloadTable, overloadIdent, currentOverloadIndex);
      if (f == nullptr)
        generator.alert("cannot find function: " + ident + " in " + cl->Ident);
      lazyConcreteClass = cl;
      lazyConcreteFunction = f;
      func->ident.ident = "pub_" + this->publify + "_" + f->ident.ident;
      func->argTypes = f->argTypes;
      func->req = f->req;
      func->readOnly = f->readOnly;
      copyReturnMetadata(*func, *f);
      if (immutableSymbol && !f->safe) {
        generator.alert("Immutable objects can only call safe functions: " +
                            func->ident.ident,
                        true, __FILE__, __LINE__);
      }
    }
    mod = "";
  }

  // Constructors receive their allocated instance in %rdi and do not use the
  // caller-owned local-return ABI, even when their implicit Self return has
  // local-return metadata.  Treating an initializer as a local return shifts
  // its first explicit argument from %rsi to %rdx and corrupts the call.
  const bool isConstructor = this->publify != "" && hasHiddenReceiver;
  // A call that explicitly requests the local-return storage overload
  // (preferLocalReturn) uses the local-return ABI even when it arrives
  // constructor-shaped (publify + slick): an imply-built `__from__`
  // conversion has no enclosing `new` providing its result storage, so
  // the caller must allocate that storage itself and have the result
  // marked as a stack object. NewExpr's own init calls never set
  // preferLocalReturn and keep the constructor treatment above.
  const bool returnsLocal = func != nullptr && func->returnsLocal &&
                            (!isConstructor || this->preferLocalReturn);
  const bool hasCallableReceiver = hasHiddenReceiver && !isConstructor;

  asmc::Push *push = new asmc::Push();
  push->logicalLine = this->logicalLine;
  push->op = generator.registers()["%rdx"]->get(asmc::QWord);
  file.text << push;
  stack << push->op;

  if (returnsLocal)
    argsCounter = 1;

  if (hasCallableReceiver || isConstructor) {
    // A constructor's instance arrives in %rdi, set by the enclosing
    // `new` before its arguments are evaluated. Argument expressions may
    // themselves use the local-return ABI, whose calls restore their own
    // return destination into %rdi -- clobbering the instance pointer
    // before the initializer runs. Preserve the receiver in a frame slot
    // (as for callable receivers) and reload it just before the call.
    ast::Type receiverType("adr", asmc::QWord);
    hiddenReceiverSlot = gen::scope::ScopeManager::getInstance()->assign(
        "", receiverType, false, false);
    auto saveReceiver = new asmc::Mov();
    saveReceiver->logicalLine = this->logicalLine;
    saveReceiver->size = asmc::QWord;
    saveReceiver->from = generator.registers()["%rdi"]->get(asmc::QWord);
    saveReceiver->to = "-" + std::to_string(hiddenReceiverSlot) + "(%rbp)";
    file.text << saveReceiver;
  }
  // Ordinary method calls have already reserved the receiver slot while
  // resolving the member expression.  Only a local-return method needs one
  // additional slot: %rdi becomes the return destination and the receiver
  // moves to %rsi.
  if (hasCallableReceiver && returnsLocal)
    argsCounter++;

  // The preallocated instance is the sole implicit constructor argument.
  // Nested expressions may use the regular local-return ABI, but must not
  // change the initializer's explicit-argument register base. A
  // local-return __from__ conversion is the exception: its callee
  // reserves both the destination register and the `my` register
  // before its declared arguments, so explicit arguments start one
  // register later (the destination doubles as `my`; see the reload
  // below).
  if (isConstructor)
    argsCounter = returnsLocal ? 2 : 1;

  if (func == nullptr) {
    generator.alert("Cannot Find Function: " + ident + allMods, true, __FILE__,
                    __LINE__);
  }

  int localReturnDestinationSlot = -1;
  int localReturnStorageOffset = -1;
  gen::CodeGenerator::StackCleanup localReturnCleanup{};
  std::string localReturnTypeName;
  if (returnsLocal) {
    localReturnTypeName = func->toExpr(generator).type;
    // Use getType's result directly: the recorded name may be bare
    // while the class is registered under its qualified identity.
    auto **entry = generator.getType(localReturnTypeName, file);
    auto *objectType = entry == nullptr ? nullptr : *entry;
    auto *unionType = dynamic_cast<gen::Union *>(objectType);
    auto *classType = dynamic_cast<gen::Class *>(objectType);
    int bytes = unionType != nullptr
                    ? unionType->largestSize + 4
                    : (classType != nullptr
                           ? classType->instanceSize
                           : (objectType == nullptr ? 0 : objectType->size));
    if (bytes <= 0)
      generator.alert("cannot determine local return storage size for " +
                          localReturnTypeName,
                      true, __FILE__, __LINE__);
    ast::Type storageType(localReturnTypeName, asmc::Byte);
    storageType.arraySize = bytes;
    localReturnStorageOffset = gen::scope::ScopeManager::getInstance()->assign(
        "", storageType, false, false);
    if (classType != nullptr && classType->nameTable["del"] != nullptr)
      localReturnCleanup =
          generator.registerStackCleanup(localReturnStorageOffset);
    localReturnDestinationSlot =
        gen::scope::ScopeManager::getInstance()->assign(
            "", ast::Type("adr", asmc::QWord), false, false);
    auto *destination = new asmc::Lea();
    destination->logicalLine = this->logicalLine;
    destination->from =
        "-" + std::to_string(localReturnStorageOffset) + "(%rbp)";
    destination->to = generator.registers()["%rax"]->get(asmc::QWord);
    file.text << destination;
    auto *saveDestination = new asmc::Mov();
    saveDestination->logicalLine = this->logicalLine;
    saveDestination->size = asmc::QWord;
    saveDestination->from = generator.registers()["%rax"]->get(asmc::QWord);
    saveDestination->to =
        "-" + std::to_string(localReturnDestinationSlot) + "(%rbp)";
    file.text << saveDestination;
    if (localReturnCleanup.objectOffset != 0)
      file << generator.emitStackCleanupRegistration(localReturnCleanup,
                                                     localReturnTypeName);
  }

  if (func->scope == ast::Private && func->scopeName != "global") {
    if (generator.scope() == nullptr)
      generator.alert("attempt to this private function: " + allMods +
                      func->ident.ident + " from global scope");
    if (func->scopeName != generator.scope()->Ident)
      generator.alert("Attempt to this private function " + allMods +
                      func->ident.ident + " from wrong scope: " +
                      generator.scope()->Ident + " != " + func->scopeName);
  }

  // Lambda-kind overload selection. A lambda literal's type is fixed
  // by its kind before any code is generated for it: a synchronous
  // lambda has function type `R<args...>`, an `async fn` literal has
  // task-factory type `task<R><args...>`. Sequential probing cannot
  // select on that distinction: an `adr` parameter silently decays
  // either kind, so it wins over a kind-matching candidate declared
  // later, and generating a lambda against a candidate of the wrong
  // kind fails fatally (or corrupts generator state) instead of
  // falling through to the candidate that matches. So, before any
  // argument is generated, classify the family's candidates by how
  // their parameters accept this call's lambda literals and, when the
  // resolved candidate is not the one the lambda kinds select, retry
  // directly at the selected candidate. Only lambda kind is judged
  // here; every other argument keeps the ordinary probe-and-check
  // path below, and a family whose parameters make no lambda
  // distinction resolves exactly as before.
  if (checkArgs && overloadTable != nullptr && currentOverloadIndex >= 0 &&
      !overloadIdent.empty()) {
    // Read the arguments in source order (the same invert/read/invert
    // the generic path uses above).
    this->Args.invert();
    std::vector<ast::Expr *> orderedArgs;
    for (int i = 0; i < this->Args.count; i++)
      orderedArgs.push_back(this->Args.get(i));
    this->Args.invert();

    struct LambdaArgument {
      int paramIndex;
      bool isAsync;
    };
    std::vector<LambdaArgument> lambdaArguments;
    const int lambdaParamOffset = hiddenReceiverConsumesParameter ? 1 : 0;
    for (int i = 0; i < static_cast<int>(orderedArgs.size()); i++) {
      auto *lambda = dynamic_cast<ast::Lambda *>(orderedArgs[i]);
      if (lambda != nullptr && lambda->function != nullptr)
        lambdaArguments.push_back(
            LambdaArgument{i + lambdaParamOffset, lambda->function->isAsync});
    }

    if (!lambdaArguments.empty()) {
      auto candidateAt = [&](int index) -> ast::Function * {
        std::string key = overloadIdent;
        if (index > 0)
          key += "_ovl" + std::to_string(index);
        return (*overloadTable)[key];
      };
      int familySize = 0;
      while (candidateAt(familySize) != nullptr)
        familySize++;
      int currentPosition = -1;
      for (int i = 0; i < familySize; i++) {
        if (candidateAt(i) == func) {
          currentPosition = i;
          break;
        }
      }
      if (currentPosition >= 0) {
        // Verdicts: 0 rejects a lambda kind, 1 accepts only through
        // `adr`, 2 accepts through a kind-matching function type, 3
        // makes no lambda distinction.
        auto classify = [&](ast::Function *candidate) {
          bool sawExact = false;
          bool sawWeak = false;
          for (const auto &argument : lambdaArguments) {
            if (argument.paramIndex >=
                static_cast<int>(candidate->argTypes.size()))
              return 0;
            const ast::Type &param =
                candidate->argTypes.at(argument.paramIndex);
            if (param.typeName == "adr") {
              sawWeak = true;
              continue;
            }
            if (param.fPointerArgs.isFPointer &&
                param.fPointerArgs.returnType != nullptr) {
              const bool paramIsTask =
                  param.fPointerArgs.returnType->typeName.rfind("task<", 0) ==
                  0;
              if (paramIsTask != argument.isAsync)
                return 0;
              sawExact = true;
            }
          }
          if (sawExact)
            return 2;
          if (sawWeak)
            return 1;
          return 3;
        };
        const int currentVerdict = classify(func);
        if (currentVerdict == 0 || currentVerdict == 1) {
          // Walk the family in the order the retry machinery visits
          // it: return-storage-adjusted positions from the current
          // candidate upward.
          int firstNonReject = -1;
          int firstExact = -1;
          int position = currentPosition;
          for (int steps = 0; steps <= familySize && firstExact < 0; steps++) {
            const int adjusted = selectReturnStorageOverload(
                *overloadTable, overloadIdent, position, preferLocalReturn);
            ast::Function *candidate =
                adjusted < familySize ? candidateAt(adjusted) : nullptr;
            if (candidate == nullptr)
              break;
            if (candidate != func) {
              const int verdict = classify(candidate);
              if (verdict == 2)
                firstExact = adjusted;
              else if (firstNonReject < 0 && verdict != 0)
                firstNonReject = adjusted;
            }
            position = adjusted + 1;
            if (position >= familySize)
              break;
          }
          const int chosen = firstExact >= 0       ? firstExact
                             : currentVerdict == 0 ? firstNonReject
                                                   : -1;
          if (chosen >= 0) {
            // Retry directly at the selected candidate; the fresh
            // attempt recomputes every piece of candidate-derived
            // state above for the right function.
            throw OverloadRetry(chosen, overloadTable, overloadIdent,
                                "lambda argument kind selects another "
                                "overload of " +
                                    ident,
                                false);
          }
          if (currentVerdict == 0) {
            // No candidate in the family accepts this lambda kind:
            // fail here, before the lambda is generated against a
            // parameter of the wrong kind, with a diagnostic that
            // names the mismatch.
            for (const auto &argument : lambdaArguments) {
              if (argument.paramIndex >=
                  static_cast<int>(func->argTypes.size()))
                continue;
              const ast::Type &param = func->argTypes.at(argument.paramIndex);
              if (!param.fPointerArgs.isFPointer ||
                  param.fPointerArgs.returnType == nullptr)
                continue;
              const bool paramIsTask =
                  param.fPointerArgs.returnType->typeName.rfind("task<", 0) ==
                  0;
              if (paramIsTask == argument.isAsync)
                continue;
              std::string paramSpelling =
                  param.fPointerArgs.returnType->typeName + "<";
              for (size_t a = 0; a < param.fPointerArgs.argTypes.size(); a++) {
                if (a > 0)
                  paramSpelling += ", ";
                paramSpelling += param.fPointerArgs.argTypes[a].typeName;
              }
              paramSpelling += ">";
              this->requestOverloadRetry(
                  generator, overloadTable, overloadIdent, currentOverloadIndex,
                  std::string("cannot pass a") +
                      (argument.isAsync ? "n async" : " synchronous") +
                      " function as argument " +
                      std::to_string(argument.paramIndex + 1) + " of `" +
                      ident + "`: the parameter expects a" +
                      (paramIsTask ? "n async" : " synchronous") +
                      " function of type `" + paramSpelling + "`");
            }
            this->requestOverloadRetry(
                generator, overloadTable, overloadIdent, currentOverloadIndex,
                "no overload of `" + ident +
                    "` accepts the provided function argument");
          }
        }
      }
    }
  }

  this->Args.invert();
  this->Args.reset();

  links::LinkedList<ast::Expr *> args;
  struct SavedArg {
    int index;
    asmc::Size size;
    asmc::OpType op;
    std::string access;
  };
  std::vector<SavedArg> savedArgs;
  int defaultStackArguments = 0;
  int i = 0;
  const int implicitArgOffset = hiddenReceiverConsumesParameter ? 1 : 0;
  if (this->Args.trail() + implicitArgOffset < func->req)
    this->requestOverloadRetry(
        generator, overloadTable, overloadIdent, currentOverloadIndex,
        "Too few arguments for function: " + ident +
            " expected: " + std::to_string(func->argTypes.size()) +
            " got: " + std::to_string(this->Args.trail() + implicitArgOffset));

  // create a string of argTypes
  std::string argTypesString = "";
  for (auto arg : func->argTypes) {
    argTypesString += arg.typeName + ", ";
  }
  if (argTypesString.size() > 1)
    argTypesString = argTypesString.substr(0, argTypesString.size() - 2);

  // Argument slots already reserved before the explicit arguments:
  // the hidden receiver and/or the local-return destination. The
  // callee's declared parameters occupy the slots after these.
  const int implicitArgSlots = argsCounter;

  while (this->Args.trail() > 0) {
    args.push(this->Args.touch());
    ast::Expr *rem = this->Args.touch();
    ast::Expr *arg = this->Args.shift();
    const int paramIndex = i + implicitArgOffset;
    // check if the argument is a reference
    std::string typeHint = "";
    bool rValue = false;
    bool materializeBorrowedTemporary = false;
    if (checkArgs) {
      auto var = dynamic_cast<ast::Var *>(arg);
      if (var != nullptr) {
        auto sym = gen::scope::ScopeManager::getInstance()->get(var->Ident);
        if (!sym) {
          sym = generator.GlobalSymbolTable().search<std::string>(
              gen::utils::searchSymbol, var->Ident);
        }
        if (sym && func) {
          if (paramIndex < func->readOnly.size() && sym->readOnly &&
              !func->readOnly[paramIndex]) {
            this->requestOverloadRetry(
                generator, overloadTable, overloadIdent, currentOverloadIndex,
                "Cannot pass immutable variable `" + var->Ident +
                    "` to mutable function argument: " + func->ident.ident);
          }
        }
      }
      if (paramIndex >= func->argTypes.size()) {
        generator.logicalLine() = arg->logicalLine;
        this->requestOverloadRetry(
            generator, overloadTable, overloadIdent, currentOverloadIndex,
            "Too many arguments for function: " + ident +
                " expected: " + std::to_string(func->argTypes.size()) +
                " got: " + std::to_string(paramIndex + 1));
      }
      if (func->argTypes.at(paramIndex).isReference) {
        auto toReg = new ast::Reference();
        auto var = dynamic_cast<ast::Var *>(arg);
        if (var == nullptr) {
          this->requestOverloadRetry(
              generator, overloadTable, overloadIdent, currentOverloadIndex,
              "Attempted to pass an rvalue to a reference");
        }
        auto sym = gen::scope::ScopeManager::getInstance()->get(var->Ident);
        if (!sym) {
          sym = generator.GlobalSymbolTable().search<std::string>(
              gen::utils::searchSymbol, var->Ident);
        }

        if (!sym) {
          generator.alert("cannot find symbol: " + var->Ident);
        }
        if (sym->mutable_ == false && func->mutability[paramIndex]) {
          this->requestOverloadRetry(
              generator, overloadTable, overloadIdent, currentOverloadIndex,
              "cannot pass a const reference to a mutable argument: " +
                  var->Ident);
        } else if (func->mutability[paramIndex]) {
          gen::scope::ScopeManager::getInstance()->addAssign(sym->symbol);
          // A mutable raw-address reference can populate a class-valued output
          // slot (for example, a C API returning an owned object through T**).
          // Once the call writes that slot, the caller owns the resulting
          // class value and may explicitly transfer it with `$`.
          if (func->argTypes.at(paramIndex).typeName == "adr") {
            auto **symbolType = generator.typeList()[sym->type.typeName];
            if (symbolType != nullptr &&
                dynamic_cast<gen::Class *>(*symbolType) != nullptr) {
              sym->owned = true;
            }
          }
        }
        if (!var) {
          this->requestOverloadRetry(generator, overloadTable, overloadIdent,
                                     currentOverloadIndex,
                                     "A reference can only point to an lvalue");
        }
        toReg->Ident = var->Ident;
        toReg->modList = var->modList;
        toReg->logicalLine = var->logicalLine;
        arg = toReg;
      }
      if (func->argTypes.at(paramIndex).isRvalue) {
        rValue = true;
        auto **expectedType =
            generator.typeList()[func->argTypes.at(paramIndex).typeName];
        const bool expectsOwnedClass =
            expectedType != nullptr &&
            dynamic_cast<gen::Class *>(*expectedType) != nullptr;
        // make sure that its not a var
        auto var = dynamic_cast<ast::Var *>(arg);
        if (expectsOwnedClass && var != nullptr && var->Ident != "NULL" &&
            !var->selling) {
          this->requestOverloadRetry(
              generator, overloadTable, overloadIdent, currentOverloadIndex,
              "Attempted to pass an lvalue (" + var->Ident + ") to an rvalue");
        }
      }
      typeHint = func->argTypes.at(paramIndex).typeName;
    }
    if (arg == nullptr) {
      generator.alert("Argument " + std::to_string(i + 1) +
                      " is null in function call: " + ident);
    }
    const bool localArgument =
        checkArgs && func->argTypes.at(paramIndex).isLocal;
    // When the argument still has to be checked against the parameter
    // (checkArgs), its first generation is a probe: it learns the
    // value's type and ownership shape for the checks below without
    // committing anything. If ensureAssignable converts the argument,
    // the converted expression's generation -- which regenerates the
    // argument inside the conversion -- is the only effective one; if
    // it does not, the argument is generated for real just after the
    // check. Generating the argument for real up front and again
    // inside a conversion sold a `$` argument twice (the second sell
    // was rejected as a re-use of a sold variable) and ran a nested
    // call argument twice. Return probes its expression the same way.
    gen::Expr exp;
    bool argConverted = false;
    if (checkArgs) {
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
        exp = generator.GenExpr(arg, probeFile, asmc::AUTO, typeHint,
                                localArgument);
      } catch (...) {
        gen::scope::ScopeManager::getInstance()->restoreOwnershipState(
            ownershipBeforeProbe);
        if (generator.currentFunction() != nullptr)
          generator.currentFunction()->asyncStateCounter =
              asyncStateBeforeProbe;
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
    } else {
      exp = generator.GenExpr(arg, file, asmc::AUTO, typeHint, localArgument);
    }
    const bool stackArgument = exp.storageOrigin == gen::StorageOrigin::Stack;
    if (localArgument && !stackArgument &&
        parse::PRIMITIVE_TYPES.count(exp.type) == 0)
      this->requestOverloadRetry(
          generator, overloadTable, overloadIdent, currentOverloadIndex,
          "A local argument requires a stack-local value");
    // A __from__ conversion is the one sink whose consumption of a
    // stack value the compiler itself arranges: the conversion
    // protocol consumes the argument during construction (transfer
    // out of it, or copy), and the delivery below heap-boxes the
    // stack source so the callee receives an ordinary owned heap
    // value, exactly as if the caller had sold a heap object. This
    // is what lets a stack-produced value (a list literal's
    // raw_buffer shell, a direct construction) convert at typed
    // boundaries; ordinary sink parameters keep the local-parameter
    // requirement unchanged.
    // The resolved function's ident is publified
    // (`pub_<qualified scope>_<class>___from__`), so match the
    // protocol name as a suffix as well as in bare form.
    const bool fromConversion =
        func != nullptr &&
        (func->ident.ident == "__from__" ||
         (func->ident.ident.size() > 9 &&
          func->ident.ident.compare(func->ident.ident.size() - 9, 9,
                                    "___from__") == 0));
    // The check below judges the value the sink will actually
    // receive. When the argument's type is not directly assignable
    // to the parameter, ensureAssignable may convert it first (a
    // raw_buffer sold into a vector sink converts through __from__,
    // and the sink receives the conversion's heap result, not the
    // stack shell) -- so the rejection is only final when no
    // conversion is pending. A failed conversion attempt produces
    // its own diagnostic in ensureAssignable.
    const bool conversionPending =
        checkArgs && func != nullptr &&
        paramIndex < static_cast<int>(func->argTypes.size()) &&
        !generator.canAssign(func->argTypes.at(paramIndex), exp.type, "", false,
                             false);
    if (rValue && stackArgument && !localArgument && !fromConversion &&
        !conversionPending)
      this->requestOverloadRetry(
          generator, overloadTable, overloadIdent, currentOverloadIndex,
          "A stack-local value requires a local consuming parameter");
    if (!exp.passable)
      this->requestOverloadRetry(
          generator, overloadTable, overloadIdent, currentOverloadIndex,
          "Cannot pass an lvalue of safe type " + exp.type + " to a function");
    const bool isOptionSomeSink =
        (moduleid::bareClassName(this->publify) == "option" ||
         ident.find("option") != std::string::npos ||
         (func != nullptr &&
          moduleid::bareClassName(func->scopeName) == "option")) &&
        (ident.find("Some") != std::string::npos ||
         (func != nullptr &&
          func->ident.ident.find("Some") != std::string::npos));

    const bool hasParamType = checkArgs && paramIndex < func->argTypes.size();
    const ast::Type *paramType =
        hasParamType ? &func->argTypes.at(paramIndex) : nullptr;
    if (paramType != nullptr &&
        (paramType->isLoan ||
         (func->returnPayloadLoan && !paramType->isRvalue)))
      includeLoanSource(exp);
    const bool paramConsumesOwnedValue =
        paramType != nullptr && paramType->isRvalue;
    // af_free is the ownership endpoint for a raw object allocation. A `$`
    // passed to it is intentionally no longer owned by the caller, so do not
    // create the hidden owner used to keep ordinary borrowed temporaries alive.
    const bool explicitDeallocationTransfer =
        ident == "af_free" && exp.transferExplicit;

    if (!isOptionSomeSink && checkArgs && exp.owned &&
        dynamic_cast<ast::Var *>(arg) == nullptr && paramType != nullptr &&
        !paramConsumesOwnedValue && !explicitDeallocationTransfer &&
        !paramType->isRvalue && exp.type != "void" &&
        parse::PRIMITIVE_TYPES.find(exp.type) == parse::PRIMITIVE_TYPES.end()) {
      auto t = generator.typeList()[exp.type];
      if (t && (*t)->uniqueType) {
        std::string ownershipDiagnostic =
            "owned temporary of type `" + exp.type +
            "` cannot be passed to non-consuming argument " +
            std::to_string(i + 1) + " of function `" + ident +
            "`; bind it to a symbol with a lifetime or use an "
            "ownership-consuming parameter";
        bool hasAlternativeOverload = false;
        if (!this->allowDiscardWarning && overloadTable != nullptr &&
            currentOverloadIndex >= 0 && !overloadIdent.empty()) {
          int nextIndex = currentOverloadIndex + 1;
          if (nextIndex > 0) {
            std::string nextCandidate = overloadIdent;
            nextCandidate += "_ovl" + std::to_string(nextIndex);
            hasAlternativeOverload = (*overloadTable)[nextCandidate] != nullptr;
          }
        }
        if (hasAlternativeOverload) {
          this->requestOverloadRetry(generator, overloadTable, overloadIdent,
                                     currentOverloadIndex, ownershipDiagnostic,
                                     false, true, true);
        } else {
          const bool scalarReturn =
              parse::PRIMITIVE_TYPES.find(func->type.typeName) !=
                  parse::PRIMITIVE_TYPES.end() &&
              func->type.typeName != "adr" && func->type.typeName != "generic";
          if (func->type.typeName != "void" && !scalarReturn)
            generator.alert(ownershipDiagnostic, true, __FILE__, __LINE__);
          materializeBorrowedTemporary = true;
        }
      }
    }
    if (!exp.owned && rValue) {
      auto **argumentType = generator.typeList()[exp.type];
      if (argumentType != nullptr &&
          dynamic_cast<gen::Class *>(*argumentType) != nullptr &&
          exp.storageOrigin != gen::StorageOrigin::Stack) {
        this->requestOverloadRetry(
            generator, overloadTable, overloadIdent, currentOverloadIndex,
            "Attempted to pass an unowned rvalue of type `" + exp.type +
                "` to a function argument that expects to take ownership.  "
                "Consider using the sell operator `$` or ensure that the "
                "value is dynamically allocated (statically allocated "
                "references ar considered to be borrowed from the stack)");
      }
    }
    // Scalars are passed by value, so an immutable result can safely be
    // copied into an ordinary scalar parameter.  The immutable-binding rule
    // protects object/reference lifetimes; applying it to primitives makes a
    // nested call such as echo(add(1.25, 2.25)) spuriously retry overloads.
    const bool passesPrimitiveByValue =
        parse::PRIMITIVE_TYPES.find(exp.type) != parse::PRIMITIVE_TYPES.end();
    if (exp.requiresImmutableBinding && !passesPrimitiveByValue) {
      bool paramImmutable = false;
      if (checkArgs && paramIndex < func->readOnly.size()) {
        paramImmutable = func->readOnly[paramIndex];
      }
      if (!paramImmutable) {
        auto source = exp.immutableBindingSource.empty()
                          ? std::string("this expression")
                          : exp.immutableBindingSource;
        this->requestOverloadRetry(
            generator, overloadTable, overloadIdent, currentOverloadIndex,
            "Argument " + std::to_string(i + 1) + " receives value from `" +
                source + "` which must be bound to an immutable parameter",
            false);
      }
    }

    if (checkArgs) {
      if (i >= func->argTypes.size()) {
        generator.logicalLine() = arg->logicalLine;
        this->requestOverloadRetry(
            generator, overloadTable, overloadIdent, currentOverloadIndex,
            "Too many arguments for function: " + ident +
                " expected: " + std::to_string(func->argTypes.size()) +
                " got: " + std::to_string(i + 1));
      };
      bool canRetry = overloadTable != nullptr && currentOverloadIndex >= 0 &&
                      !overloadIdent.empty();
      auto ensureAssignable = [&](gen::Expr &value) {
        // Integer arguments are judged by the conversion classifier:
        // a literal by its value, a typed value by range. A pair the
        // classifier accepts needs no canAssign/imply detour, and a
        // checked-required pair cannot be implied into existence.
        if (const gen::utils::IntTypeInfo *paramInfo =
                gen::utils::classifiableIntType(
                    func->argTypes.at(i).typeName)) {
          std::int64_t literalValue = 0;
          if (gen::utils::integerLiteralValue(rem, literalValue))
            return gen::utils::literalFits(literalValue, *paramInfo) ||
                   (paramInfo->widthBytes == 8 &&
                    gen::utils::longLiteralSource(rem));
          if (gen::utils::classifiableIntType(value.type) != nullptr) {
            const gen::utils::ConversionKind kind =
                gen::utils::classifyConversion(value.type,
                                               func->argTypes.at(i).typeName);
            return kind == gen::utils::ConversionKind::Identity ||
                   kind == gen::utils::ConversionKind::Lossless;
          }
        }
        if (generator.canAssign(func->argTypes.at(i), value.type, "", false,
                                false)) {
          return true;
        }
        try {
          ast::Expr *init =
              generator.imply(rem, func->argTypes.at(i).typeName, !canRetry);
          if (init == nullptr)
            return false;
          auto prev = value;
          value = generator.GenExpr(init, file);
          value.adoptImmutableRequirement(prev);
          argConverted = true;
        } catch (const err::Exception &) {
          return false;
        }
        return generator.canAssign(func->argTypes.at(i), value.type, "", false,
                                   false);
      };

      if (!ensureAssignable(exp)) {
        // An integer pair the classifier rejects gets the conversion
        // diagnostic, not the generic irreconcilable-types error --
        // but only once no further overload candidate can take the
        // argument (a lone function still carries an overload table,
        // so canRetry alone does not settle this).
        bool hasNextOverload = false;
        if (overloadTable != nullptr && currentOverloadIndex >= 0 &&
            !overloadIdent.empty()) {
          const std::string nextCandidate =
              overloadIdent + "_ovl" + std::to_string(currentOverloadIndex + 1);
          hasNextOverload = (*overloadTable)[nextCandidate] != nullptr;
        }
        if (!hasNextOverload) {
          if (const gen::utils::IntTypeInfo *paramInfo =
                  gen::utils::classifiableIntType(
                      func->argTypes.at(i).typeName)) {
            std::int64_t literalValue = 0;
            if (gen::utils::integerLiteralValue(rem, literalValue) &&
                !gen::utils::literalFits(literalValue, *paramInfo) &&
                !(paramInfo->widthBytes == 8 &&
                  gen::utils::longLiteralSource(rem)))
              generator.alert(gen::utils::literalRangeDiagnostic(
                                  literalValue, func->argTypes.at(i).typeName),
                              true, __FILE__, __LINE__);
            if (gen::utils::classifiableIntType(exp.type) != nullptr &&
                gen::utils::classifyConversion(exp.type,
                                               func->argTypes.at(i).typeName) ==
                    gen::utils::ConversionKind::CheckedRequired)
              generator.alert(gen::utils::implicitConversionDiagnostic(
                                  exp.type, func->argTypes.at(i).typeName),
                              true, __FILE__, __LINE__);
          }
        }
        std::string mismatchMessage = gen::utils::format(
            "function {} expected type `{}` but received type `{}` these "
            "types are irreconcilable the argument type(s) are ({})",
            ident, func->argTypes.at(i).typeName, exp.type, argTypesString);
        if (canRetry) {
          this->requestOverloadRetry(generator, overloadTable, overloadIdent,
                                     currentOverloadIndex, mismatchMessage);
        } else {
          generator.canAssign(func->argTypes.at(i), exp.type, mismatchMessage);
        }
      }
      auto *expectedEntry = generator.typeList()[func->argTypes.at(i).typeName];
      auto *actualEntry = generator.typeList()[exp.type];
      if (func->argTypes.at(i).isRvalue && expectedEntry != nullptr &&
          (*expectedEntry)->uniqueType && actualEntry != nullptr &&
          dynamic_cast<gen::Class *>(*actualEntry) != nullptr &&
          func->argTypes.at(i).typeName != exp.type) {
        this->requestOverloadRetry(
            generator, overloadTable, overloadIdent, currentOverloadIndex,
            "cannot transfer concrete type `" + exp.type + "` as `" +
                func->argTypes.at(i).typeName +
                "`; convert it to the declared owning type first");
      }
    };
    if (checkArgs && !argConverted) {
      // No conversion: the probe above committed nothing, so generate
      // the argument for real now -- this is its only effective
      // generation. (A converted argument was already generated for
      // real by ensureAssignable, inside the conversion.)
      exp = generator.GenExpr(arg, file, asmc::AUTO, typeHint, localArgument);
      if (rValue && exp.storageOrigin == gen::StorageOrigin::Stack) {
        if (fromConversion)
          // The box takes over the value's contents and cleanup
          // record; the callee consumes it as an owned heap value.
          generator.heapBox(exp, file);
        else
          file << generator.emitStackCleanupTransfer(exp);
      }
    }
    if (checkArgs && argConverted && rValue &&
        exp.storageOrigin == gen::StorageOrigin::Stack && !localArgument) {
      // A conversion produced a stack value for a consuming
      // parameter (a `-> local` __from__ result): box it, so the
      // sink receives an owned heap value as it would from a sold
      // heap object. (The common conversion, the heap NewExpr
      // delivery, already arrives as a heap value and skips this.)
      generator.heapBox(exp, file);
    }
    // A conversion also decides ownership of the value the callee
    // receives: the borrowed-temporary check above judged the
    // UNCONVERTED expression (for a string literal, just an `adr`),
    // so it created no owner -- but the converted value is a fresh
    // owned heap temporary of a unique class (a uni_string built
    // from the literal) delivered to a non-consuming parameter.
    // Enroll it in the same hidden owner used for directly written
    // temporaries, so it is destroyed after the call instead of
    // leaking once per call.
    if (checkArgs && argConverted && !materializeBorrowedTemporary &&
        exp.owned && exp.storageOrigin != gen::StorageOrigin::Stack &&
        paramType != nullptr && !paramType->isRvalue &&
        !paramConsumesOwnedValue && !isOptionSomeSink &&
        !explicitDeallocationTransfer && exp.type != "void" &&
        parse::PRIMITIVE_TYPES.find(exp.type) == parse::PRIMITIVE_TYPES.end()) {
      auto *convertedEntry = generator.typeList()[exp.type];
      if (convertedEntry != nullptr && (*convertedEntry)->uniqueType)
        materializeBorrowedTemporary = true;
    }
    // Convert the argument value to the parameter's width before it
    // is saved and marshalled: a lossless integer conversion emits a
    // real extension staged through %rbx, and a literal that fits is
    // materialized at the parameter width by widening the move. This
    // is what makes print_num(-10) print -10: the argument arrives at
    // the width the callee reads.
    if (paramType != nullptr && exp.op != asmc::Float) {
      if (const gen::utils::IntTypeInfo *paramInfo =
              gen::utils::classifiableIntType(paramType->typeName)) {
        std::int64_t literalValue = 0;
        if (gen::utils::integerLiteralValue(arg, literalValue)) {
          if (gen::utils::literalFits(literalValue, *paramInfo) ||
              (paramInfo->widthBytes == 8 &&
               gen::utils::longLiteralSource(arg)))
            exp.size = paramType->size;
        } else {
          const gen::utils::IntTypeInfo *argInfo =
              gen::utils::classifiableIntType(exp.type);
          gen::utils::ConversionKind argConversion =
              gen::utils::ConversionKind::NotConvertible;
          if (argInfo != nullptr) {
            argConversion =
                gen::utils::classifyConversion(*argInfo, *paramInfo);
          } else if (exp.type == "number") {
            // A computed value of literal provenance has i32
            // provenance, as at the declaration boundary.
            argInfo = gen::utils::intTypeInfo("i32");
            const gen::utils::ConversionKind asI32 =
                gen::utils::classifyConversion(*argInfo, *paramInfo);
            if (asI32 == gen::utils::ConversionKind::Lossless ||
                asI32 == gen::utils::ConversionKind::Identity)
              argConversion = asI32;
            else
              argInfo = nullptr;
          }
          if (argConversion == gen::utils::ConversionKind::Lossless &&
              argInfo != nullptr &&
              argInfo->widthBytes < paramInfo->widthBytes) {
            if (!argInfo->isSigned && argInfo->widthBytes < 4) {
              auto *zero = new asmc::Xor();
              zero->logicalLine = this->logicalLine;
              zero->op1 = generator.registers()["%rbx"]->get(asmc::QWord);
              zero->op2 = zero->op1;
              zero->size = asmc::QWord;
              file.text << zero;
            }
            auto *stage = new asmc::Mov();
            stage->logicalLine = this->logicalLine;
            stage->size = exp.size;
            stage->op = exp.op;
            stage->from = exp.access;
            stage->to = generator.registers()["%rbx"]->get(exp.size);
            file.text << stage;
            if (argInfo->isSigned)
              generator.emitIntegerExtension(file, "%rbx", *argInfo,
                                             *paramInfo);
            exp.access = generator.registers()["%rbx"]->get(paramType->size);
            exp.size = paramType->size;
          }
        }
      }
    }
    if (materializeBorrowedTemporary) {
      const auto ownerName =
          "$" + std::to_string(generator.tempCount()++) + "_call_owner";
      ast::Type ownerType(exp.type, exp.size);
      ownerType.opType = exp.op;
      const int ownerSlot = gen::scope::ScopeManager::getInstance()->assign(
          ownerName, ownerType, false, false);
      auto *owner = gen::scope::ScopeManager::getInstance()->get(ownerName);
      owner->owned = true;

      emitMovToSlot(file, generator, exp,
                    "-" + std::to_string(ownerSlot) + "(%rbp)",
                    this->logicalLine);
      borrowedTemporaryOwners.push_back(ownerName);
    }

    i++;
    ast::Type savedType(exp.type, exp.size);
    savedType.opType = exp.op;
    int savedArgSlot = gen::scope::ScopeManager::getInstance()->assign(
        "", savedType, false, false);
    emitMovToSlot(file, generator, exp,
                  "-" + std::to_string(savedArgSlot) + "(%rbp)",
                  this->logicalLine);
    savedArgs.push_back({argsCounter, exp.size, exp.op,
                         "-" + std::to_string(savedArgSlot) + "(%rbp)"});
    // The argument value is saved above before any register is reused.  Only
    // the first six arguments have a destination register; overflow values
    // are marshalled onto the outgoing stack after every expression has been
    // evaluated.
    if (argsCounter < static_cast<int>(generator.intArgs().size()) &&
        exp.op == asmc::Float) {
      ast::Type fl = ast::Type();
      fl.typeName = "float";
      fl.size = asmc::DWord;
      int bytemod =
          gen::scope::ScopeManager::getInstance()->assign("", fl, false, false);
      asmc::Mov *mov = new asmc::Mov();
      mov->op = asmc::Float;
      mov->logicalLine = this->logicalLine;
      mov->size = exp.size;
      mov->from = exp.access;
      mov->to = generator.registers()["%xmm0"]->get(exp.size);
      file.text << mov;

      asmc::Mov *mov2 = new asmc::Mov();
      mov2->op = asmc::Float;
      mov2->logicalLine = this->logicalLine;
      mov2->size = exp.size;
      mov2->from = generator.registers()["%xmm0"]->get(exp.size);
      mov2->to = "-" + std::to_string(bytemod) + "(%rbp)";
      file.text << mov2;
      // move to eax

      // clear out eax
      asmc::Xor *xory = new asmc::Xor();
      xory->logicalLine = this->logicalLine;
      xory->op1 = generator.registers()["%eax"]->get(asmc::QWord);
      xory->op2 = generator.registers()["%eax"]->get(asmc::QWord);
      xory->size = asmc::QWord;
      file.text << xory;

      asmc::Mov *mov3 = new asmc::Mov();
      mov3->logicalLine = this->logicalLine;
      mov3->size = asmc::DWord;
      mov3->from = "-" + std::to_string(bytemod) + "(%rbp)";
      mov3->to = generator.registers()["%eax"]->get(asmc::DWord);
      file.text << mov3;

      asmc::Push *pushArg = new asmc::Push();
      pushArg->logicalLine = this->logicalLine;

      pushArg->op = generator.intArgs()[argsCounter].get(asmc::QWord);
      stack << pushArg->op;

      file.text << pushArg;

      asmc::Mov *mov4 = new asmc::Mov();
      mov4->logicalLine = this->logicalLine;
      mov4->size = asmc::DWord;
      mov4->from = generator.registers()["%eax"]->get(asmc::DWord);
      mov4->to = generator.intArgs()[argsCounter].get(asmc::DWord);
      file.text << mov4;
    } else if (argsCounter < static_cast<int>(generator.intArgs().size())) {
      asmc::Mov *mov = new asmc::Mov();
      mov->logicalLine = this->logicalLine;
      asmc::Mov *mov2 = new asmc::Mov();
      mov2->logicalLine = this->logicalLine;
      asmc::Push *pushArg = new asmc::Push();
      pushArg->logicalLine = this->logicalLine;
      mov->size = exp.size;
      mov2->size = exp.size;

      mov->from = exp.access;
      mov->to = generator.registers()["%eax"]->get(exp.size);
      mov2->from = generator.registers()["%eax"]->get(exp.size);
      mov2->to = generator.intArgs()[argsCounter].get(exp.size);
      pushArg->op = generator.intArgs()[argsCounter].get(asmc::QWord);
      stack << generator.intArgs()[argsCounter].get(asmc::QWord);

      file.text << pushArg;
      file.text << mov;
      file.text << mov2;
    };
    argsCounter++;
  };

  ensureLazyConcreteGenericMethod(generator, lazyConcreteClass,
                                  lazyConcreteFunction, file);

  // Materialize omitted optional arguments. A `*` (defaulted) or `?`
  // (optional) parameter reads as zero/NULL when the caller omits it,
  // and omission is only possible for a trailing suffix of the
  // parameter list, so every declared parameter slot past the provided
  // arguments must be zeroed here; otherwise the callee reads whatever
  // the preceding code left in the argument register or stack slot
  // (finding #21: string/uni_string trim stripped a garbage character
  // on most call sequences). argsCounter is the next free argument
  // slot and the declared parameters begin after implicitArgSlots.
  // func->argTypes counts the receiver as a parameter only where it
  // was inserted (publifyed methods) or where the receiver consumes a
  // parameter of a function-pointer field, so discount it there. The
  // previous argsUsed accounting mixed the two conventions: on the
  // member-resolution path argTypes excluded the receiver while
  // argsCounter included it, so the fill never ran for methods, and
  // on the publifyed path it always overfilled by one slot.
  const int declaredParams =
      static_cast<int>(func->argTypes.size()) -
      ((argTypesIncludeReceiver || hiddenReceiverConsumesParameter) ? 1 : 0);
  const int totalArgSlots = implicitArgSlots + declaredParams;
  while (argsCounter < totalArgSlots) {
    if (argsCounter < static_cast<int>(generator.intArgs().size())) {
      auto *move = new asmc::Mov();
      move->logicalLine = this->logicalLine;
      move->size = asmc::QWord;
      move->from = "$0";
      move->to = generator.intArgs()[argsCounter].get(asmc::QWord);
      file.text << move;
    } else {
      ++defaultStackArguments;
    }
    argsCounter++;
  }

  const int outgoingStackArguments =
      std::max(0, argsCounter - static_cast<int>(generator.intArgs().size()));
  const int preservedStackSlots = stack.count;
  // Generated function frames leave %rsp 8 bytes off a 16-byte boundary.
  // Account for both the pre-existing preservation pushes and the outgoing
  // arguments so %rsp is 16-byte aligned immediately before `call`.
  // Preserve the established register-only call sequence. Stack-argument
  // calls need an explicit alignment calculation because their new outgoing
  // area changes %rsp immediately before the call.
  const bool needsAlignmentPadding =
      outgoingStackArguments != 0 &&
      (preservedStackSlots + outgoingStackArguments) % 2 == 0;
  if (needsAlignmentPadding) {
    auto *pad = new asmc::Subq();
    pad->logicalLine = this->logicalLine;
    pad->op1 = "$8";
    pad->op2 = "%rsp";
    file.text << pad;
  }

  // Defaults are the highest-numbered arguments, so they must be pushed
  // first.  This leaves argument six at the top of the outgoing area, where
  // the callee reads it from 16(%rbp).
  for (int index = 0; index < defaultStackArguments; ++index) {
    auto *push = new asmc::Push();
    push->logicalLine = this->logicalLine;
    push->op = "$0";
    file.text << push;
  }
  for (auto savedArg = savedArgs.rbegin(); savedArg != savedArgs.rend();
       ++savedArg) {
    if (savedArg->index < static_cast<int>(generator.intArgs().size()))
      continue;
    auto *load = new asmc::Mov();
    load->logicalLine = this->logicalLine;
    load->size = savedArg->size;
    // Floating values use the compiler's existing integer bit-pattern ABI at
    // function boundaries; load their bits through %rax before pushing.
    load->op = asmc::Hard;
    load->from = savedArg->access;
    load->to = generator.registers()["%rax"]->get(savedArg->size);
    file.text << load;

    auto *push = new asmc::Push();
    push->logicalLine = this->logicalLine;
    push->op = generator.registers()["%rax"]->get(asmc::QWord);
    file.text << push;
  }

  for (const auto &savedArg : savedArgs) {
    if (savedArg.index >= generator.intArgs().size()) {
      continue;
    }
    auto reload = new asmc::Mov();
    reload->logicalLine = this->logicalLine;
    reload->size = savedArg.size;
    reload->op = savedArg.op;
    reload->from = savedArg.access;
    reload->to = savedArg.op == asmc::Float
                     ? generator.registers()["%xmm0"]->get(savedArg.size)
                     : generator.intArgs()[savedArg.index].get(savedArg.size);
    file.text << reload;
  }

  if (hasCallableReceiver) {
    auto restoreReceiver = new asmc::Mov();
    restoreReceiver->logicalLine = this->logicalLine;
    restoreReceiver->size = asmc::QWord;
    restoreReceiver->from = "-" + std::to_string(hiddenReceiverSlot) + "(%rbp)";
    restoreReceiver->to =
        generator.intArgs()[returnsLocal ? 1 : 0].get(asmc::QWord);
    file.text << restoreReceiver;
  }

  if (isConstructor) {
    auto restoreReceiver = new asmc::Mov();
    restoreReceiver->logicalLine = this->logicalLine;
    restoreReceiver->size = asmc::QWord;
    restoreReceiver->from = "-" + std::to_string(hiddenReceiverSlot) + "(%rbp)";
    restoreReceiver->to = generator.registers()["%rdi"]->get(asmc::QWord);
    file.text << restoreReceiver;
  }

  if (returnsLocal) {
    auto *restoreDestination = new asmc::Mov();
    restoreDestination->logicalLine = this->logicalLine;
    restoreDestination->size = asmc::QWord;
    restoreDestination->from =
        "-" + std::to_string(localReturnDestinationSlot) + "(%rbp)";
    restoreDestination->to = generator.registers()["%rdi"]->get(asmc::QWord);
    file.text << restoreDestination;
  }

  if (isConstructor && returnsLocal) {
    // A local-return __from__ conversion has no separate receiver:
    // the callee reserves the `my` register after the destination,
    // and the constructed object IS the result, so `my` is the
    // destination storage itself.
    auto *restoreMy = new asmc::Mov();
    restoreMy->logicalLine = this->logicalLine;
    restoreMy->size = asmc::QWord;
    restoreMy->from =
        "-" + std::to_string(localReturnDestinationSlot) + "(%rbp)";
    restoreMy->to = generator.intArgs()[1].get(asmc::QWord);
    file.text << restoreMy;
  }

  // ------------------------------------------------------------------
  // OPTRES Part A -- compiler-known option/result operations.
  //
  // When the finally-resolved callee is one of the stdlib option/result
  // union's hot loan methods (expect / unwrap / expectErr / unwrapErr /
  // isSome / isNone / isOk / isErr), lower it inline as a tag test
  // instead of emitting a call to the generic union method body. The
  // stdlib bodies are matches on the tag: the hot path is exactly
  // "compare tag, produce payload", and the cold path is a panic call
  // -- which is also why an asm-level inliner can never inline them
  // (they are not leaves). The inline form keeps the panic a call on
  // the cold branch only, with the caller's own message argument, so
  // panic behavior and messages are identical.
  //
  // Identity is by type, not by name alone: the receiver class must be
  // the union instantiated from the stdlib's Utils/option.af or
  // Utils/result.af, structurally confirmed against its variant names,
  // and the resolved overload must match the stdlib signature shape.
  // Sink overloads are excluded -- they move the payload out and
  // invalidate the union (real ownership effects) and keep the ordinary
  // call path. Anything that fails a check falls back to the call.
  // ------------------------------------------------------------------
  auto tryInlineOptionResultIntrinsic = [&]() -> bool {
    if (!hasCallableReceiver || returnsLocal || isConstructor ||
        func->sinksReceiver || func->flex)
      return false;
    // Overloaded methods can carry their overload-table key as the
    // ident ("expect_ovl1"); dispatch on the base name.
    std::string methodName = func->ident.ident;
    if (const auto ovl = methodName.rfind("_ovl");
        ovl != std::string::npos && ovl + 4 < methodName.size() &&
        std::all_of(methodName.begin() + ovl + 4, methodName.end(), [](char c) {
          return std::isdigit(static_cast<unsigned char>(c));
        }))
      methodName = methodName.substr(0, ovl);
    const bool isTagTest = methodName == "isSome" || methodName == "isNone" ||
                           methodName == "isOk" || methodName == "isErr";
    const bool isExpect = methodName == "expect" || methodName == "unwrap" ||
                          methodName == "expectErr" ||
                          methodName == "unwrapErr";
    if (!isTagTest && !isExpect)
      return false;

    gen::Class *receiverClass = lazyConcreteClass;
    if (receiverClass == nullptr && !func->scopeName.empty() &&
        func->scopeName != "global") {
      auto **entry = generator.typeList()[func->scopeName];
      if (entry != nullptr)
        receiverClass = dynamic_cast<gen::Class *>(*entry);
    }
    auto *un = dynamic_cast<gen::Union *>(receiverClass);
    if (un == nullptr || !un->uniqueType || un->aliases.size() != 2)
      return false;

    // Stdlib origin: the union template must come from the stdlib's
    // Utils/option.af or Utils/result.af.
    bool optionFamily = false;
    bool resultFamily = false;
    {
      const std::string &origin = un->templateModuleFile;
      const auto slash = origin.find_last_of("/\\");
      const std::string base =
          slash == std::string::npos ? origin : origin.substr(slash + 1);
      const bool inUtils = origin.find("/Utils/") != std::string::npos ||
                           origin.rfind("Utils/", 0) == 0;
      if (base == "option.af" && inUtils)
        optionFamily = true;
      else if (base == "result.af" && inUtils)
        resultFamily = true;
      else if (un->Ident.rfind("Utils$option$option", 0) == 0)
        optionFamily = true;
      else if (un->Ident.rfind("Utils$result$result", 0) == 0)
        resultFamily = true;
    }
    if (!optionFamily && !resultFamily)
      return false;

    auto aliasIndex = [&](const char *name) {
      for (size_t i = 0; i < un->aliases.size(); i++)
        if (un->aliases[i].name == name)
          return static_cast<int>(i);
      return -1;
    };
    const int valueIdx = aliasIndex(optionFamily ? "Some" : "Ok");
    const int otherIdx = aliasIndex(optionFamily ? "None" : "Err");
    if (valueIdx < 0 || otherIdx < 0)
      return false;

    const std::string raxD = generator.registers()["%rax"]->get(asmc::DWord);
    const std::string rdiQ = generator.registers()["%rdi"]->get(asmc::QWord);
    auto emitTagLoad = [&]() {
      auto *load = new asmc::Mov();
      load->logicalLine = this->logicalLine;
      load->size = asmc::DWord;
      load->from = std::to_string(un->largestSize) + "(" + rdiQ + ")";
      load->to = raxD;
      file.text << load;
    };
    auto emitCmpTag = [&](int idx) {
      auto *cmp = new asmc::Cmp();
      cmp->logicalLine = this->logicalLine;
      cmp->size = asmc::DWord;
      cmp->from = "$" + std::to_string(idx);
      cmp->to = raxD;
      file.text << cmp;
    };

    if (isTagTest) {
      if (!savedArgs.empty() || func->type.typeName != "bool")
        return false;
      const int trueIdx = (methodName == "isSome" || methodName == "isOk")
                              ? valueIdx
                              : otherIdx;
      emitTagLoad();
      emitCmpTag(trueIdx);
      auto *sete = new asmc::Sete();
      sete->logicalLine = this->logicalLine;
      sete->op = generator.registers()["%rax"]->get(asmc::Byte);
      file.text << sete;
      return true;
    }

    // expect / unwrap / expectErr / unwrapErr.
    const bool errSide = methodName == "expectErr" || methodName == "unwrapErr";
    if (errSide && !resultFamily)
      return false;
    const int successIdx = errSide ? otherIdx : valueIdx;
    const auto &successAlias = un->aliases[successIdx];
    if (!std::holds_alternative<ast::Type *>(successAlias.value))
      return false;
    const ast::Type *payload = std::get<ast::Type *>(successAlias.value);
    if (payload->arraySize != 1)
      return false;

    const bool hasMsg = methodName == "expect" || methodName == "expectErr";
    std::string cstrLabel; // empty when the message is a raw adr
    if (hasMsg) {
      if (savedArgs.size() != 1)
        return false;
      // The message argument must already sit in intArgs()[1] (%rsi) as
      // a hard qword; verify against the marshalled-argument record
      // rather than assuming the layout.
      bool msgReady = false;
      for (const auto &saved : savedArgs)
        if (saved.index == 1 && saved.op == asmc::Hard &&
            saved.size == asmc::QWord)
          msgReady = true;
      if (!msgReady)
        return false;
      if (func->argTypes.size() !=
          static_cast<size_t>(argTypesIncludeReceiver ? 2 : 1))
        return false;
      const ast::Type &msgType = func->argTypes.back();
      if (msgType.typeName != "adr") {
        // String-class message: the body panics with msg.cstr().
        gen::Class *msgClass = nullptr;
        auto **entry = generator.typeList()[msgType.typeName];
        if (entry != nullptr)
          msgClass = dynamic_cast<gen::Class *>(*entry);
        if (msgClass == nullptr) {
          const std::string wanted = moduleid::bareTypeName(msgType.typeName);
          int matches = 0;
          for (auto *candidate : generator.typeList()) {
            if (candidate != nullptr &&
                moduleid::bareTypeName(candidate->Ident) == wanted) {
              auto *asClass = dynamic_cast<gen::Class *>(candidate);
              if (asClass != nullptr) {
                msgClass = asClass;
                matches++;
              }
            }
          }
          if (matches != 1)
            msgClass = nullptr;
        }
        if (msgClass == nullptr)
          return false;
        auto *cstr = msgClass->nameTable["cstr"];
        if (cstr == nullptr)
          return false;
        const std::string scopeName =
            cstr->scopeName != "global" ? cstr->scopeName : msgType.typeName;
        cstrLabel = "pub_" + scopeName + "_" + cstr->ident.ident;
      }
    } else if (!savedArgs.empty()) {
      return false;
    }

    auto *panicFunc = generator.nameTable()["panic"];
    if (panicFunc == nullptr)
      return false;
    const std::string panicLabel = panicFunc->ident.ident;

    // Payload production, mirroring the match binding in the stdlib
    // body: a loan payload is the pointer stored at offset 0, a
    // primitive payload is the value stored at offset 0 (floats travel
    // in %xmm0), and a class payload is the object stored inline at
    // offset 0, so its address is the union's base pointer.
    enum class PayloadKind { LoanPointer, Primitive, FloatPrim, BasePointer };
    PayloadKind kind;
    if (payload->isLoan) {
      kind = PayloadKind::LoanPointer;
    } else if (parse::PRIMITIVE_TYPES.find(payload->typeName) !=
               parse::PRIMITIVE_TYPES.end()) {
      if (payload->size == asmc::AUTO)
        return false;
      kind = payload->opType == asmc::Float ? PayloadKind::FloatPrim
                                            : PayloadKind::Primitive;
    } else {
      gen::Class *payloadClass = nullptr;
      auto **entry = generator.typeList()[payload->typeName];
      if (entry != nullptr)
        payloadClass = dynamic_cast<gen::Class *>(*entry);
      if (payloadClass == nullptr || payloadClass->dynamic ||
          payload->typeName == "any")
        return false;
      kind = PayloadKind::BasePointer;
    }

    const int site = generator.labelCount()++;
    const std::string hotLabel = ".optres_hot_" + std::to_string(site);
    const std::string endLabel = ".optres_end_" + std::to_string(site);

    std::string literalLabel;
    if (!hasMsg) {
      // unwrap family: materialize the stdlib body's fixed panic
      // message as a string literal in this module. NOTE: these texts
      // are the messages written in libraries/std/src/Utils/option.af
      // and result.af; if the stdlib text changes, this table must
      // change with it.
      const char *message = methodName == "unwrap"
                                ? (optionFamily ? "unwrapped bad value"
                                                : "Failed to unwrap value")
                                : "Expected Err";
      literalLabel = ".stroptres" + std::to_string(site);
      auto *label = new asmc::Label();
      label->logicalLine = this->logicalLine;
      label->label = literalLabel;
      auto *strLit = new asmc::StringLiteral();
      strLit->logicalLine = this->logicalLine;
      strLit->value = message;
      file.data << label;
      file.data << strLit;
    }

    emitTagLoad();
    emitCmpTag(successIdx);
    auto *je = new asmc::Je();
    je->logicalLine = this->logicalLine;
    je->to = hotLabel;
    file.text << je;

    // Cold path: set up %rdi and call panic. panic does not return; the
    // trailing jump mirrors the body structure for the unreachable
    // fall-through.
    if (hasMsg) {
      auto *movMsg = new asmc::Mov();
      movMsg->logicalLine = this->logicalLine;
      movMsg->size = asmc::QWord;
      movMsg->from = generator.registers()["%rsi"]->get(asmc::QWord);
      movMsg->to = rdiQ;
      file.text << movMsg;
      if (!cstrLabel.empty()) {
        auto *callCstr = new asmc::Call();
        callCstr->logicalLine = this->logicalLine;
        callCstr->function = cstrLabel;
        file.text << callCstr;
        auto *movRes = new asmc::Mov();
        movRes->logicalLine = this->logicalLine;
        movRes->size = asmc::QWord;
        movRes->from = generator.registers()["%rax"]->get(asmc::QWord);
        movRes->to = rdiQ;
        file.text << movRes;
      }
    } else {
      auto *movLit = new asmc::Mov();
      movLit->logicalLine = this->logicalLine;
      movLit->size = asmc::QWord;
      movLit->from = "$" + literalLabel;
      movLit->to = rdiQ;
      file.text << movLit;
    }
    auto *callPanic = new asmc::Call();
    callPanic->logicalLine = this->logicalLine;
    callPanic->function = panicLabel;
    file.text << callPanic;
    auto *jmpEnd = new asmc::Jmp();
    jmpEnd->logicalLine = this->logicalLine;
    jmpEnd->to = endLabel;
    file.text << jmpEnd;

    auto *hot = new asmc::Label();
    hot->logicalLine = this->logicalLine;
    hot->label = hotLabel;
    file.text << hot;

    auto emitPayloadLoad = [&](asmc::Size size, asmc::OpType op,
                               const std::string &to) {
      auto *load = new asmc::Mov();
      load->logicalLine = this->logicalLine;
      load->op = op;
      load->size = size;
      load->from = "(" + rdiQ + ")";
      load->to = to;
      file.text << load;
    };
    switch (kind) {
    case PayloadKind::LoanPointer:
      emitPayloadLoad(asmc::QWord, asmc::Hard,
                      generator.registers()["%rax"]->get(asmc::QWord));
      break;
    case PayloadKind::Primitive:
      emitPayloadLoad(payload->size, asmc::Hard,
                      generator.registers()["%rax"]->get(payload->size));
      break;
    case PayloadKind::FloatPrim:
      emitPayloadLoad(payload->size, asmc::Float,
                      generator.registers()["%xmm0"]->get(payload->size));
      break;
    case PayloadKind::BasePointer: {
      auto *mov = new asmc::Mov();
      mov->logicalLine = this->logicalLine;
      mov->size = asmc::QWord;
      mov->from = rdiQ;
      mov->to = generator.registers()["%rax"]->get(asmc::QWord);
      file.text << mov;
      break;
    }
    }

    auto *end = new asmc::Label();
    end->logicalLine = this->logicalLine;
    end->label = endLabel;
    file.text << end;
    return true;
  };

  // ------------------------------------------------------------------
  // SLOTPTR -- compiler-known unchecked slot access for raw_buffer.
  //
  // raw_buffer.__slot_ptr__(index) is a compiler contract in the same
  // family as __adopt__ / __transfer_to__: its stdlib body is the bare
  // address computation `head + index * type_size` -- no bounds check,
  // no lock, no result wrapping -- and it exists so stdlib collection
  // internals can scan a buffer's slots without paying the checked
  // accessor stack (lock guard + result + option) on every step. When
  // the finally-resolved callee is that method on the stdlib's own
  // raw_buffer (template instantiated from Collections/raw_buffer.af,
  // structurally confirmed), lower it inline to exactly that
  // computation and skip the call. The lowering is semantically
  // identical to the source body, which remains the fallback for any
  // call shape that fails a check, so this changes no behavior -- it
  // only removes the call from the stdlib's hottest internal scans.
  // ------------------------------------------------------------------
  auto tryInlineSlotPtrIntrinsic = [&]() -> bool {
    if (!hasCallableReceiver || returnsLocal || isConstructor ||
        func->sinksReceiver || func->flex)
      return false;
    // Overloaded methods can carry their overload-table key as the
    // ident ("__slot_ptr___ovl1"); dispatch on the base name.
    std::string methodName = func->ident.ident;
    if (const auto ovl = methodName.rfind("_ovl");
        ovl != std::string::npos && ovl + 4 < methodName.size() &&
        std::all_of(methodName.begin() + ovl + 4, methodName.end(), [](char c) {
          return std::isdigit(static_cast<unsigned char>(c));
        }))
      methodName = methodName.substr(0, ovl);
    if (methodName != "__slot_ptr__")
      return false;
    // The result is an adr and the single index argument must already
    // sit in intArgs()[1] (%rsi) as a hard qword; verify against the
    // marshalled-argument record rather than assuming the layout.
    if (func->type.typeName != "adr")
      return false;
    if (func->argTypes.empty() || func->argTypes.back().typeName != "usize")
      return false;
    if (savedArgs.size() != 1 || savedArgs[0].index != 1 ||
        savedArgs[0].op != asmc::Hard || savedArgs[0].size != asmc::QWord)
      return false;

    gen::Class *receiverClass = lazyConcreteClass;
    if (receiverClass == nullptr && !func->scopeName.empty() &&
        func->scopeName != "global") {
      auto **entry = generator.typeList()[func->scopeName];
      if (entry != nullptr)
        receiverClass = dynamic_cast<gen::Class *>(*entry);
    }
    if (receiverClass == nullptr || receiverClass->dynamic)
      return false;
    // Stdlib origin: the class template must come from the stdlib's
    // Collections/raw_buffer.af. A user class that happens to share
    // the name keeps the ordinary call path (to its own body).
    {
      const std::string &origin = receiverClass->templateModuleFile;
      const auto slash = origin.find_last_of("/\\");
      const std::string base =
          slash == std::string::npos ? origin : origin.substr(slash + 1);
      const bool inCollections =
          origin.find("/Collections/") != std::string::npos ||
          origin.rfind("Collections/", 0) == 0;
      if (!(base == "raw_buffer.af" && inCollections) &&
          receiverClass->Ident.rfind("Collections$raw_buffer$raw_buffer", 0) !=
              0)
        return false;
    }
    // bareClassName keeps a generic class's <...> suffix; compare the
    // head segment only.
    const std::string bareName = moduleid::bareClassName(receiverClass->Ident);
    if (bareName.substr(0, bareName.find('<')) != "raw_buffer")
      return false;

    // Field offsets come from the class layout itself, never assumed:
    // head (adr) and type_size (usize) must exist with those types.
    auto fieldOffset = [&](const std::string &name,
                           const std::string &typeName) -> int {
      auto *sym = receiverClass->SymbolTable.search<std::string>(
          gen::utils::searchSymbol, name);
      if (sym == nullptr || sym->type.typeName != typeName || sym->local)
        return -1;
      return sym->byteMod -
             gen::utils::sizeToInt(sym->type.size) * sym->type.arraySize;
    };
    const int headOffset = fieldOffset("head", "adr");
    const int typeSizeOffset = fieldOffset("type_size", "usize");
    if (headOffset < 0 || typeSizeOffset < 0)
      return false;

    const std::string rdiQ = generator.registers()["%rdi"]->get(asmc::QWord);
    const std::string rsiQ = generator.intArgs()[1].get(asmc::QWord);
    const std::string raxQ = generator.registers()["%rax"]->get(asmc::QWord);

    auto *load = new asmc::Mov();
    load->logicalLine = this->logicalLine;
    load->size = asmc::QWord;
    load->from = std::to_string(typeSizeOffset) + "(" + rdiQ + ")";
    load->to = raxQ;
    file.text << load;

    auto *mul = new asmc::Mul();
    mul->logicalLine = this->logicalLine;
    mul->size = asmc::QWord;
    mul->op1 = rsiQ;
    mul->op2 = raxQ;
    file.text << mul;

    auto *add = new asmc::Add();
    add->logicalLine = this->logicalLine;
    add->size = asmc::QWord;
    add->op1 = std::to_string(headOffset) + "(" + rdiQ + ")";
    add->op2 = raxQ;
    file.text << add;
    return true;
  };

  // this->Args = args;
  this->Args.invert();
  if (!tryInlineSlotPtrIntrinsic() && !tryInlineOptionResultIntrinsic()) {
    asmc::Call *calls = new asmc::Call;
    calls->logicalLine = this->logicalLine;

    calls->function = mod + func->ident.ident;
    file.text << calls;
  }
  const int outgoingStackBytes =
      outgoingStackArguments * 8 + (needsAlignmentPadding ? 8 : 0);
  if (outgoingStackBytes != 0) {
    auto *cleanup = new asmc::Add();
    cleanup->logicalLine = this->logicalLine;
    cleanup->op1 = "$" + std::to_string(outgoingStackBytes);
    cleanup->op2 = "%rsp";
    cleanup->size = asmc::QWord;
    file.text << cleanup;
  }
  // push everything back on the stack
  while (stack.count > 0) {
    asmc::Pop *pop = new asmc::Pop();
    pop->logicalLine = this->logicalLine;
    pop->op = stack.pop();
    file.text << pop;
  }
  generator.intArgsCounter() = 0;

  auto result = func->toExpr(generator);
  if (returnsLocal) {
    result.access = generator.registers()["%rax"]->get(asmc::QWord);
    result.size = asmc::QWord;
    result.op = asmc::Hard;
    result.owned = false;
    result.needsDrop = localReturnCleanup.objectOffset != 0;
    result.storageOrigin = gen::StorageOrigin::Stack;
    result.storageScope =
        gen::scope::ScopeManager::getInstance()->currentScope();
    result.stackObjectOffset = localReturnStorageOffset;
    result.stackCleanupNodeOffset = localReturnCleanup.nodeOffset;
  }
  if ((func->returnLowOwnership || func->returnPayloadLoan ||
       containsLoanedUnionPayload(generator, result.type)) &&
      returnedLoanProvenance != gen::LoanProvenance::None) {
    result.loanProvenance = returnedLoanProvenance;
    result.loanScope = returnedLoanScope;
  }

  if (func->sinksReceiver) {
    if (sinkReceiverIdent.empty()) {
      generator.alert("cannot resolve sink method receiver `" +
                          sinkReceiverIdent + "`",
                      true, __FILE__, __LINE__);
    }
    if (!sinkReceiverOwned) {
      generator.alert("sink method `" + func->ident.ident +
                          "` requires an owned receiver, but `" +
                          sinkReceiverIdent + "` is a loan",
                      true, __FILE__, __LINE__);
    }
    if (!this->receiverTransfer) {
      generator.alert("sink method `" + func->ident.ident +
                          "` requires ownership transfer; explicitly sell `" +
                          sinkReceiverIdent + "` with `$`",
                      true, __FILE__, __LINE__);
    }
    if (sinkReceiverIsField) {
      generator.alert("cannot transfer ownership directly out of field on `" +
                          sinkReceiverIdent +
                          "`; use an explicit method on the owning object",
                      true, __FILE__, __LINE__);
    }
    auto *receiver =
        gen::scope::ScopeManager::getInstance()->get(sinkReceiverIdent);
    if (receiver != nullptr && !generator.suppressOwnershipEffects())
      receiver->sold = this->logicalLine;
  }

  if (!transferReceiverIdent.empty() && !transferReceiverIsField) {
    // A `__transfer_to__` call has moved the receiver's fields into the
    // destination and invalidated the husk. Mark the root binding so its
    // descope (and any later `delete`) releases only the shell instead of
    // running `del` on fields that now belong to the destination -- the
    // same consumption the compiler's own synthesized transfers perform
    // inline in Assign.cpp. Field receivers carry no per-instance state
    // to mark (their symbols are shared across instances), so they are
    // left alone, exactly as `delete` leaves them.
    auto *receiver =
        gen::scope::ScopeManager::getInstance()->get(transferReceiverIdent);
    if (receiver != nullptr && !generator.suppressOwnershipEffects())
      receiver->transferred = true;
  }

  if (!borrowedTemporaryOwners.empty()) {
    // Cleanup calls may overwrite the return register, so preserve the outer
    // call's scalar result before destroying its borrowed temporaries.
    if (result.type != "void") {
      ast::Type resultType(result.type, result.size);
      resultType.opType = result.op;
      const int resultSlot = gen::scope::ScopeManager::getInstance()->assign(
          "", resultType, false, false);
      auto *saveResult = new asmc::Mov();
      saveResult->logicalLine = this->logicalLine;
      saveResult->size = result.size;
      saveResult->op = result.op;
      saveResult->from = result.access;
      saveResult->to = "-" + std::to_string(resultSlot) + "(%rbp)";
      file.text << saveResult;
      result.access = saveResult->to;
    }

    for (auto ownerIt = borrowedTemporaryOwners.rbegin();
         ownerIt != borrowedTemporaryOwners.rend(); ++ownerIt) {
      auto *owner = gen::scope::ScopeManager::getInstance()->get(*ownerIt);
      if (owner == nullptr)
        continue;
      if (auto *cleanup = generator.deScope(*owner)) {
        file << *cleanup;
        delete cleanup;
      }
      owner->sold = this->logicalLine;
    }
  }

  return {file, std::optional<gen::Expr>(result)};
}

ast::Function *Call::findFunctionByOverload(
    links::SLinkedList<ast::Function, std::string> &table,
    const std::string &ident, std::optional<int> forcedOverloadIndex,
    links::SLinkedList<ast::Function, std::string> *forcedTable,
    const std::string &forcedIdent,
    links::SLinkedList<ast::Function, std::string> *&activeTable,
    std::string &activeIdent, int &activeIndex) {
  int index = 0;
  if (forcedTable == &table && forcedOverloadIndex.has_value() &&
      forcedIdent == ident) {
    index = *forcedOverloadIndex;
  }
  index = selectReturnStorageOverload(table, ident, index, preferLocalReturn);
  std::string lookupIdent = ident;
  if (index > 0)
    lookupIdent += "_ovl" + std::to_string(index);
  ast::Function *resolved = table[lookupIdent];
  if (resolved != nullptr) {
    activeTable = &table;
    activeIdent = ident;
    activeIndex = resolved->overloadIndex;
  }
  return resolved;
}

void Call::requestOverloadRetry(
    gen::CodeGenerator &generator,
    links::SLinkedList<ast::Function, std::string> *table,
    const std::string &ident, int currentIndex, const std::string &message,
    bool fatal, bool allowFallbackToCurrent, bool allowDiscardWarningOnFallback,
    bool allowBorrowingReceiverOnFallback) {
  if (table == nullptr || currentIndex < 0) {
    generator.alert(message, true, __FILE__, __LINE__);
  }
  std::optional<int> fallbackIndex = std::nullopt;
  if (allowFallbackToCurrent) {
    fallbackIndex = currentIndex;
  }
  throw OverloadRetry(currentIndex + 1, table, ident, message, fatal,
                      fallbackIndex, allowDiscardWarningOnFallback,
                      allowBorrowingReceiverOnFallback);
}

std::string Call::toString() {
  std::string result = ident;
  for (int i = modList.count - 1; i >= 0; i--) {
    result += "." + modList.get(i);
  }
  result += "(";
  for (int i = 0; i < Args.count; i++) {
    result += Args.get(i)->toString();
    if (i != Args.count - 1) {
      result += ", ";
    }
  }
  result += ")";

  return result;
} // namespace ast

std::string CallExpr::toString() { return call->toString(); }

} // namespace ast
