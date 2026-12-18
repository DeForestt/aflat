#include <boost/uuid/random_generator.hpp>
#include <boost/uuid/uuid.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <cctype>
#include <chrono>

#include "CodeGenerator/CodeGenerator.hpp"
#include "CodeGenerator/Conversions.hpp"
#include "CodeGenerator/GenerationResult.hpp"
#include "CodeGenerator/Scope/ScopeManager.hpp"
#include "CodeGenerator/Utils.hpp"
#include "ModuleId.hpp"
#include "Parser/AST/Statements/Function.hpp"

using namespace gen::utils;

static bool startsWith(const std::string &s, const std::string &prefix) {
  return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

static bool canExplicitlyCastFrom(const std::string &typeName) {
  return typeName == "any" || typeName == "adr" || typeName == "generic" ||
         typeName == "object";
}

static bool isFormattedStringExpr(ast::Expr *expr) {
  return dynamic_cast<ast::FStringLiteral *>(expr) != nullptr;
}

static void markTransferredReceiver(ast::Expr *expr) {
  if (auto *compound = dynamic_cast<ast::Compound *>(expr)) {
    markTransferredReceiver(compound->expr1);
  } else if (auto *paren = dynamic_cast<ast::ParenExpr *>(expr)) {
    markTransferredReceiver(paren->expr);
  } else if (auto *bubble = dynamic_cast<ast::Bubble *>(expr)) {
    markTransferredReceiver(bubble->expr);
  } else if (auto *call = dynamic_cast<ast::CallExpr *>(expr)) {
    call->call->receiverTransfer = true;
    call->call->receiverTransferExplicit = true;
  } else if (expr != nullptr) {
    expr->selling = true;
  }
}

// Resolve a possibly bare/semi-qualified generic type name to its
// registered entry, but only when a matching generic template is
// actually registered -- wrapper spellings whose base is not a class
// at all (task<...>) must stay unresolved here rather than raising
// getType's not-found alert. (option<...>/result<...> DO have
// templates and resolve.)
static gen::Type **resolveGenericSymbolType(gen::CodeGenerator &generator,
                                            const std::string &typeName,
                                            asmc::File &file) {
  if (typeName.find('<') == std::string::npos)
    return nullptr;
  return generator.findType(typeName, file);
}

static std::string formattedStringHintForType(const std::string &typeName) {
  // Class identities are module-qualified ("mod$string"); compare on
  // the bare class name.
  const std::string bare = moduleid::bareClassName(typeName);
  if (bare == "string" || bare == "adr") {
    return "string";
  }
  if (bare == "uni_string") {
    return "uni_string";
  }
  return "";
}

// Format specifier for an integer type name, chosen by canonical type so
// the specifier's read width matches the width the format args list stored
// for the argument: the runtime formatters advance through the packed args
// by the specifier's width. Legacy names land on the same specifier as
// their sized alias (short -> %w like i16, long -> %l like i64). adr and
// char never reach this helper: the f-string dispatch handles them first
// (%a for adr, %c for char).
static std::string integerFormatSpecifier(const std::string &typeName) {
  const std::string canonical = gen::utils::integerTypeAlias(typeName);
  if (canonical == "i8")
    return "%t";
  if (canonical == "i16")
    return "%w";
  if (canonical == "i64" || canonical == "isize")
    return "%l";
  if (canonical == "u8")
    return "%T";
  if (canonical == "u16")
    return "%W";
  if (canonical == "u32")
    return "%u";
  if (canonical == "u64" || canonical == "usize")
    return "%U";
  return "%d";
}

static std::optional<std::string> taskValueType(const std::string &typeName) {
  static const std::string prefix = "task<";
  if (typeName.size() <= prefix.size() || typeName.rfind(prefix, 0) != 0 ||
      typeName.back() != '>')
    return std::nullopt;
  return typeName.substr(prefix.size(), typeName.size() - prefix.size() - 1);
}

static int classInstanceByteSize(gen::CodeGenerator &generator,
                                 const gen::Class *cl) {
  if (cl == nullptr)
    generator.alert("cannot determine allocation size for unknown class", true,
                    __FILE__, __LINE__);
  if (cl->SymbolTable.head != nullptr)
    return cl->SymbolTable.head->data.byteMod;
  if (!cl->layoutFinalized)
    generator.alert("class layout is unavailable for " + cl->Ident, true,
                    __FILE__, __LINE__);
  if (cl->instanceSize <= 0)
    generator.alert("class " + cl->Ident + " has an invalid allocation size",
                    true, __FILE__, __LINE__);
  return cl->instanceSize;
}

// Format expressions lower to a call to uni_string's own _fUCstr, which
// returns the constructed uni_string directly. That overload is keyed
// `uni_string._fUCstr` in the name table, a key only a named import of
// the function mints; a program that merely imports the uni_string
// class (the common case) has no such import. Register the function on
// first use by running the import machinery for just that name, so the
// call resolves in every compile that can see the uni_string type.
static void ensureUniStringFormatFunction(gen::CodeGenerator &generator,
                                          asmc::File &OutputFile) {
  if (generator.nameTable()["uni_string._fUCstr"] != nullptr)
    return;
  auto *imp = new ast::Import();
  imp->path = "uni_string";
  imp->imports = {"_fUCstr"};
  imp->hasFunctions = true;
  imp->logicalLine = generator.logicalLine();
  // Imports normally run at module top level, where the generator has no
  // class scope. A format expression can first appear inside a method
  // body; without this, the extracted function would register in the
  // enclosing class's name table instead of the global one.
  // Transform grafts and generic instantiations generate code in
  // pushed environments whose name table starts empty, while the
  // import dedup record (includedClasses) is carried across. The dedup
  // would then skip registration as "already included" even though
  // this environment has no such function. Drop the stale record so
  // the import below actually registers the function here.
  if (generator.includedClasses().contains("uni_string::_fUCstr"))
    generator.includedClasses().remove("uni_string::_fUCstr");
  auto *saveScope = generator.scope();
  generator.scope() = nullptr;
  OutputFile << generator.GenSTMT(imp);
  generator.scope() = saveScope;
  if (generator.nameTable()["uni_string._fUCstr"] == nullptr)
    generator.alert("Cannot Find Function: uni_string._fUCstr", true, __FILE__,
                    __LINE__);
}

static std::string inferMapElementType(gen::CodeGenerator &generator,
                                       ast::Expr *element) {
  // Callback maps commonly contain lambdas with different signatures.
  // Store their code addresses, just as an explicit unordered_map<adr, adr>
  // does.
  if (dynamic_cast<ast::Lambda *>(element) != nullptr)
    return "adr";

  auto *scope = gen::scope::ScopeManager::getInstance();
  struct RestoreProbeState {
    gen::scope::ScopeManager *scope;
    gen::scope::ScopeManager::OwnershipState ownership;
    ast::Function *function;
    int asyncState;
    ~RestoreProbeState() {
      scope->restoreOwnershipState(ownership);
      if (function != nullptr)
        function->asyncStateCounter = asyncState;
    }
  } restore{scope, scope->captureOwnershipState(), generator.currentFunction(),
            generator.currentFunction() == nullptr
                ? 0
                : generator.currentFunction()->asyncStateCounter};

  const auto type =
      generator.InferExprType(static_cast<ast::Expr *>(ast::deepCopy(element)));
  auto *typeInfo = generator.TypeList()[type];
  if (typeInfo != nullptr && typeInfo->fPointerArgs.isFPointer)
    return "adr";
  return type;
}

namespace gen {
namespace {

class SourceLocationScope {
public:
  SourceLocationScope(CodeGenerator &generator,
                      const std::optional<ast::SourceLocation> &location)
      : generator(generator) {
    generator.pushSourceLocation(location);
  }

  ~SourceLocationScope() { generator.popSourceLocation(); }

private:
  CodeGenerator &generator;
};

bool isConcreteGenericClassName(const std::string &typeName) {
  return typeName.find('<') != std::string::npos;
}

std::string lazyMethodEmissionKey(std::string label) {
  label.erase(std::remove_if(label.begin(), label.end(),
                             [](unsigned char c) { return std::isspace(c); }),
              label.end());
  return label;
}

ast::Function *findLazyConcreteGenericMethodBody(Class *cls,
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

void ensureLazyConcreteGenericMethod(CodeGenerator &generator, Class *cls,
                                     ast::Function *func, asmc::File &file) {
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
  InstantiationScope instantiationScope(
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

gen::Expr gen::CodeGenerator::GenExpr(ast::Expr *expr, asmc::File &OutputFile,
                                      asmc::Size size, std::string typeHint,
                                      bool preferLocalReturn) {
  gen::Expr output;
  output.op = asmc::Hard;
  SourceLocationScope sourceLocation(*this, expr->sourceLocation);
  logicalLine() = expr->logicalLine;

  if (dynamic_cast<ast::IntLiteral *>(expr) != nullptr) {
    ast::IntLiteral *intLit = dynamic_cast<ast::IntLiteral *>(expr);

    output.access = '$' + std::to_string(intLit->val);
    output.size = asmc::DWord;
    if (size != asmc::AUTO)
      output.size = size;

    output.type = "number";
  } else if (dynamic_cast<ast::LongLiteral *>(expr) != nullptr) {
    ast::LongLiteral *intLit = dynamic_cast<ast::LongLiteral *>(expr);
    output.type = "long";
    output.access = '$' + std::to_string(intLit->val);
    output.size = asmc::QWord;
  } else if (dynamic_cast<ast::CharLiteral *>(expr) != nullptr) {
    ast::CharLiteral *intLit = dynamic_cast<ast::CharLiteral *>(expr);
    output.type = "char";
    output.access = '$' + std::to_string(intLit->value);
    output.size = asmc::Byte;
  } else if (dynamic_cast<ast::AsyncExpression *>(expr) != nullptr) {
    auto *asyncExpr = dynamic_cast<ast::AsyncExpression *>(expr);
    auto task = GenExpr(asyncExpr->expr, OutputFile, asmc::QWord);
    auto valueType = taskValueType(task.type);
    if (!valueType.has_value()) {
      const char *operation =
          asyncExpr->kind == ast::AsyncExpressionKind::Await   ? "await"
          : asyncExpr->kind == ast::AsyncExpressionKind::Spawn ? "spawn"
                                                               : "run";
      alert(std::string(operation) + " requires task<T>, got " + task.type,
            true, __FILE__, __LINE__);
    }
    auto *moveTask = new asmc::Mov();
    moveTask->logicalLine = asyncExpr->logicalLine;
    moveTask->from = task.access;
    moveTask->to = intArgs()[0].get(asmc::QWord);
    moveTask->size = asmc::QWord;
    OutputFile.text << moveTask;

    auto *call = new asmc::Call();
    call->logicalLine = asyncExpr->logicalLine;
    if (asyncExpr->kind == ast::AsyncExpressionKind::Await) {
      auto *function = currentFunction();
      if (function == nullptr || !function->isAsyncBody)
        alert("await requires generated async task context", true, __FILE__,
              __LINE__);
      const int state = function->nextAsyncState();
      auto appendMove = [&](const std::string &from, const std::string &to,
                            asmc::Size moveSize) {
        auto *move = new asmc::Mov();
        move->logicalLine = asyncExpr->logicalLine;
        move->from = from;
        move->to = to;
        move->size = moveSize;
        OutputFile.text << move;
      };
      appendMove("$" + std::to_string(state), "%esi", asmc::DWord);
      appendMove("%rbp", "%rdx", asmc::QWord);
      appendMove("$__AF_ASYNC_FRAME_SIZE__", "%rcx", asmc::QWord);
      call->function = "af_task_await_suspend";
      OutputFile.text << call;
      auto *suspendReturn = new asmc::Return();
      suspendReturn->logicalLine = asyncExpr->logicalLine;
      OutputFile.text << suspendReturn;
      auto *resume = new asmc::Label();
      resume->label = function->asyncStateLabel(state);
      resume->logicalLine = asyncExpr->logicalLine;
      OutputFile.text << resume;
      auto *resultCall = new asmc::Call();
      resultCall->function = "af_task_await_result";
      resultCall->logicalLine = asyncExpr->logicalLine;
      OutputFile.text << resultCall;
    } else {
      call->function = asyncExpr->kind == ast::AsyncExpressionKind::Spawn
                           ? "af_task_spawn"
                           : "af_task_run";
      OutputFile.text << call;
    }

    if (asyncExpr->kind == ast::AsyncExpressionKind::Spawn) {
      output.type = task.type;
      output.size = asmc::QWord;
      output.access = registers()["%rax"]->get(asmc::QWord);
      output.owned = true;
      output.transferable = true;
    } else {
      output.type = *valueType;
      auto primitive = parse::PRIMITIVE_TYPES.find(output.type);
      output.size = primitive == parse::PRIMITIVE_TYPES.end()
                        ? asmc::QWord
                        : gen::utils::toSize(primitive->second);
      output.access = registers()["%rax"]->get(output.size);
      // An async function's task expression carries the ownership and loan
      // state of its eventual result. Awaiting or synchronously running that
      // task must preserve those semantics instead of turning every non-void
      // result into an owned lvalue.
      output.owned = output.type != "void" && task.owned;
      output.transferable = output.owned;
      output.loanProvenance = task.loanProvenance;
      output.loanScope = task.loanScope;
    }
  } else if (dynamic_cast<ast::CallExpr *>(expr) != nullptr) {
    ast::CallExpr *exprCall = dynamic_cast<ast::CallExpr *>(expr);
    ast::Call contextualCall(*exprCall->call);
    ast::Call *call = &contextualCall;
    call->preferLocalReturn = call->preferLocalReturn ||
                              (preferLocalReturn && expr->extention == nullptr);
    call->receiverTransfer = call->receiverTransfer || exprCall->selling;
    call->receiverTransferExplicit =
        call->receiverTransferExplicit || exprCall->selling;

    // check if the call ident is a class name
    Type **t = typeList()[call->ident];
    bool genericCall = false;

    if (t == nullptr && call->ident.find('<') != std::string::npos) {
      // An already-instantiated name spelled bare or semi-qualified
      // (union constructors carry the written type name): resolve it
      // to the registered instantiation.
      t = resolveGenericSymbolType(*this, call->ident, OutputFile);
      if (t != nullptr)
        call->ident = (*t)->Ident;
    }

    if (t == nullptr) {
      auto cls = genericTypes()[call->ident];
      if (cls != nullptr) {
        genericCall = true;
        std::string new_class_name;
        t = this->instantiateGenericClass(cls, exprCall->templateTypes,
                                          new_class_name, OutputFile);
        call->ident = new_class_name;
        if (t == nullptr) {
          alert("Something went wrong with the generic class " + call->ident +
                    " in " + moduleId(),
                true, __FILE__, __LINE__);
        }
      }
    }

    if (!genericCall && exprCall->templateTypes.size() != 0) {
      call->genericTypes = exprCall->templateTypes;
    }

    if (t != nullptr) {
      gen::Class *cl = dynamic_cast<gen::Class *>(*t);
      if (cl != nullptr) {
        if (cl->dynamic)
          alert("Dynamic class '" + cl->Ident + "' must be called with new",
                true, __FILE__, __LINE__);
        // allocate space for the object
        ast::Type type = ast::Type();
        type.typeName = cl->Ident;
        type.size = asmc::Byte;
        type.arraySize = classInstanceByteSize(*this, cl);
        int bMod =
            gen::scope::ScopeManager::getInstance()->assign("", type, false);
        StackCleanup cleanup{};
        if (cl->nameTable["del"] != nullptr)
          cleanup = registerStackCleanup(bMod);

        //
        asmc::Lea *lea = new asmc::Lea();
        lea->to = registers()["%rax"]->get(asmc::QWord);
        lea->from = '-' + std::to_string(bMod) + "(%rbp)";
        lea->logicalLine = logicalLine();
        // ASMC::Mov * mov = new ASMC::Mov();
        OutputFile.text << lea;
        std::string pointer = registers()["%rax"]->get(asmc::QWord);

        // check if the class has a constructor
        ast::Function *init = cl->nameTable["init"];

        if (init == nullptr) {
          output.access = pointer;
          output.size = asmc::QWord;
          output.type = cl->Ident;
        } else {
          // creat the call STMT
          ast::CallExpr *callInit = new ast::CallExpr();
          callInit->call = new ast::Call;
          callInit->call->ident = "init";
          callInit->call->Args = call->Args;
          callInit->call->modList = links::LinkedList<std::string>();
          callInit->call->publify = cl->Ident;
          asmc::Mov *mov = new asmc::Mov();

          asmc::Push *push = new asmc::Push();
          push->op = mov->to = intArgs()[0].get(asmc::QWord);
          push->logicalLine = logicalLine();
          OutputFile.text << push;
          mov->size = asmc::QWord;
          mov->from = registers()["%eax"]->get(asmc::QWord);
          mov->to = intArgs()[0].get(asmc::QWord);
          mov->logicalLine = logicalLine();
          OutputFile.text << mov;
          const int returnSlot =
              gen::scope::ScopeManager::getInstance()->assign(
                  "", ast::Type("adr", asmc::QWord), false, false);
          auto savePointer = new asmc::Mov();
          savePointer->logicalLine = logicalLine();
          savePointer->size = asmc::QWord;
          savePointer->from = intArgs()[0].get(asmc::QWord);
          savePointer->to = "-" + std::to_string(returnSlot) + "(%rbp)";
          OutputFile.text << savePointer;
          gen::Expr bareInit = this->GenExpr(callInit, OutputFile);
          if (bareInit.type == "result<" + cl->Ident + ">")
            alert("constructor of " + cl->Ident +
                      " can fail (it returns a result), so it cannot be "
                      "used with stack construction; use `new` and handle "
                      "the result instead",
                  true, __FILE__, __LINE__);
          auto restoreArgument = new asmc::Pop();
          restoreArgument->logicalLine = logicalLine();
          restoreArgument->op = intArgs()[0].get(asmc::QWord);
          OutputFile.text << restoreArgument;
          auto restore = new asmc::Mov();
          restore->logicalLine = logicalLine();
          restore->size = asmc::QWord;
          restore->from = "-" + std::to_string(returnSlot) + "(%rbp)";
          restore->to = registers()["%rax"]->get(asmc::QWord);
          OutputFile.text << restore;
          output.access = pointer;
          output.size = asmc::QWord;
          output.type = cl->Ident;
          output.owned = false;
          output.needsDrop = true;
          output.storageOrigin = StorageOrigin::Stack;
          output.storageScope =
              gen::scope::ScopeManager::getInstance()->currentScope();
        }
        // Direct class construction uses storage in this function's frame.
        // It must run the class destructor at scope exit but must never free
        // the address of that storage.
        output.needsDrop = true;
        output.storageOrigin = StorageOrigin::Stack;
        output.storageScope =
            gen::scope::ScopeManager::getInstance()->currentScope();
        output.stackObjectOffset = bMod;
        output.stackCleanupNodeOffset = cleanup.nodeOffset;
        OutputFile << emitStackCleanupRegistration(cleanup, cl->Ident);
      } else {
        alert("Class " + call->ident + " not found", true, __FILE__, __LINE__);
      }
    } else {
      auto callGen = call->generate(*this);
      OutputFile << callGen.file;
      output = callGen.expr.value();
      if (size != asmc::AUTO &&
          (output.type == "any" || output.type == "object" ||
           output.type == "--std--flex--function"))
        output.size = size;
      output.access = registers()["%rax"]->get(output.size);
      if (output.type == "float") {
        output.access = registers()["%xmm0"]->get(output.size);
        output.op = asmc::Float;
      }
    }
    if (exprCall->typeCast != "") {
      if (!canExplicitlyCastFrom(output.type))
        this->alert("Can only explicitly cast to a type from any, adr, "
                    "generic, or object",
                    true, __FILE__, __LINE__);
      output.type = exprCall->typeCast;
    }
  } else if (dynamic_cast<ast::Var *>(expr) != nullptr) {
    ast::Var var = *dynamic_cast<ast::Var *>(expr);

    auto resolved = this->resolveSymbol(var.Ident, var.modList, OutputFile,
                                        var.indices, var.internal);

    if (std::get<2>(resolved) == false) {
      const auto symbol = std::get<1>(resolved);

      std::string ident = var.Ident;
      std::string nsp;
      var.modList.invert();
      var.modList.reset();
      if (nameSpaceTable().contains(var.Ident) &&
          (var.modList.trail() != 0 ||
           (typeList()[var.Ident] == nullptr &&
            findTypeByBareName(var.Ident) == nullptr))) {
        nsp = nameSpaceTable().get(ident) + ".";
        if (var.modList.trail() == 0)
          alert("NameSpace " + ident + " cannot be used as a variable", true,
                __FILE__, __LINE__);
        ident = nsp + var.modList.shift();
      };

      Type **t = typeList()[ident];
      if (t == nullptr && ident.find('$') == std::string::npos &&
          ident.find("<") == std::string::npos) {
        // A bare class/enum name in an expression position (static or
        // enum access): resolve it when it is unambiguous. Variables
        // were already ruled out by resolveSymbol above.
        t = this->findTypeByBareName(ident);
        if (t != nullptr)
          ident = (*t)->Ident;
      }
      if (ident.find("<") != std::string::npos) {
        t = this->getType(ident, OutputFile);
      }
      if (t != nullptr) {
        Type *type = *t;
        // check if t is an enum
        Enum *en = dynamic_cast<Enum *>(type);
        if (en) {
          if (var.modList.trail() == 0) {
            alert("Enum " + ident + " cannot be used as a variable", true,
                  __FILE__, __LINE__);
          }
          std::string enumIdent = var.modList.shift();
          Enum::EnumValue *item = en->values[enumIdent];
          if (!item) {
            alert("Enum " + ident + " does not contain " + enumIdent, true,
                  __FILE__, __LINE__);
          }
          output.access = '$' + std::to_string(item->value);
          output.type = en->Ident;
          output.size = asmc::DWord;
          output.owned = true;
        } else {
          auto cl = dynamic_cast<gen::Class *>(type);
          if (var.modList.trail() == 1 && cl) {
            std::string functionName = var.modList.shift();
            auto func = cl->nameTable[functionName];
            if (func) {
              ensureLazyConcreteGenericMethod(*this, cl, func, OutputFile);
              output.access = "$pub_" + cl->Ident + "_" + func->ident.ident;
              output.type = "adr";
              output.size = asmc::QWord;
            } else {
              alert("Class " + ident + " does not contain " + functionName,
                    true, __FILE__, __LINE__);
            }
          } else {
            if (gen::utils::isEncodedFunctionPointerTypeName(ident)) {
              output.access = "$8";
              output.type = "int";
              output.size = asmc::DWord;
            } else {
              if (!type->SymbolTable.head) {
                if (cl != nullptr && !cl->declarationOnly) {
                  output.access = "$1";
                  output.type = "int";
                  output.size = asmc::DWord;
                  return output;
                }
                alert("Type " + type->Ident +
                          " is incomplete Please consider boxing using "
                          "Memory::Box to fix this issue",
                      true, __FILE__, __LINE__);
              }
              output.access =
                  "$" + std::to_string(type->SymbolTable.head->data.byteMod);
              output.type = "int";
              output.size = asmc::DWord;
            }
          }
        };
      } else if (ident == "int" || ident == "i32" || ident == "u32") {
        output.size = asmc::DWord;
        output.access = "$4";
        output.type = "int";
      } else if (ident == "short" || ident == "i16" || ident == "u16") {
        output.size = asmc::DWord;
        output.access = "$2";
        output.type = "int";
      } else if (ident == "long" || ident == "i64" || ident == "u64" ||
                 ident == "isize" || ident == "usize") {
        output.size = asmc::DWord;
        output.access = "$8";
        output.type = "int";
      } else if (ident == "number") {
        output.size = asmc::DWord;
        output.access = "$8";
        output.type = "int";
      } else if (ident == "char" || ident == "bool" || ident == "byte" ||
                 ident == "i8" || ident == "u8") {
        output.size = asmc::DWord;
        output.access = "$1";
        output.type = "int";
      } else if (ident == "adr") {
        output.size = asmc::DWord;
        output.access = "$8";
        output.type = "int";
      } else if (var.Ident == "byte") {
        output.size = asmc::DWord;
        output.access = "$1";
        output.type = "int";
      } else if (var.Ident == "float") {
        output.size = asmc::DWord;
        output.access = "$4";
        output.type = "int";
      } else if (var.Ident == "NULL") {
        output.size = asmc::QWord;
        output.access = "$0";
        output.owned = true;
        output.type = "generic";
      } else if (var.Ident == "**void_type**") {
        output.size = asmc::QWord;
        output.access = "$0";
        output.type = "void";
      } else if (var.Ident == "true") {
        output.size = asmc::Byte;
        output.access = "$1";
        output.type = "bool";
      } else if (var.Ident == "false") {
        output.size = asmc::Byte;
        output.access = "$0";
        output.type = "bool";
      } else if (inFunction() && var.Ident == "state") {
        auto inScope = gen::scope::ScopeManager::getInstance()->getScope(true);
        gen::Class *cl = new gen::Class();
        cl->Ident = boost::uuids::to_string(boost::uuids::random_generator()());
        int byteMod = 0;
        for (auto sym = inScope.rbegin(); sym != inScope.rend(); ++sym) {
          auto newSym = *sym;
          if (sym->mutable_) {
            gen::scope::ScopeManager::getInstance()->addAssign(sym->symbol);
          }
          byteMod += gen::utils::sizeToInt(sym->type.size);
          newSym.byteMod = byteMod;
          cl->SymbolTable.push(newSym);
          cl->publicSymbols.push(newSym);
        }

        cl->instanceSize = std::max(1, byteMod);
        cl->layoutFinalized = true;

        typeList().push(cl);
        auto tempDecl = new ast::Declare();
        tempDecl->type = ast::Type(cl->Ident, asmc::QWord);
        tempDecl->ident =
            "***" + boost::uuids::to_string(boost::uuids::random_generator()());
        tempDecl->mut = false;

        auto call = new ast::Call();
        call->ident = cl->Ident;
        call->logicalLine = logicalLine();

        auto callExpr = new ast::NewExpr();
        callExpr->type = tempDecl->type;
        callExpr->logicalLine = logicalLine();

        auto tempDecAssign = new ast::DecAssign();
        tempDecAssign->declare = tempDecl;
        tempDecAssign->expr = callExpr;
        tempDecAssign->mute = false;
        tempDecAssign->logicalLine = logicalLine();

        OutputFile << tempDecAssign->generate(*this).file;

        auto tempVar = new ast::Var();
        tempVar->Ident = tempDecl->ident;
        tempVar->logicalLine = logicalLine();

        // now we assign all the values to the new object
        for (auto sym : inScope) {
          auto assign = new ast::Assign();
          auto var = new ast::Var();
          assign->Ident = tempDecl->ident;
          assign->modList.push(sym.symbol);
          var->Ident = sym.symbol;
          if (sym.type.isReference)
            var->clean = true;
          assign->expr = var;
          assign->override = true;
          assign->logicalLine = logicalLine();
          OutputFile << assign->generate(*this).file;
        }

        output = this->GenExpr(tempVar, OutputFile);
      } else if (nameTable()[ident] != nullptr) {
        auto func = nameTable()[ident];
        // An async function's value returns a task handle, matching the
        // return type Function::toExpr synthesizes for its calls --
        // without the wrapper, the value could not be assigned to a
        // flex variable declared with the task<...> return type that
        // awaiting it requires.
        const std::string returnTypeName =
            func->isAsync ? "task<" + func->type.typeName + ">"
                          : func->type.typeName;
        auto typeName = returnTypeName + "~";
        for (auto arg : func->argTypes) {
          typeName += arg.typeName + "__af_fp_arg__";
        }
        if (func->argTypes.size() > 0)
          typeName.erase(typeName.size() - std::string("__af_fp_arg__").size());
        typeName += "~";

        auto newType = new ast::Type(typeName, asmc::QWord);
        newType->fPointerArgs.returnType =
            func->isAsync ? new ast::Type(returnTypeName, asmc::QWord)
                          : new ast::Type(func->type);
        newType->fPointerArgs.argTypes = func->argTypes;
        newType->fPointerArgs.isFPointer = true;
        newType->fPointerArgs.requiredArgs = func->req;
        newType->fPointerArgs.returnImmutable = func->returnImmutable;
        newType->fPointerArgs.returnLowOwnership = func->returnLowOwnership;

        TypeList().push(*newType);

        output.size = asmc::QWord;
        output.access = '$' + nameTable()[ident]->ident.ident;
        output.type = typeName;
      } else if (scope() != nullptr && scope()->nameTable[ident] != nullptr) {
        ensureLazyConcreteGenericMethod(*this, scope(),
                                        scope()->nameTable[ident], OutputFile);
        output.size = asmc::QWord;
        output.access = "$pub_" + scope()->Ident + "_" + ident;
        output.type = "adr";
      } else if (scope() != nullptr && var.Ident == "__typeName__") {
        ast::StringLiteral *strLit = new ast::StringLiteral();
        // __typeName__ is the class's display name, not its identity.
        strLit->val = moduleid::bareClassName(scope()->Ident);
        strLit->logicalLine = logicalLine();
        output = this->GenExpr(strLit, OutputFile);
      } else if (ident.find('.') != std::string::npos) {
        // A qualified method reference (Class.method) can arrive with
        // the member already folded into the ident: the namespace
        // rewrite above joins them when a generic template from another
        // module maps the class name through its home module's import
        // table. Resolve it as the static method reference it is, the
        // same way the type branch handles the Var + modList form.
        const auto dot = ident.rfind('.');
        Type **ct = typeList()[ident.substr(0, dot)];
        if (ct == nullptr)
          ct = findTypeByBareName(ident.substr(0, dot));
        auto *cl = ct != nullptr ? dynamic_cast<gen::Class *>(*ct) : nullptr;
        auto *func =
            cl != nullptr ? cl->nameTable[ident.substr(dot + 1)] : nullptr;
        if (func == nullptr) {
          alert("variable not found " + ident, true, __FILE__, __LINE__);
        }
        ensureLazyConcreteGenericMethod(*this, cl, func, OutputFile);
        output.size = asmc::QWord;
        output.access = "$pub_" + cl->Ident + "_" + func->ident.ident;
        output.type = "adr";
      } else {
        alert("variable not found " + ident, true, __FILE__, __LINE__);
      }
      var.modList.invert();
      var.modList.reset();
    } else {
      gen::Symbol sym = std::get<1>(resolved);
      if (sym.sold != -1) {
        alert("variable " + var.Ident + " was sold on line " +
                  std::to_string(sym.sold) + " and cannot be used",
              true, __FILE__, __LINE__);
      }

      if (sym.type.isReference && !var.clean) {
        // turn this into a de-reference
        auto deref = new ast::DeReference();
        deref->Ident = var.Ident;
        deref->modList = var.modList;
        deref->logicalLine = var.logicalLine;
        deref->type = sym.type;
        deref->type.size = sym.type.refSize;
        output = this->GenExpr(deref, OutputFile);
      } else {
        output.size = sym.type.size;
        output.op = sym.type.opType;
        output.type = sym.type.typeName;
        output.owned = sym.owned;
        output.needsDrop = sym.needsDrop;
        output.storageOrigin = sym.storageOrigin;
        output.storageScope = sym.storageScope;
        output.stackObjectOffset = sym.stackObjectOffset;
        output.stackCleanupNodeOffset = sym.stackCleanupNodeOffset;
        // A normal read of a stack-backed local is a borrow. Its original
        // binding remains responsible for running del at scope exit; copying
        // that drop obligation into another local would double-destroy it.
        if (output.storageOrigin == StorageOrigin::Stack && !var.selling)
          output.needsDrop = false;
        output.transferable = var.selling && sym.owned;
        output.transferExplicit = output.transferable;
        output.loanScope = sym.loanScope;
        if (var.modList.count == 0) {
          output.loanProvenance = sym.loanProvenance;
        } else if (auto *base = gen::scope::ScopeManager::getInstance()->get(
                       var.Ident)) {
          output.loanProvenance = base->loanProvenance;
          output.loanScope = base->loanScope;
        }

        // check if the symbol type is a class
        auto cont = true;
        gen::Type **t = typeList()[sym.type.typeName];
        if (t == nullptr) {
          // The symbol's type may be spelled bare or semi-qualified
          // (Lowerer-synthesized declarations, contract types);
          // resolve it to the registered identity.
          if (sym.type.typeName.find('<') != std::string::npos)
            t = resolveGenericSymbolType(*this, sym.type.typeName, OutputFile);
          else if (sym.type.typeName.find('$') == std::string::npos)
            t = findTypeByBareName(sym.type.typeName);
        }
        if (t && !var.selling) {
          gen::Class *cl = dynamic_cast<gen::Class *>(*t);
          if (cl && sym.symbol != "my") {
            if (cl->safeType)
              output.passable = false;
            const std::string accessor =
                cl->nameTable["__class_accessor__"] != nullptr
                    ? "__class_accessor__"
                    : (cl->safeType && cl->nameTable["get"] != nullptr ? "get"
                                                                       : "");
            if (!accessor.empty()) {
              ast::Call *callGet = new ast::Call();
              callGet->ident = var.Ident;
              callGet->modList = var.modList;
              callGet->modList << accessor;
              callGet->logicalLine = var.logicalLine;
              ast::CallExpr *callExpr = new ast::CallExpr();
              callExpr->call = callGet;
              callExpr->logicalLine = var.logicalLine;
              output = this->GenExpr(callExpr, OutputFile, size, typeHint,
                                     preferLocalReturn);
              callGet->modList.pop();
              cont = false;
            }
          }
        }

        // mov output to r15
        if (cont) {
          asmc::Mov *mov = new asmc::Mov();
          std::string move2 = (output.op == asmc::Float)
                                  ? registers()["%xmm0"]->get(asmc::QWord)
                                  : registers()["%r15"]->get(output.size);

          mov->to = move2;
          mov->from = std::get<0>(resolved);
          mov->size = output.size;
          mov->op = output.op;
          mov->logicalLine = logicalLine();
          OutputFile.text << mov;
          output.access = mov->to;
          OutputFile << std::get<3>(resolved);
        };
      }
    }

    if (var.typeCast != "") {
      if (!canExplicitlyCastFrom(output.type))
        this->alert("Can only explicitly cast to a type from any, adr, "
                    "generic, or object",
                    true, __FILE__, __LINE__);
      output.type = var.typeCast;
    }
  } else if (dynamic_cast<ast::Buy *>(expr) != nullptr) {
    auto buy = dynamic_cast<ast::Buy *>(expr);
    markTransferredReceiver(buy->expr);
    auto var = dynamic_cast<ast::Var *>(buy->expr);
    if (var != nullptr) {
      auto resolved =
          this->resolveSymbol(var->Ident, var->modList, OutputFile,
                              links::LinkedList<ast::Expr *>(), false);

      if (std::get<2>(resolved) == false) {
        this->alert("attemptted to buy an undeclared variable: " + var->Ident,
                    true, __FILE__, __LINE__);
      }

      gen::Symbol *sym = &std::get<1>(resolved);
      gen::Type **type = typeList()[sym->type.typeName];
      if (type == nullptr) {
        if (sym->type.typeName.find('<') != std::string::npos)
          type =
              resolveGenericSymbolType(*this, sym->type.typeName, OutputFile);
        else if (sym->type.typeName.find('$') == std::string::npos)
          type = findTypeByBareName(sym->type.typeName);
      }
      const bool ownershipBearing =
          type != nullptr && dynamic_cast<gen::Class *>(*type) != nullptr;
      const int fieldDepth =
          var->modList.count - (nameSpaceTable().contains(var->Ident) ? 1 : 0);
      const bool fieldAccess = fieldDepth > 0;
      const bool internalFieldTransfer = fieldAccess && var->Ident == "my" &&
                                         scope() != nullptr &&
                                         currentFunction() != nullptr;

      if (fieldAccess && sym->local)
        alert("cannot move local field `" + var->toString() +
                  "`; move the "
                  "containing object instead",
              true, __FILE__, __LINE__);

      if (ownershipBearing && fieldAccess && !internalFieldTransfer) {
        alert("cannot transfer ownership directly out of field `" +
                  var->toString() +
                  "`; use an explicit method on the owning object",
              true, __FILE__, __LINE__);
      }
      if (ownershipBearing && !fieldAccess && !sym->owned &&
          !(sym->storageOrigin == StorageOrigin::Stack && sym->needsDrop)) {
        alert("cannot transfer ownership of unowned value `" + var->Ident + "`",
              true, __FILE__, __LINE__);
      }

      // find the _sell function if it exists
      if (type != nullptr) {
        gen::Class *classType = dynamic_cast<gen::Class *>(*type);
        if (classType != nullptr) {
          // check if the class has a destructor
          ast::Function *destructor = classType->nameTable["_sell"];

          if (destructor != nullptr) {
            ast::Call *call = new ast::Call();
            call->ident = var->Ident;
            call->modList = var->modList;
            call->modList.push("_sell");
            call->Args = LinkedList<ast::Expr *>();
            ast::CallExpr *callExpr = new ast::CallExpr();
            callExpr->call = call;
            callExpr->logicalLine = logicalLine();
            output = this->GenExpr(callExpr, OutputFile);
          } else {
            // just sell it normally
            output = this->GenExpr(var, OutputFile);
          }
        } else {
          output = this->GenExpr(var, OutputFile);
        }
      } else {
        output = this->GenExpr(var, OutputFile);
      }

      // Primitive values are copied by value, so selling them should not poison
      // the original symbol. Only real heap-owning values participate in sold
      // tracking.
      if (parse::PRIMITIVE_TYPES.find(output.type) ==
          parse::PRIMITIVE_TYPES.end()) {
        output.owned = true;
        output.transferable = true;
        output.transferExplicit = true;
        // A field symbol describes every instance of its class, so it cannot
        // be globally marked sold. The explicit owning method is responsible
        // for updating its instance's validity as part of the transfer.
        if (!fieldAccess && !suppressOwnershipEffects()) {
          auto *soldSymbol =
              gen::scope::ScopeManager::getInstance()->get(var->Ident);
          if (soldSymbol != nullptr)
            soldSymbol->sold = logicalLine();
        }
      }
    } else {
      output = this->GenExpr(buy->expr, OutputFile, size, typeHint,
                             preferLocalReturn);
      if (parse::PRIMITIVE_TYPES.find(output.type) ==
          parse::PRIMITIVE_TYPES.end()) {
        output.owned = true;
        output.transferable = true;
        output.transferExplicit = true;
      }
    }
  } else if (dynamic_cast<ast::Reference *>(expr) != nullptr) {
    ast::Reference ref = *dynamic_cast<ast::Reference *>(expr);

    auto resolved =
        this->resolveSymbol(ref.Ident, ref.modList, OutputFile,
                            links::LinkedList<ast::Expr *>(), ref.internal);

    if (!std::get<2>(resolved))
      alert("variable not found " + ref.Ident, true, __FILE__, __LINE__);

    const std::string resolvedAccess = std::get<0>(resolved);
    asmc::Instruction *address = nullptr;
    // A stack object's slot holds the address of its inline storage
    // elsewhere in the frame, so the address of the object is the
    // slot's content: a callee writing the object through it (e.g.
    // __transfer_to__) must receive the stored address, not the
    // pointer slot's own address. Every other root binding's slot IS
    // the variable's value cell -- a normal class variable stores the
    // object pointer there as its value -- so the address is the
    // slot's own address: an out-parameter callee writing through it
    // (e.g. af_cpu_operation_take_result) updates the variable.
    bool rootStackObject = false;
    if (ref.modList.count == 0) {
      const gen::Symbol &rootSym = std::get<1>(resolved);
      gen::Type **typeEntry = typeList()[rootSym.type.typeName];
      if (typeEntry == nullptr)
        typeEntry = findTypeByBareName(rootSym.type.typeName);
      rootStackObject = rootSym.storageOrigin == StorageOrigin::Stack &&
                        typeEntry != nullptr &&
                        dynamic_cast<gen::Class *>(*typeEntry) != nullptr;
    }
    if (ref.addressOf && !rootStackObject &&
        (resolvedAccess.empty() || resolvedAccess.front() != '%')) {
      auto *lea = new asmc::Lea();
      lea->from = resolvedAccess;
      lea->to = registers()["%rax"]->get(asmc::QWord);
      address = lea;
    } else {
      auto *mov = new asmc::Mov();
      mov->from = resolvedAccess;
      mov->to = registers()["%rax"]->get(asmc::QWord);
      mov->size = asmc::QWord;
      address = mov;
    }
    address->logicalLine = logicalLine();

    output.access = registers()["%rax"]->get(asmc::QWord);
    output.access = registers()["%rax"]->get(asmc::QWord);
    output.size = asmc::QWord;
    output.op = asmc::OpType::Hard;
    output.type = "adr";
    OutputFile.text << address;
    OutputFile << std::get<3>(resolved);
  } else if (dynamic_cast<ast::StringLiteral *>(expr) != nullptr) {
    ast::StringLiteral str = *dynamic_cast<ast::StringLiteral *>(expr);
    asmc::StringLiteral *strLit = new asmc::StringLiteral();
    asmc::Label *label = new asmc::Label();
    strLit->logicalLine = logicalLine();
    label->logicalLine = logicalLine();
    if (scope() == nullptr)
      label->label = ".str" + nameTable().head->data.ident.ident +
                     std::to_string(labelCount());
    else
      label->label = ".str" + scope()->Ident + '.' +
                     scope()->nameTable.head->data.ident.ident +
                     std::to_string(labelCount());
    labelCount()++;
    strLit->value = str.val;
    OutputFile.data << label;
    OutputFile.data << strLit;
    output.access = "$" + label->label;
    output.size = asmc::QWord;
    output.type = "adr";
  } else if (dynamic_cast<ast::FStringLiteral *>(expr) != nullptr) {
    ast::FStringLiteral str = *dynamic_cast<ast::FStringLiteral *>(expr);

    auto call = new ast::CallExpr();
    call->call = new ast::Call();
    call->call->ident = "_fCstr";
    call->call->logicalLine = logicalLine();
    call->logicalLine = logicalLine();

    ast::StringLiteral *strLit = new ast::StringLiteral();
    strLit->val = str.val;
    strLit->logicalLine = logicalLine();
    call->call->Args << strLit;

    ast::StructList *list = new ast::StructList();
    list->logicalLine = logicalLine();

    // swap the placeholders with correct wildcard
    std::string::size_type pos;
    for (auto expr : str.args) {
      pos = strLit->val.find("%%%", 0);
      if (pos == std::string::npos)
        this->alert("too many arguments for format string", true, __FILE__,
                    __LINE__);

      asmc::File file;

      auto saveSuppress = suppressLazyMethodEmission();
      suppressLazyMethodEmission() = true;
      auto exp = this->GenExpr(expr, file);
      suppressLazyMethodEmission() = saveSuppress;

      gen::Type **t = typeList()[exp.type];
      if (t == nullptr)
        t = this->findTypeByBareName(exp.type);
      if (t) {
        gen::Class *cl = dynamic_cast<gen::Class *>(*t);
        if (cl && moduleid::bareClassName(cl->Ident) != "string" &&
            moduleid::bareClassName(cl->Ident) != "uni_string") {
          ast::Function *toStringFunc = cl->nameTable["toString"];
          if (toStringFunc == nullptr) {
            if (cl->parent != nullptr) {
              toStringFunc = cl->parent->nameTable["toString"];
              if (toStringFunc == nullptr) {
                this->alert("class " + cl->Ident +
                                " does not contain a toString method",
                            true, __FILE__, __LINE__);
              } else {
                cl = cl->parent;
              }
            } else {
              this->alert("class " + cl->Ident +
                              " does not contain a toString method",
                          true, __FILE__, __LINE__);
            }
          }

          ast::CallExpr *call = new ast::CallExpr();
          call->call = new ast::Call();
          call->call->ident = "toString";
          call->call->logicalLine = logicalLine();
          call->logicalLine = logicalLine();
          call->call->Args << expr;
          call->call->publify = cl->Ident;
          expr = call;
          exp.type = toStringFunc->useType.typeName.empty()
                         ? toStringFunc->type.typeName
                         : toStringFunc->useType.typeName;
          exp.owned = exp.type != "void" && !toStringFunc->returnLowOwnership;
        }
      }

      if (moduleid::bareClassName(exp.type) == "string" ||
          moduleid::bareClassName(exp.type) == "uni_string") {
        if (exp.owned && dynamic_cast<ast::CallExpr *>(expr) != nullptr) {
          // `cstr` borrows its receiver. Keep an owned toString() result in a
          // scoped slot before passing it to cstr, so the borrowed pointer
          // remains valid until the enclosing format call has copied it.
          // Wrapping the result in Buy used to leave it as an owned temporary,
          // which correctly triggered Call's non-consuming-argument error.
          exp = this->GenExpr(expr, OutputFile);
          const auto tempName =
              "$" + std::to_string(tempCount()++) + "_format_string";
          ast::Type tempType(exp.type, exp.size);
          tempType.opType = exp.op;
          const int byteMod = gen::scope::ScopeManager::getInstance()->assign(
              tempName, tempType, false, false);
          auto *tempSymbol =
              gen::scope::ScopeManager::getInstance()->get(tempName);
          tempSymbol->owned = true;

          auto *store = new asmc::Mov();
          store->logicalLine = logicalLine();
          store->from = exp.access;
          store->to = "-" + std::to_string(byteMod) + "(%rbp)";
          store->size = exp.size;
          store->op = exp.op;
          OutputFile.text << store;

          auto *temporary = new ast::Var();
          temporary->Ident = tempName;
          temporary->logicalLine = logicalLine();
          expr = temporary;
          exp.owned = true;
        }

        auto call = new ast::CallExpr();
        call->call = new ast::Call();
        call->call->ident = "cstr";
        call->call->logicalLine = logicalLine();
        call->logicalLine = logicalLine();
        call->call->Args << expr;
        call->call->publify = exp.type;
        expr = call;
        exp.type = "adr";
        exp.owned = false;
      }

      if (exp.type == "adr")
        strLit->val.replace(pos, 3, "%a");
      else if (exp.type == "float")
        strLit->val.replace(pos, 3, "%f");
      else if (exp.type == "int" || exp.type == "number")
        strLit->val.replace(pos, 3, "%d");
      else if (moduleid::bareClassName(exp.type) == "string" ||
               moduleid::bareClassName(exp.type) == "uni_string")
        strLit->val.replace(pos, 3, "%s");
      else if (exp.type == "bool")
        strLit->val.replace(pos, 3, "%b");
      else if (exp.type == "char")
        strLit->val.replace(pos, 3, "%c");
      else if (gen::utils::isIntegerTypeName(exp.type))
        strLit->val.replace(pos, 3, integerFormatSpecifier(exp.type));
      else {
        // Do not stringify the type name itself. Preserve the original value
        // and format it as an address-like fallback instead.
        strLit->val.replace(pos, 3, "%a");
      }

      list->args << expr;
    };

    call->call->Args << list;
    const bool wantsString = !str.uniqueLiteral &&
                             typeHint.find("string") != std::string::npos &&
                             typeHint.find("uni_string") == std::string::npos;
    const bool wantsAdr = !str.uniqueLiteral && typeHint == "adr";
    if (wantsString) {
      ast::CallExpr *stringCall = new ast::CallExpr();
      stringCall->call = new ast::Call();
      stringCall->call->ident = "_fString";
      stringCall->call->logicalLine = logicalLine();
      stringCall->logicalLine = logicalLine();
      stringCall->call->Args.push(strLit);
      stringCall->call->Args.push(list);

      output = this->GenExpr(stringCall, OutputFile);
      if (auto *stringType = this->findTypeByBareName("string"))
        output.type = (*stringType)->Ident;
      else
        output.type = "string";
      // The ABI-only std header declares _fString as adr, but its result is
      // an allocated string. Preserve that ownership when restoring its type.
      output.owned = true;
      output.needsDrop = true;
      output.storageOrigin = StorageOrigin::Heap;
      output.transferable = true;
    } else if (wantsAdr) {
      output = this->GenExpr(call, OutputFile);
      output.type = "adr";
    } else {
      // Call uni_string's _fUCstr, which builds and returns the string
      // itself. The previous shape called std's adr-returning _fUCstr
      // and wrapped its buffer in `new uni_string(...)`, whose init
      // copies the buffer -- and the buffer was never freed, leaking
      // len+1 bytes on every format construction.
      ensureUniStringFormatFunction(*this, OutputFile);
      ast::CallExpr *ownedCall = new ast::CallExpr();
      ownedCall->call = new ast::Call();
      ownedCall->call->ident = "uni_string._fUCstr";
      ownedCall->call->logicalLine = logicalLine();
      ownedCall->logicalLine = logicalLine();
      ownedCall->call->Args.push(strLit);
      ownedCall->call->Args.push(list);

      output = this->GenExpr(ownedCall, OutputFile);
      if (auto *uniType = this->findTypeByBareName("uni_string"))
        output.type = (*uniType)->Ident;
      else
        output.type = "uni_string";
      // A format result has always been an owned heap value: it can be
      // bound, stored into owning fields, and returned from plain
      // functions, none of which a stack-origin value may do. Box the
      // local call's result so format expressions keep that shape --
      // except when the destination is itself stack-local (a local
      // return or local binding), which requires the stack value.
      if (!preferLocalReturn && output.storageOrigin == StorageOrigin::Stack &&
          output.needsDrop && output.transferable &&
          output.stackCleanupNodeOffset != 0)
        this->heapBox(output, OutputFile);
    }
  } else if (dynamic_cast<ast::FloatLiteral *>(expr) != nullptr) {
    ast::FloatLiteral *floatLit = dynamic_cast<ast::FloatLiteral *>(expr);
    asmc::FloatLiteral *fltLit = new asmc::FloatLiteral();
    asmc::Label *label = new asmc::Label();
    fltLit->logicalLine = logicalLine();
    label->logicalLine = logicalLine();
    if (scope() == nullptr)
      label->label = ".float" + nameTable().head->data.ident.ident +
                     std::to_string(labelCount());
    else
      label->label = ".float" + scope()->Ident + '.' +
                     scope()->nameTable.head->data.ident.ident +
                     std::to_string(labelCount());
    labelCount()++;
    fltLit->value = floatLit->val;

    // move value to the xmm0 register
    asmc::Mov *mov = new asmc::Mov();
    mov->size = asmc::DWord;
    mov->op = asmc::Float;
    mov->to = registers()["%xmm0"]->get(asmc::DWord);
    mov->from = label->label;

    output.op = asmc::Float;
    mov->logicalLine = logicalLine();

    OutputFile.text << mov;
    OutputFile.data << label;
    OutputFile.data << fltLit;
    output.access = registers()["%xmm0"]->get(asmc::DWord);
    output.size = asmc::DWord;
    output.type = "float";
  } else if (dynamic_cast<ast::ExplicitCast *>(expr) != nullptr) {
    output = this->genExplicitCast(dynamic_cast<ast::ExplicitCast *>(expr),
                                   OutputFile);
  } else if (dynamic_cast<ast::DeReference *>(expr)) {
    ast::DeReference deRef = *dynamic_cast<ast::DeReference *>(expr);

    auto resolved =
        this->resolveSymbol(deRef.Ident, deRef.modList, OutputFile,
                            links::LinkedList<ast::Expr *>(), false);

    bool handledAsSizeofCast = false;
    if (!std::get<2>(resolved)) {
      // A bare type name as the operand (`i32 as usize`, `T as usize`
      // after substitution) is the sizeof form, not a variable to
      // dereference: the operand's value is the type's size, a
      // compile-time constant. Materialize it as an integer literal
      // and run it through the cast machinery, which judges constant
      // operands at compile time like any other literal cast.
      const bool namesType = deRef.modList.count == 0 &&
                             (typeList()[deRef.Ident] != nullptr ||
                              parse::PRIMITIVE_TYPES.find(deRef.Ident) !=
                                  parse::PRIMITIVE_TYPES.end());
      if (namesType) {
        auto *sizeVar = new ast::Var();
        sizeVar->Ident = deRef.Ident;
        sizeVar->logicalLine = deRef.logicalLine;
        asmc::File probeFile;
        gen::Expr sizeValue = this->GenExpr(sizeVar, probeFile);
        if (!sizeValue.access.empty() && sizeValue.access[0] == '$') {
          auto *literal = new ast::IntLiteral();
          literal->val = std::stoll(sizeValue.access.substr(1));
          literal->logicalLine = deRef.logicalLine;
          auto *cast = new ast::ExplicitCast();
          cast->logicalLine = deRef.logicalLine;
          cast->expr = literal;
          cast->targetType = deRef.type.typeName;
          cast->wrap = false;
          output = this->genExplicitCast(cast, OutputFile);
          handledAsSizeofCast = true;
        }
      }
      if (!handledAsSizeofCast)
        alert("variable not found to deRef" + deRef.Ident, true, __FILE__,
              __LINE__);
    }

    if (!handledAsSizeofCast) {
      gen::Symbol *sym = &std::get<1>(resolved);

      // An `as` on an integer-typed variable is the explicit conversion
      // (design section 4), not a dereference: the variable's value is
      // converted, not read through. adr-typed variables (and
      // references) keep the dereference below.
      const bool divertToCast =
          !sym->type.isReference &&
          gen::utils::classifiableIntType(sym->type.typeName) != nullptr &&
          gen::utils::classifiableIntType(deRef.type.typeName) != nullptr;
      if (divertToCast) {
        auto *varExpr = new ast::Var();
        varExpr->Ident = deRef.Ident;
        varExpr->modList = deRef.modList;
        varExpr->logicalLine = deRef.logicalLine;
        auto *cast = new ast::ExplicitCast();
        cast->logicalLine = deRef.logicalLine;
        cast->expr = varExpr;
        cast->targetType = deRef.type.typeName;
        cast->wrap = false;
        output = this->genExplicitCast(cast, OutputFile);
      } else {
        asmc::Mov *mov = new asmc::Mov();
        asmc::Mov *mov2 = new asmc::Mov();

        mov->logicalLine = logicalLine();
        mov2->logicalLine = logicalLine();

        mov->size = asmc::QWord;
        mov->from = std::get<0>(resolved);
        mov->to = registers()["%rax"]->get(asmc::QWord);

        mov2->from = "(" + registers()["%rax"]->get(asmc::QWord) + ")";
        mov2->size = deRef.type.size;
        mov2->to = registers()["%rax"]->get(deRef.type.size);

        output.access = mov2->to;
        output.size = mov2->size;
        output.type = deRef.type.typeName;

        OutputFile.text << mov;
        OutputFile.text << mov2;
      }
    }
  } else if (dynamic_cast<ast::Compound *>(expr) != nullptr) {
    ast::Compound comp = *dynamic_cast<ast::Compound *>(expr);
    asmc::File Dummy = asmc::File();
    ast::Function *opor = nullptr;
    std::string tname = "";
    auto probeExpr = [&](ast::Expr *probeExpr, asmc::File &probeFile,
                         asmc::Size probeSize = asmc::AUTO,
                         const std::string &probeHint = "") {
      auto saveSuppressLazy = suppressLazyMethodEmission();
      auto saveSuppressOwnership = suppressOwnershipEffects();
      const auto ownershipBeforeProbe =
          gen::scope::ScopeManager::getInstance()->captureOwnershipState();
      suppressLazyMethodEmission() = true;
      suppressOwnershipEffects() = true;
      gen::Expr result;
      try {
        result = this->GenExpr(probeExpr, probeFile, probeSize, probeHint);
      } catch (...) {
        gen::scope::ScopeManager::getInstance()->restoreOwnershipState(
            ownershipBeforeProbe);
        suppressOwnershipEffects() = saveSuppressOwnership;
        suppressLazyMethodEmission() = saveSuppressLazy;
        throw;
      }
      gen::scope::ScopeManager::getInstance()->restoreOwnershipState(
          ownershipBeforeProbe);
      suppressOwnershipEffects() = saveSuppressOwnership;
      suppressLazyMethodEmission() = saveSuppressLazy;
      return result;
    };
    // gen expr 1 and check if it is a class
    asmc::File dd = asmc::File();
    std::string expr1Hint = "";
    if (isFormattedStringExpr(comp.expr1)) {
      asmc::File rightProbe = asmc::File();
      expr1Hint =
          formattedStringHintForType(probeExpr(comp.expr2, rightProbe).type);
    }
    std::string optn = probeExpr(comp.expr1, dd, asmc::AUTO, expr1Hint).type;
    gen::Type **type = typeList()[optn];
    if (type != nullptr) {
      gen::Class *cls = dynamic_cast<gen::Class *>(*type);
      if (cls != nullptr) {
        tname = optn;
        opor = cls->overloadTable[comp.op];
        if (opor != nullptr) {
          const auto overloadSuffix = opor->ident.ident.rfind("_ovl");
          if (overloadSuffix != std::string::npos) {
            const auto baseIdent = opor->ident.ident.substr(0, overloadSuffix);
            if (auto *base = cls->nameTable[baseIdent])
              opor = base;
          }
        }
      }
    }

    if (opor != nullptr) {
      ast::CallExpr *call = new ast::CallExpr();
      call->logicalLine = logicalLine();
      call->call = new ast::Call;
      call->call->logicalLine = comp.logicalLine;
      call->call->ident = opor->ident.ident;
      call->call->Args = links::LinkedList<ast::Expr *>();
      call->call->Args.push(comp.expr1);
      call->call->Args.push(comp.expr2);
      call->call->publify = tname;

      gen::Expr afterCall = this->GenExpr(call, OutputFile);
      output = afterCall;
      output.type = opor->type.typeName;
    } else {
      // push rdi and rdx to stack
      asmc::Push *push1 = new asmc::Push();
      push1->logicalLine = logicalLine();
      push1->op = registers()["%rdi"]->get(asmc::QWord);
      OutputFile.text << push1;
      asmc::Push *push2 = new asmc::Push();
      push2->logicalLine = logicalLine();
      push2->op = registers()["%rdx"]->get(asmc::QWord);
      OutputFile.text << push2;
      output.op = asmc::Hard;
      output.owned = true;
      output.type = "--std--flex--function";
      switch (comp.op) {
      case ast::Plus: {
        asmc::Add *add = new asmc::Add();
        output = this->genArithmetic(add, comp, OutputFile);
        break;
      }
      case ast::Minus: {
        asmc::Sub *sub = new asmc::Sub();
        output = this->genArithmetic(sub, comp, OutputFile);
        break;
      }
      case ast::AndBit: {
        asmc::And *andBit = new asmc::And();
        output = this->genArithmetic(andBit, comp, OutputFile);
        break;
      }
      case ast::OrBit: {
        asmc::Or *orBit = new asmc::Or();
        output = this->genArithmetic(orBit, comp, OutputFile);
        break;
      }
      case ast::Carrot: {
        asmc::Xor *xorBit = new asmc::Xor();
        output = this->genArithmetic(xorBit, comp, OutputFile);
        break;
      }
      case ast::Less: {
        asmc::Sal *andBit = new asmc::Sal();
        gen::Expr expr1 = probeExpr(comp.expr1, Dummy);
        gen::Expr expr2 = probeExpr(comp.expr2, Dummy);

        this->prepareCompound(comp, OutputFile);

        std::string to1 = registers()["%cl"]->get(expr1.size);
        std::string to2 = registers()["%rdi"]->get(expr1.size);
        output.access = registers()["%rdi"]->get(expr1.size);

        if (expr1.op == asmc::Float) {
          to1 = registers()["%xmm1"]->get(asmc::DWord);
          to2 = registers()["%xmm0"]->get(asmc::DWord);
          output.access = "%xmm0";
          output.op = asmc::Float;
        }
        // Move the value from edx to ecx
        asmc::Mov *mov = new asmc::Mov();
        mov->logicalLine = logicalLine();
        mov->to = to1;
        mov->from = registers()["%rdx"]->get(expr1.size);
        mov->size = expr1.size;

        OutputFile.text << mov;

        andBit->op2 = to2;
        andBit->op1 = "%cl";
        andBit->size = expr1.size;
        andBit->logicalLine = logicalLine();
        OutputFile.text << andBit;
        output.size = expr1.size;
        output.type = expr1.type;
        output.access = registers()["%rdi"]->get(expr1.size);

        // move access to rax
        asmc::Mov *mov2 = new asmc::Mov();
        mov2->logicalLine = logicalLine();
        mov2->to = registers()["%rax"]->get(expr1.size);
        mov2->from = output.access;
        mov2->size = expr1.size;
        OutputFile.text << mov2;
        output.access = registers()["%rax"]->get(expr1.size);

        break;
      }
      case ast::Great: {
        gen::Expr expr1 = probeExpr(comp.expr1, Dummy);
        gen::Expr expr2 = probeExpr(comp.expr2, Dummy);

        // Right shift is arithmetic for signed types and logical for
        // unsigned types.
        asmc::ArithInst *andBit =
            gen::utils::isUnsignedIntegerTypeName(expr1.type)
                ? static_cast<asmc::ArithInst *>(new asmc::Shr())
                : static_cast<asmc::ArithInst *>(new asmc::Sar());

        this->prepareCompound(comp, OutputFile);

        std::string to1 = registers()["%cl"]->get(expr1.size);
        std::string to2 = registers()["%rdi"]->get(expr1.size);
        output.access = registers()["%rdi"]->get(expr1.size);

        if (expr1.op == asmc::Float) {
          to1 = registers()["%xmm1"]->get(asmc::DWord);
          to2 = registers()["%xmm0"]->get(asmc::DWord);
          output.access = "%xmm0";
          output.op = asmc::Float;
        }

        // Move the value from edx to ecx
        asmc::Mov *mov = new asmc::Mov();
        mov->to = to1;
        mov->from = registers()["%rdx"]->get(expr1.size);
        mov->size = expr1.size;
        mov->logicalLine = logicalLine();

        OutputFile.text << mov;

        andBit->op2 = to2;
        andBit->op1 = "%cl";
        andBit->size = expr1.size;
        andBit->logicalLine = logicalLine();

        OutputFile.text << andBit;

        output.size = expr1.size;
        output.type = expr1.type;
        output.access = to2;

        // move access to rax
        asmc::Mov *mov2 = new asmc::Mov();
        mov2->to = registers()["%rax"]->get(expr1.size);
        mov2->from = output.access;
        mov2->size = expr1.size;
        mov2->logicalLine = logicalLine();
        OutputFile.text << mov2;
        output.access = registers()["%rax"]->get(expr1.size);
        break;
      }
      case ast::Mul: {
        asmc::Mul *mul = new asmc::Mul();
        output = this->genArithmetic(mul, comp, OutputFile);
        break;
      }
      case ast::Div: {
        asmc::Div *div = new asmc::Div();
        div->logicalLine = logicalLine();

        gen::Expr expr1 = probeExpr(comp.expr1, Dummy);
        gen::Expr expr2 = probeExpr(comp.expr2, Dummy, expr1.size);

        div->op1 = expr2.access;
        div->opType = expr1.op;
        div->size = expr1.size;
        div->isUnsigned = gen::utils::isUnsignedIntegerTypeName(expr1.type);

        // Common-type rule (design section 6): the division runs at
        // the type covering both operands; the Div instruction's size
        // and signedness come from the common type.
        gen::utils::OperandInfo divLeftInfo, divRightInfo;
        const gen::utils::IntTypeInfo *divCommon = nullptr;
        if (expr1.op != asmc::Float &&
            gen::utils::integerOperandInfo(comp.expr1, expr1.type,
                                           divLeftInfo) &&
            gen::utils::integerOperandInfo(comp.expr2, expr2.type,
                                           divRightInfo) &&
            !(divLeftInfo.isLiteral && divRightInfo.isLiteral)) {
          divCommon = gen::utils::commonIntType(divLeftInfo, divRightInfo);
          if (divCommon == nullptr)
            alert(gen::utils::noCommonTypeDiagnostic(
                      gen::utils::operandDisplayName(divLeftInfo, expr1.type),
                      gen::utils::operandDisplayName(divRightInfo, expr2.type)),
                  true, __FILE__, __LINE__);
          div->size = gen::utils::toSize(divCommon->widthBytes);
          div->isUnsigned = !divCommon->isSigned;
        }

        std::string to1 = registers()["%rdx"]->get(expr1.size);
        std::string to2 = registers()["%rax"]->get(expr1.size);
        output.access = registers()["%rax"]->get(expr1.size);

        if (expr1.op == asmc::Float) {
          to1 = registers()["%xmm1"]->get(asmc::DWord);
          to2 = registers()["%xmm0"]->get(asmc::DWord);
          output.access = "%xmm0";
          div->op1 = to1;
          div->op2 = to2;
          div->logicalLine = logicalLine();
          this->prepareCompound(comp, OutputFile);
          output.op = asmc::Float;
        } else {
          asmc::Mov *mov = new asmc::Mov;
          mov->logicalLine = logicalLine();
          asmc::Mov *eax = new asmc::Mov;
          eax->logicalLine = logicalLine();
          expr1 = this->GenExpr(comp.expr1, OutputFile);

          eax->from = expr1.access;
          eax->to = registers()["%rax"]->get(expr1.size);
          eax->size = expr1.size;
          if (divCommon != nullptr && divLeftInfo.isLiteral &&
              divCommon->widthBytes > gen::utils::sizeToInt(expr1.size)) {
            // A literal dividend materializes at the common width.
            eax->size = div->size;
            eax->to = registers()["%rax"]->get(div->size);
          }
          OutputFile.text << eax;
          if (divCommon != nullptr && !divLeftInfo.isLiteral &&
              divLeftInfo.typeInfo != nullptr &&
              divLeftInfo.typeInfo->widthBytes < divCommon->widthBytes)
            emitIntegerExtension(OutputFile, "%rax", *divLeftInfo.typeInfo,
                                 *divCommon);
          mov->op = expr1.op;

          // The divisor's generation can overwrite %rax: any call,
          // cast, or nested expression leaves its result there. The
          // dividend staged above would be lost (a division by a call
          // divided the call's result by itself), so spill it to the
          // stack while the divisor is generated and restore it once
          // the divisor sits in %rcx.
          auto *pushDividend = new asmc::Push();
          pushDividend->logicalLine = logicalLine();
          pushDividend->op = registers()["%rax"]->get(asmc::QWord);
          OutputFile.text << pushDividend;

          expr2 = this->GenExpr(comp.expr2, OutputFile, expr1.size);
          mov->from = expr2.access;
          mov->to = registers()["%rcx"]->get(expr1.size);
          mov->size = expr1.size;
          mov->op = expr1.op;
          if (divCommon != nullptr && divRightInfo.isLiteral) {
            mov->size = div->size;
            mov->to = registers()["%rcx"]->get(div->size);
          } else if (divCommon != nullptr) {
            // Stage the divisor at its own width, then extend it in
            // %rcx; moving it at the dividend's width would read past
            // a narrower divisor's storage.
            mov->size = expr2.size;
            mov->to = registers()["%rcx"]->get(expr2.size);
          }
          div->op1 = divCommon != nullptr ? registers()["%rcx"]->get(div->size)
                                          : mov->to;
          output.access = registers()["%rax"]->get(
              divCommon != nullptr ? div->size : expr1.size);

          OutputFile.text << mov;
          if (divCommon != nullptr && !divRightInfo.isLiteral &&
              divRightInfo.typeInfo != nullptr &&
              divRightInfo.typeInfo->widthBytes < divCommon->widthBytes)
            emitIntegerExtension(OutputFile, "%rcx", *divRightInfo.typeInfo,
                                 *divCommon);
          auto *popDividend = new asmc::Pop();
          popDividend->logicalLine = logicalLine();
          popDividend->op = registers()["%rax"]->get(asmc::QWord);
          OutputFile.text << popDividend;
        }

        OutputFile.text << div;
        if (divCommon != nullptr) {
          output.size = div->size;
          output.type = gen::utils::commonResultName(
              divLeftInfo, expr1.type, divRightInfo, expr2.type, *divCommon);
        } else {
          output.size = expr1.size;
          output.type = expr1.type;
        }
        break;
      }
      case ast::Mod: {
        asmc::Div *div = new asmc::Div();
        div->logicalLine = logicalLine();

        selectReg() = 0;
        gen::Expr expr1 = probeExpr(comp.expr1, Dummy);
        selectReg() = 1;
        gen::Expr expr2 = probeExpr(comp.expr2, Dummy);

        div->op1 = expr2.access;
        div->isUnsigned = gen::utils::isUnsignedIntegerTypeName(expr1.type);
        div->size = expr1.size;

        // Common-type rule (design section 6), as for Div above; the
        // remainder also takes the common type (below), which fixes
        // the 64-bit % defect: the result was hardcoded to int/DWord.
        gen::utils::OperandInfo modLeftInfo, modRightInfo;
        const gen::utils::IntTypeInfo *modCommon = nullptr;
        if (expr1.op != asmc::Float &&
            gen::utils::integerOperandInfo(comp.expr1, expr1.type,
                                           modLeftInfo) &&
            gen::utils::integerOperandInfo(comp.expr2, expr2.type,
                                           modRightInfo) &&
            !(modLeftInfo.isLiteral && modRightInfo.isLiteral)) {
          modCommon = gen::utils::commonIntType(modLeftInfo, modRightInfo);
          if (modCommon == nullptr)
            alert(gen::utils::noCommonTypeDiagnostic(
                      gen::utils::operandDisplayName(modLeftInfo, expr1.type),
                      gen::utils::operandDisplayName(modRightInfo, expr2.type)),
                  true, __FILE__, __LINE__);
          div->size = gen::utils::toSize(modCommon->widthBytes);
          div->isUnsigned = !modCommon->isSigned;
        }

        if (expr1.op == asmc::Float) {
          std::string to1 = registers()["%xmm1"]->get(asmc::DWord);
          std::string to2 = registers()["%xmm0"]->get(asmc::DWord);
          output.access = "%xmm1";
          output.op = asmc::Float;
          div->op1 = to1;
          div->op2 = to2;
          this->prepareCompound(comp, OutputFile);
        } else {
          asmc::Mov *mov = new asmc::Mov;
          mov->logicalLine = logicalLine();
          asmc::Mov *eax = new asmc::Mov;
          eax->logicalLine = logicalLine();
          expr1 = this->GenExpr(comp.expr1, OutputFile);

          eax->from = expr1.access;
          eax->to = registers()["%rax"]->get(expr1.size);
          eax->size = expr1.size;
          if (modCommon != nullptr && modLeftInfo.isLiteral &&
              modCommon->widthBytes > gen::utils::sizeToInt(expr1.size)) {
            eax->size = div->size;
            eax->to = registers()["%rax"]->get(div->size);
          }
          OutputFile.text << eax;
          if (modCommon != nullptr && !modLeftInfo.isLiteral &&
              modLeftInfo.typeInfo != nullptr &&
              modLeftInfo.typeInfo->widthBytes < modCommon->widthBytes)
            emitIntegerExtension(OutputFile, "%rax", *modLeftInfo.typeInfo,
                                 *modCommon);
          mov->op = expr1.op;

          // As in the Div case above: spill the staged dividend
          // while the divisor is generated, since that generation
          // can overwrite %rax.
          auto *pushDividend = new asmc::Push();
          pushDividend->logicalLine = logicalLine();
          pushDividend->op = registers()["%rax"]->get(asmc::QWord);
          OutputFile.text << pushDividend;

          expr2 = this->GenExpr(comp.expr2, OutputFile, expr1.size);
          mov->from = expr2.access;
          mov->to = registers()["%rcx"]->get(expr1.size);
          mov->size = expr1.size;
          mov->op = expr1.op;
          if (modCommon != nullptr && modRightInfo.isLiteral) {
            mov->size = div->size;
            mov->to = registers()["%rcx"]->get(div->size);
          } else if (modCommon != nullptr) {
            mov->size = expr2.size;
            mov->to = registers()["%rcx"]->get(expr2.size);
          }
          div->op1 = modCommon != nullptr ? registers()["%rcx"]->get(div->size)
                                          : mov->to;
          output.access = registers()["%rax"]->get(
              modCommon != nullptr ? div->size : expr1.size);

          OutputFile.text << mov;
          if (modCommon != nullptr && !modRightInfo.isLiteral &&
              modRightInfo.typeInfo != nullptr &&
              modRightInfo.typeInfo->widthBytes < modCommon->widthBytes)
            emitIntegerExtension(OutputFile, "%rcx", *modRightInfo.typeInfo,
                                 *modCommon);
          auto *popDividend = new asmc::Pop();
          popDividend->logicalLine = logicalLine();
          popDividend->op = registers()["%rax"]->get(asmc::QWord);
          OutputFile.text << popDividend;
        }

        // Move the value from edx to eax (the remainder of a byte divide
        // lives in %ah, not %dl)
        asmc::Mov *mov = new asmc::Mov();
        mov->logicalLine = logicalLine();
        mov->to = output.access;
        mov->from =
            (modCommon != nullptr ? div->size : expr1.size) == asmc::Byte
                ? "%ah"
                : registers()["%rdx"]->get(modCommon != nullptr ? div->size
                                                                : expr1.size);
        mov->size = modCommon != nullptr ? div->size : expr1.size;

        OutputFile.text << div;
        if (expr1.op != asmc::Float)
          OutputFile.text << mov;
        if (modCommon != nullptr) {
          output.size = div->size;
          output.type = gen::utils::commonResultName(
              modLeftInfo, expr1.type, modRightInfo, expr2.type, *modCommon);
        } else {
          // The legacy result is typed int/DWord; its access must
          // agree, or a consumer staging it at DWord emits a mov
          // with a QWord register name (an assembler error, and part
          // of the old 64-bit % breakage).
          output.size = asmc::DWord;
          output.type = "int";
          output.access = registers()["%rax"]->get(asmc::DWord);
        }
        break;
      }
      case ast::CompEqu: {
        asmc::Cmp *cmp = new asmc::Cmp();
        cmp->logicalLine = logicalLine();
        gen::Expr expr1 = this->prepareCompound(comp, OutputFile);

        cmp->size = expr1.size;
        cmp->to = registers()["%rdi"]->get(expr1.size);
        cmp->from = registers()["%rdx"]->get(expr1.size);

        if (expr1.op == asmc::Float) {
          cmp->to = registers()["%xmm0"]->get(asmc::DWord);
          cmp->from = registers()["%xmm1"]->get(asmc::DWord);
          cmp->op = asmc::Float;
        }

        asmc::Sete *sete = new asmc::Sete();
        sete->logicalLine = logicalLine();
        sete->op = registers()["%rax"]->get(asmc::Byte);

        OutputFile.text << cmp;
        OutputFile.text << sete;

        output.size = asmc::Byte;
        output.type = "bool";
        output.access = "%al";
        break;
      }
      case ast::LessCmp: {
        asmc::Cmp *cmp = new asmc::Cmp();
        cmp->logicalLine = logicalLine();
        gen::Expr expr1 = this->prepareCompound(comp, OutputFile);

        cmp->size = expr1.size;
        cmp->to = registers()["%rdi"]->get(expr1.size);
        cmp->from = registers()["%rdx"]->get(expr1.size);

        if (expr1.op == asmc::Float) {
          cmp->to = registers()["%xmm0"]->get(asmc::DWord);
          cmp->from = registers()["%xmm1"]->get(asmc::DWord);
          cmp->op = asmc::Float;
        }

        asmc::Instruction *setl;
        if (expr1.op == asmc::Float) {
          auto *instruction = new asmc::Setb();
          instruction->logicalLine = logicalLine();
          instruction->op = registers()["%rax"]->get(asmc::Byte);
          setl = instruction;
        } else if (gen::utils::isUnsignedIntegerTypeName(expr1.type)) {
          auto *instruction = new asmc::Setb();
          instruction->logicalLine = logicalLine();
          instruction->op = registers()["%rax"]->get(asmc::Byte);
          setl = instruction;
        } else {
          auto *instruction = new asmc::Setl();
          instruction->logicalLine = logicalLine();
          instruction->op = registers()["%rax"]->get(asmc::Byte);
          setl = instruction;
        }

        OutputFile.text << cmp;
        OutputFile.text << setl;

        output.size = asmc::Byte;
        output.type = "bool";
        output.access = "%al";
        break;
      }
      case ast::GreatCmp: {
        asmc::Cmp *cmp = new asmc::Cmp();
        cmp->logicalLine = logicalLine();
        gen::Expr expr1 = this->prepareCompound(comp, OutputFile);

        cmp->size = expr1.size;
        cmp->to = registers()["%rdi"]->get(expr1.size);
        cmp->from = registers()["%rdx"]->get(expr1.size);

        if (expr1.op == asmc::Float) {
          cmp->to = registers()["%xmm0"]->get(asmc::DWord);
          cmp->from = registers()["%xmm1"]->get(asmc::DWord);
          cmp->op = asmc::Float;
        }

        asmc::Instruction *setg;
        if (expr1.op == asmc::Float) {
          auto *instruction = new asmc::Seta();
          instruction->logicalLine = logicalLine();
          instruction->op = registers()["%rax"]->get(asmc::Byte);
          setg = instruction;
        } else if (gen::utils::isUnsignedIntegerTypeName(expr1.type)) {
          auto *instruction = new asmc::Seta();
          instruction->logicalLine = logicalLine();
          instruction->op = registers()["%rax"]->get(asmc::Byte);
          setg = instruction;
        } else {
          auto *instruction = new asmc::Setg();
          instruction->logicalLine = logicalLine();
          instruction->op = registers()["%rax"]->get(asmc::Byte);
          setg = instruction;
        }

        OutputFile.text << cmp;
        OutputFile.text << setg;

        output.size = asmc::Byte;
        output.type = "bool";
        output.access = "%al";
        break;
      }
      case ast::Leq: {
        asmc::Cmp *cmp = new asmc::Cmp();
        cmp->logicalLine = logicalLine();
        gen::Expr expr1 = this->prepareCompound(comp, OutputFile);

        cmp->size = expr1.size;
        cmp->to = registers()["%rdi"]->get(expr1.size);
        cmp->from = registers()["%rdx"]->get(expr1.size);

        if (expr1.op == asmc::Float) {
          cmp->to = registers()["%xmm0"]->get(asmc::DWord);
          cmp->from = registers()["%xmm1"]->get(asmc::DWord);
          cmp->op = asmc::Float;
        }

        asmc::Instruction *setle;
        if (expr1.op == asmc::Float) {
          auto *instruction = new asmc::Setbe();
          instruction->logicalLine = logicalLine();
          instruction->op = registers()["%rax"]->get(asmc::Byte);
          setle = instruction;
        } else if (gen::utils::isUnsignedIntegerTypeName(expr1.type)) {
          auto *instruction = new asmc::Setbe();
          instruction->logicalLine = logicalLine();
          instruction->op = registers()["%rax"]->get(asmc::Byte);
          setle = instruction;
        } else {
          auto *instruction = new asmc::Setle();
          instruction->logicalLine = logicalLine();
          instruction->op = registers()["%rax"]->get(asmc::Byte);
          setle = instruction;
        }

        OutputFile.text << cmp;
        OutputFile.text << setle;

        output.size = asmc::Byte;
        output.type = "bool";
        output.access = "%al";
        break;
      }
      case ast::Geq: {
        asmc::Cmp *cmp = new asmc::Cmp();
        cmp->logicalLine = logicalLine();
        gen::Expr expr1 = this->prepareCompound(comp, OutputFile);

        cmp->size = expr1.size;
        cmp->to = registers()["%rdi"]->get(expr1.size);
        cmp->from = registers()["%rdx"]->get(expr1.size);

        if (expr1.op == asmc::Float) {
          cmp->to = registers()["%xmm0"]->get(asmc::DWord);
          cmp->from = registers()["%xmm1"]->get(asmc::DWord);
          cmp->op = asmc::Float;
        }

        asmc::Instruction *setge;
        if (expr1.op == asmc::Float) {
          auto *instruction = new asmc::Setae();
          instruction->logicalLine = logicalLine();
          instruction->op = registers()["%rax"]->get(asmc::Byte);
          setge = instruction;
        } else if (gen::utils::isUnsignedIntegerTypeName(expr1.type)) {
          auto *instruction = new asmc::Setae();
          instruction->logicalLine = logicalLine();
          instruction->op = registers()["%rax"]->get(asmc::Byte);
          setge = instruction;
        } else {
          auto *instruction = new asmc::Setge();
          instruction->logicalLine = logicalLine();
          instruction->op = registers()["%rax"]->get(asmc::Byte);
          setge = instruction;
        }

        OutputFile.text << cmp;
        OutputFile.text << setge;

        output.size = asmc::Byte;
        output.type = "bool";
        output.access = "%al";
        break;
      }
      case ast::NotEqu: {
        asmc::Cmp *cmp = new asmc::Cmp();
        cmp->logicalLine = logicalLine();
        gen::Expr expr1 = this->prepareCompound(comp, OutputFile);

        cmp->size = expr1.size;
        cmp->to = registers()["%rdi"]->get(expr1.size);
        cmp->from = registers()["%rdx"]->get(expr1.size);

        if (expr1.op == asmc::Float) {
          cmp->to = registers()["%xmm0"]->get(asmc::DWord);
          cmp->from = registers()["%xmm1"]->get(asmc::DWord);
          cmp->op = asmc::Float;
        }

        asmc::Setne *setne = new asmc::Setne();
        setne->logicalLine = logicalLine();
        setne->op = registers()["%rax"]->get(asmc::Byte);

        OutputFile.text << cmp;
        OutputFile.text << setne;

        output.size = asmc::Byte;
        output.type = "bool";
        output.access = "%al";
        break;
      }
      default: {
        alert("Unhandled operator in comparison", true, __FILE__, __LINE__);
        break;
      }
      }
      // pop rdx and rdi
      asmc::Pop *pop = new asmc::Pop();
      pop->logicalLine = logicalLine();
      pop->op = registers()["%rdx"]->get(asmc::QWord);
      OutputFile.text << pop;
      asmc::Pop *pop2 = new asmc::Pop();
      pop2->logicalLine = logicalLine();
      pop2->op = registers()["%rdi"]->get(asmc::QWord);
      OutputFile.text << pop2;
    }

    if (comp.typeCast != "") {
      if (!canExplicitlyCastFrom(output.type))
        this->alert("Can only explicitly cast to a type from any, adr, "
                    "generic, or object",
                    true, __FILE__, __LINE__);
      output.type = comp.typeCast;
    }
  } else if (dynamic_cast<ast::Lambda *>(expr) != nullptr) {
    ast::Lambda lambda = *dynamic_cast<ast::Lambda *>(expr);
    ast::Function *func = lambda.function;
    bool inFunc = inFunction();
    bool gScope = globalScope();

    auto mills = std::chrono::duration_cast<std::chrono::milliseconds>(
                     std::chrono::system_clock::now().time_since_epoch())
                     .count();
    std::string id =
        "lambda_" + std::to_string(mills) + "_" + std::to_string(labelCount());
    func->ident.ident = id;
    labelCount()++;
    func->scopeName = "global";
    func->isLambda = true;

    if (OutputFile.lambdas == nullptr)
      OutputFile.lambdas = new asmc::File;
    OutputFile.hasLambda = true;

    nameTable().push(*func);
    ast::Type saveRetType = returnType();

    auto saveLambdaReturns = lambdaReturns() = "void";
    auto saveLambdaSize = lambdaSize() = asmc::QWord;

    if (func->isAsync && func->autoType)
      alert("async anonymous functions require an explicit return type", true,
            __FILE__, __LINE__);

    if (func->autoType) {
      ;
      returnType().typeName = "--std--flex--function";
    } else {
      returnType() = func->type;
      lambdaReturns() = func->type.typeName;
      lambdaSize() = func->type.size;
    }

    gen::scope::ScopeManager::getInstance()->pushScope(true);
    OutputFile.lambdas->operator<<(this->GenSTMT(func));
    gen::scope::ScopeManager::getInstance()->popScope(this, OutputFile);

    returnType() = saveRetType;

    nameTable().pop();

    // An async lambda's value is a task factory like a named async
    // function's: calling it yields task<R>, which is what `await`
    // and `run` consume. Mirror the named-function value synthesis.
    const std::string valueReturn =
        func->isAsync ? "task<" + lambdaReturns() + ">" : lambdaReturns();
    auto typeName = valueReturn + "~";
    for (auto arg : func->argTypes) {
      typeName += arg.typeName;
      typeName += "__af_fp_arg__";
    }
    const std::string fpArgSeparator = "__af_fp_arg__";
    if (typeName.size() >= fpArgSeparator.size() &&
        typeName.substr(typeName.size() - fpArgSeparator.size()) ==
            fpArgSeparator)
      typeName.erase(typeName.size() - fpArgSeparator.size());
    typeName += "~";
    auto type = new ast::Type(typeName, asmc::QWord);
    type->fPointerArgs.argTypes = func->argTypes;
    type->fPointerArgs.returnType =
        new ast::Type(valueReturn, func->isAsync ? asmc::QWord : lambdaSize());
    type->fPointerArgs.isFPointer = true;
    type->fPointerArgs.requiredArgs = func->req;
    type->fPointerArgs.returnImmutable = func->returnImmutable;
    type->fPointerArgs.returnLowOwnership = func->returnLowOwnership;
    TypeList().push(*type);

    inFunction() = inFunc;
    globalScope() = gScope;
    lambdaReturns() = saveLambdaReturns;
    lambdaSize() = saveLambdaSize;

    output.access = "$" + id;
    output.size = asmc::QWord;
    output.type = typeName;
    output.owned = true;
    output.needsDrop = true;
    output.storageOrigin = StorageOrigin::Heap;
    output.storageScope =
        gen::scope::ScopeManager::getInstance()->currentScope();
    output.transferable = true;
  } else if (dynamic_cast<ast::NewExpr *>(expr) != nullptr) {
    ast::NewExpr newExpr = *dynamic_cast<ast::NewExpr *>(expr);
    ast::Function *af_malloc = nameTable()["af_malloc"];

    if (newExpr.castableMap &&
        moduleid::bareTypeName(typeHint).rfind("unordered_map", 0) == 0) {
      if (typeHint.find('<') != std::string::npos) {
        auto parsedTemplate = gen::utils::parseGenericName(typeHint, *this);
        newExpr.type.typeName = std::get<0>(parsedTemplate);
        newExpr.templateTypes = std::get<1>(parsedTemplate);
      } else {
        std::istringstream iss(typeHint);
        std::string typeName;
        std::getline(iss, typeName, '.');
        newExpr.type.typeName = typeName;

        while (std::getline(iss, typeName, '.')) {
          newExpr.templateTypes.push_back(typeName);
        }
      }
    } else if (newExpr.castableMap &&
               moduleid::bareClassName(typeHint) != "Map") {
      auto *firstEntry = dynamic_cast<ast::CallExpr *>(newExpr.extention);
      if (firstEntry == nullptr || firstEntry->call->ident != "set" ||
          firstEntry->call->Args.count != 2)
        alert("Cannot infer the key and value types of an empty map literal; "
              "provide an explicit unordered_map::<K, V> type");

      // Arguments are pushed onto the front of the list by the parser.
      const auto keyType =
          inferMapElementType(*this, firstEntry->call->Args.get(1));
      const auto valueType =
          inferMapElementType(*this, firstEntry->call->Args.get(0));
      if (keyType == "generic" || valueType == "generic" || keyType == "void" ||
          valueType == "void")
        alert("Cannot infer concrete map key and value types; provide an "
              "explicit unordered_map::<K, V> type");
      newExpr.type.typeName = "unordered_map";
      newExpr.templateTypes = {keyType, valueType};
    }

    if (af_malloc == nullptr)
      alert("Please import std library in order to use new operator.\n\n -> "
            ".needs <std> \n\n",
            true, __FILE__, __LINE__);
    if (!newExpr.templateTypes.empty() &&
        newExpr.type.typeName.find('<') == std::string::npos) {
      auto cls = genericTypes()[newExpr.type.typeName];
      if (cls == nullptr) {
        // The template may be registered under its qualified name
        // while this use spelled the base bare; retry with a unique
        // bare match (null entries are probe artifacts).
        ast::Class *foundClass = nullptr;
        int matches = 0;
        for (const auto &[key, value] : genericTypes()) {
          if (value == nullptr)
            continue;
          if (moduleid::bareClassName(key) == newExpr.type.typeName &&
              value != foundClass) {
            foundClass = value;
            matches++;
          }
        }
        if (matches == 1)
          cls = foundClass;
      }
      if (cls != nullptr) {
        std::string newClassName;
        this->instantiateGenericClass(cls, newExpr.templateTypes, newClassName,
                                      OutputFile);
        newExpr.type.typeName = newClassName;
      }
    }
    gen::Type **type = this->getType(newExpr.type.typeName, OutputFile);
    if (type == nullptr)
      alert("Type " + newExpr.type.typeName + " not found", true, __FILE__,
            __LINE__);
    // check if the function is a class
    auto cl = dynamic_cast<gen::Class *>(*type);
    if (cl == nullptr)
      alert("The new operator can only be used with classes. Type " +
                newExpr.type.typeName + " is not a class",
            true, __FILE__, __LINE__);
    // check if the class has a constructor
    ast::Function *init = cl->nameTable[newExpr.initFuncName];

    // first call af_malloc with the size of the class
    ast::CallExpr *callMalloc = new ast::CallExpr();
    callMalloc->logicalLine = newExpr.logicalLine;
    callMalloc->call = new ast::Call;
    callMalloc->call->logicalLine = newExpr.logicalLine;
    callMalloc->call->ident = af_malloc->ident.ident;
    callMalloc->call->Args = links::LinkedList<ast::Expr *>();
    ast::IntLiteral *size = new ast::IntLiteral();
    size->val = classInstanceByteSize(*this, cl);
    if (auto unionType = dynamic_cast<gen::Union *>(cl))
      size->val = unionType->largestSize + 4;
    callMalloc->call->Args.push(size);
    gen::Expr afterMalloc = this->GenExpr(callMalloc, OutputFile);

    // Zero the fresh allocation before the constructor runs. Field
    // initializers cover only the fields that declare one; every other
    // slot must start at NULL so the automatic destructors' null
    // checks are sound and an unassigned field reads as NULL rather
    // than recycled heap garbage. The unique-class destructor has
    // always assumed this; the synthesized shared-class lifecycle
    // makes the assumption load-bearing.
    if (size->val > 0) {
      const std::string rax = registers()["%rax"]->get(asmc::QWord);
      const std::string rcx = registers()["%rcx"]->get(asmc::QWord);
      const std::string rdx = registers()["%rdx"]->get(asmc::QWord);
      const std::string loopLabel =
          ".zero_init_" + std::to_string(labelCount()++);
      const std::string doneLabel =
          ".zero_init_" + std::to_string(labelCount()++);
      auto *movCursor = new asmc::Mov();
      movCursor->logicalLine = logicalLine();
      movCursor->from = rax;
      movCursor->to = rcx;
      movCursor->size = asmc::QWord;
      OutputFile.text << movCursor;
      auto *leaEnd = new asmc::Lea();
      leaEnd->logicalLine = logicalLine();
      leaEnd->from = std::to_string(size->val) + "(" + rax + ")";
      leaEnd->to = rdx;
      OutputFile.text << leaEnd;
      auto *loop = new asmc::Label();
      loop->logicalLine = logicalLine();
      loop->label = loopLabel;
      OutputFile.text << loop;
      auto *cmp = new asmc::Cmp();
      cmp->logicalLine = logicalLine();
      cmp->from = rdx;
      cmp->to = rcx;
      cmp->size = asmc::QWord;
      OutputFile.text << cmp;
      auto *exitLoop = new asmc::Je();
      exitLoop->logicalLine = logicalLine();
      exitLoop->to = doneLabel;
      OutputFile.text << exitLoop;
      auto *store = new asmc::Mov();
      store->logicalLine = logicalLine();
      store->from = "$0";
      store->to = "(" + rcx + ")";
      store->size = asmc::Byte;
      OutputFile.text << store;
      auto *inc = new asmc::Add();
      inc->logicalLine = logicalLine();
      inc->op1 = "$1";
      inc->op2 = rcx;
      inc->size = asmc::QWord;
      OutputFile.text << inc;
      auto *jump = new asmc::Jmp();
      jump->logicalLine = logicalLine();
      jump->to = loopLabel;
      OutputFile.text << jump;
      auto *done = new asmc::Label();
      done->logicalLine = logicalLine();
      done->label = doneLabel;
      OutputFile.text << done;
    }

    if (init == nullptr) {
      output.access = afterMalloc.access;
      output.size = asmc::QWord;
      // The expression's type is the class's qualified identity, not
      // the name as written (which may be bare or namespaced).
      output.type = cl->Ident;
    } else {
      // creat the call STMT
      ast::CallExpr *callInit = new ast::CallExpr();
      callInit->logicalLine = newExpr.logicalLine;
      callInit->call = new ast::Call;
      callInit->call->logicalLine = newExpr.logicalLine;
      callInit->call->ident = init->ident.ident;
      callInit->call->slick = true;
      callInit->call->Args = newExpr.args;
      callInit->call->modList = links::LinkedList<std::string>();
      callInit->call->publify = cl->Ident;
      asmc::Mov *mov = new asmc::Mov();
      mov->logicalLine = logicalLine();
      asmc::Push *push = new asmc::Push();
      push->logicalLine = logicalLine();
      push->op = mov->to = registers()["%rdi"]->get(asmc::QWord);
      OutputFile.text << push;
      mov->size = asmc::QWord;
      mov->from = registers()["%eax"]->get(asmc::QWord);
      OutputFile.text << mov;
      gen::Expr afterInit = this->GenExpr(callInit, OutputFile);
      auto restoreArgument = new asmc::Pop();
      restoreArgument->logicalLine = logicalLine();
      restoreArgument->op = registers()["%rdi"]->get(asmc::QWord);
      OutputFile.text << restoreArgument;
      output.access = afterInit.access;
      output.size = asmc::QWord;
      output.type = cl->Ident;
      // A fallible constructor (`fn init(...) -> Self!`) makes the whole
      // `new` expression evaluate to the constructor's result: the call's
      // own output type is `result<Class>` exactly when the overload that
      // was selected returns one. Surface it so callers must handle the
      // failure (match / `!`) and a rejected construction can never be
      // bound where a plain Class is expected.
      if (afterInit.type == "result<" + cl->Ident + ">")
        output.type = afterInit.type;
    };
    output.owned = true;
    output.transferable = true;
  } else if (dynamic_cast<ast::ParenExpr *>(expr) != nullptr) {
    ast::ParenExpr parenExpr = *dynamic_cast<ast::ParenExpr *>(expr);
    output = this->GenExpr(parenExpr.expr, OutputFile, size, typeHint,
                           preferLocalReturn);
  } else if (dynamic_cast<ast::Not *>(expr) != nullptr) {
    ast::Not no = *dynamic_cast<ast::Not *>(expr);
    gen::Expr expr = this->GenExpr(no.expr, OutputFile);

    asmc::Movzbl *movzbl = new asmc::Movzbl();
    movzbl->logicalLine = logicalLine();
    movzbl->from = expr.access;
    movzbl->to = registers()["%eax"]->get(asmc::DWord);

    asmc::Xor *xr = new asmc::Xor();
    xr->logicalLine = logicalLine();
    xr->op1 = "$1";
    xr->op2 = registers()["%eax"]->get(asmc::Byte);

    ast::Type boolType = ast::Type();

    boolType.typeName = "bool";
    boolType.opType = asmc::Hard;
    boolType.size = asmc::Byte;
    this->canAssign(boolType, expr.type,
                    "the not operator can only be used with bool types. "
                    "Cannot resolve {} and {}");

    OutputFile.text << movzbl;
    OutputFile.text << xr;
    output.size = asmc::Byte;
    output.type = boolType.typeName;
    output.access = registers()["%eax"]->get(asmc::Byte);
  } else if (dynamic_cast<ast::StructList *>(expr) != nullptr) {
    ast::StructList structList = *dynamic_cast<ast::StructList *>(expr);
    structList.args.invert();
    structList.args.reset();

    // calculate the size of the struct
    int size = 0;
    while (structList.args.trail() > 0) {
      if (dynamic_cast<ast::Lambda *>(structList.args.touch()) != nullptr) {
        size += gen::utils::sizeToInt(asmc::QWord);
        structList.args.shift();
        continue;
      }
      asmc::File tempFile;
      auto saveSuppress = suppressLazyMethodEmission();
      suppressLazyMethodEmission() = true;
      gen::Expr expr = this->GenExpr(structList.args.shift(), tempFile);
      suppressLazyMethodEmission() = saveSuppress;
      size += gen::utils::sizeToInt(expr.size);
    };
    structList.args.reset();

    auto mills = std::chrono::duration_cast<std::chrono::milliseconds>(
                     std::chrono::system_clock::now().time_since_epoch())
                     .count();
    std::string uniqueIdent = std::to_string(mills);
    uniqueIdent = uniqueIdent + gen::utils::generateUUID();

    ast::Type structType = ast::Type();
    structType.size = asmc::Byte;
    structType.arraySize = size;
    structType.typeName = "struct";
    // save a symbol
    int bMod = gen::scope::ScopeManager::getInstance()->assign(
        uniqueIdent, structType, false, false);

    // load
    int offset = 0;

    while (structList.args.trail() > 0) {
      ast::Expr *expr = structList.args.shift();
      gen::Expr genExpr = this->GenExpr(expr, OutputFile);
      asmc::Mov *mov = new asmc::Mov();
      mov->logicalLine = logicalLine();
      mov->from = genExpr.access;
      // Floating-point values live in SSE registers and must remain there
      // while being copied into the aggregate.  A general-purpose movl from
      // %xmm0 to %eax is invalid x86 assembly.
      mov->to = genExpr.op == asmc::Float
                    ? registers()["%xmm1"]->get(genExpr.size)
                    : registers()["%eax"]->get(genExpr.size);
      mov->size = genExpr.size;
      mov->op = genExpr.op;
      OutputFile.text << mov;
      asmc::Mov *mov2 = new asmc::Mov();
      mov2->logicalLine = logicalLine();
      mov2->from = mov->to;
      mov2->to = "-" + std::to_string(bMod - offset) + "(%rbp)";
      mov2->size = genExpr.size;
      mov2->op = genExpr.op;
      OutputFile.text << mov2;
      offset += gen::utils::sizeToInt(genExpr.size);
    };

    // create a pointer to the struct
    asmc::Lea *lea = new asmc::Lea();
    lea->logicalLine = logicalLine();
    lea->from = "-" + std::to_string(bMod) + "(%rbp)";
    lea->to = registers()["%rax"]->get(asmc::QWord);
    OutputFile.text << lea;

    output.access = registers()["%rax"]->get(asmc::QWord);
    output.size = asmc::QWord;
    output.type = "adr";
  } else if (dynamic_cast<ast::IfExpr *>(expr) != nullptr) {
    auto ifExpr = dynamic_cast<ast::IfExpr *>(expr);

    asmc::Label *label1 = new asmc::Label();
    label1->logicalLine = ifExpr->logicalLine;
    label1->label = ".L" + nameTable().head->data.ident.ident +
                    std::to_string(labelCount());
    labelCount()++;
    asmc::Label *label2 = new asmc::Label();
    label2->logicalLine = ifExpr->logicalLine;
    label2->label = ".L" + nameTable().head->data.ident.ident +
                    std::to_string(labelCount());
    labelCount()++;

    gen::Expr cond = this->GenExpr(ifExpr->expr, OutputFile);
    ast::Type boolType = ast::Type();
    boolType.typeName = "bool";
    boolType.opType = asmc::Hard;
    boolType.size = asmc::Byte;
    this->canAssign(boolType, cond.type,
                    "if condition must be a bool cannot resolve {} and {}");

    asmc::Mov *mov = new asmc::Mov();
    mov->logicalLine = logicalLine();
    mov->from = cond.access;
    mov->to = registers()["%eax"]->get(asmc::Byte);
    mov->size = asmc::Byte;
    OutputFile.text << mov;

    asmc::Cmp *cmp = new asmc::Cmp();
    cmp->logicalLine = logicalLine();
    cmp->from = "$0";
    cmp->to = registers()["%eax"]->get(asmc::Byte);
    cmp->size = asmc::Byte;

    OutputFile.text << cmp;

    asmc::Je *je = new asmc::Je();
    je->logicalLine = logicalLine();
    je->to = label1->label;
    OutputFile.text << je;

    if (!ifExpr->falseExpr)
      this->alert("if expression must have a false branch", true, __FILE__,
                  __LINE__);
    // Generate both branches into side files so the common-type
    // conversion below can be emitted for each branch before the
    // join, once both branch types are known. Generation order is
    // unchanged (condition, true, false); only emission is deferred.
    asmc::File trueFile;
    asmc::File falseFile;
    gen::Expr trueExpr = this->GenExpr(ifExpr->trueExpr, trueFile);
    gen::Expr falseExpr = this->GenExpr(ifExpr->falseExpr, falseFile);

    // Common-type rule (design section 6), as for binary
    // expressions: when both branches participate in the integer
    // lattice, the result is computed and typed at the smallest
    // type covering both. Taking the true branch's width instead
    // truncated the result: a narrower branch value bound through
    // `let` and later widened (e.g. assigned into a usize slot)
    // left the destination's upper bytes stale.
    gen::utils::OperandInfo trueInfo, falseInfo;
    const gen::utils::IntTypeInfo *ifCommon = nullptr;
    if (trueExpr.op != asmc::Float && falseExpr.op != asmc::Float &&
        gen::utils::integerOperandInfo(ifExpr->trueExpr, trueExpr.type,
                                       trueInfo) &&
        gen::utils::integerOperandInfo(ifExpr->falseExpr, falseExpr.type,
                                       falseInfo) &&
        !(trueInfo.isLiteral && falseInfo.isLiteral)) {
      ifCommon = gen::utils::commonIntType(trueInfo, falseInfo);
    }
    auto convertBranch = [&](const gen::Expr &value,
                             const gen::utils::OperandInfo &info) {
      if (ifCommon == nullptr)
        return;
      if (info.isLiteral) {
        // A literal branch materializes at the common width.
        if (ifCommon->widthBytes > gen::utils::sizeToInt(value.size)) {
          auto *lmov = new asmc::Mov();
          lmov->logicalLine = logicalLine();
          lmov->size = gen::utils::toSize(ifCommon->widthBytes);
          lmov->from = "$" + std::to_string(info.literalValue);
          lmov->to = registers()["%rax"]->get(lmov->size);
          OutputFile.text << lmov;
        }
        return;
      }
      if (info.typeInfo != nullptr &&
          info.typeInfo->widthBytes < ifCommon->widthBytes)
        emitIntegerExtension(OutputFile, "%rax", *info.typeInfo, *ifCommon);
    };

    OutputFile << trueFile;
    asmc::Mov *mov2 = new asmc::Mov();
    mov2->logicalLine = logicalLine();
    mov2->from = trueExpr.access;
    mov2->to = registers()["%eax"]->get(trueExpr.size);
    mov2->size = trueExpr.size;
    OutputFile.text << mov2;
    convertBranch(trueExpr, trueInfo);

    asmc::Jmp *jmp = new asmc::Jmp();
    jmp->logicalLine = logicalLine();
    jmp->to = label2->label;
    OutputFile.text << jmp;

    OutputFile.text << label1;
    OutputFile << falseFile;
    asmc::Mov *mov3 = new asmc::Mov();
    mov3->logicalLine = logicalLine();
    mov3->from = falseExpr.access;
    mov3->to = registers()["%eax"]->get(falseExpr.size);
    mov3->size = falseExpr.size;
    OutputFile.text << mov3;
    convertBranch(falseExpr, falseInfo);

    OutputFile.text << label2;

    ast::Type type = ast::Type();
    type.typeName = trueExpr.type;
    this->canAssign(
        type, falseExpr.type,
        "if expression must return the same type cannot resolve {} and {}");

    if (ifCommon != nullptr) {
      output.size = gen::utils::toSize(ifCommon->widthBytes);
      output.type = gen::utils::commonResultName(
          trueInfo, trueExpr.type, falseInfo, falseExpr.type, *ifCommon);
      output.access = registers()["%rax"]->get(output.size);
    } else {
      output.access = registers()["%eax"]->get(trueExpr.size);
      output.size = trueExpr.size;
      output.type = trueExpr.type;
    }
  } else {
    auto res = expr->generateExpression(*this, size, typeHint);
    OutputFile << res.file;
    if (res.expr.has_value()) {
      output = *res.expr;
    } else {
      this->alert("Unhandled expression", true, __FILE__, __LINE__);
    }
  }

  if (expr->extention != nullptr) {
    auto type = ast::Type();
    type.typeName = output.type;
    type.size = output.size;

    const auto tempName = "$" + std::to_string(tempCount()++) + "_temp";

    auto mod =
        gen::scope::ScopeManager::getInstance()->assign(tempName, type, false);
    auto *tempSymbol = gen::scope::ScopeManager::getInstance()->get(tempName);
    if (tempSymbol != nullptr) {
      // A caller-owned local return has a cleanup record rather than a heap
      // allocation. It still owns its value and can be consumed by a sink.
      tempSymbol->owned =
          output.owned || (output.storageOrigin == StorageOrigin::Stack &&
                           output.needsDrop && output.transferable);
      tempSymbol->storageOrigin = output.storageOrigin;
      tempSymbol->stackObjectOffset = output.stackObjectOffset;
      tempSymbol->stackCleanupNodeOffset = output.stackCleanupNodeOffset;
      tempSymbol->loanProvenance = output.loanProvenance;
      tempSymbol->loanScope = output.loanScope;
    }
    auto mov2 = new asmc::Mov();
    mov2->logicalLine = logicalLine();
    mov2->from = output.access;
    mov2->to = "-" + std::to_string(mod) + "(%rbp)";
    mov2->size = output.size;
    mov2->op = output.op;
    OutputFile.text << mov2;

    auto extension = static_cast<ast::Expr *>(ast::deepCopy(expr->extention));
    // A postfix cast can wrap the extension's receiver expression
    // (`base.method() as T` parses the extension as the cast, with
    // the call inside it). Unwrap casts to find the call/var whose
    // receiver is retargeted to the temp below; generation still
    // runs on the full extension node, cast included.
    ast::Expr *extensionRoot = extension;
    while (auto *castNode = dynamic_cast<ast::ExplicitCast *>(extensionRoot))
      extensionRoot = castNode->expr;
    auto call = dynamic_cast<ast::CallExpr *>(extensionRoot);
    auto var = dynamic_cast<ast::Var *>(extensionRoot);
    auto bubble = dynamic_cast<ast::Bubble *>(extensionRoot);

    if (call != nullptr) {
      call->call->receiverTransfer = output.transferable;
      call->call->receiverTransferExplicit = output.transferExplicit;
      call->call->modList.invert();
      call->call->modList.push(call->call->ident);
      call->call->modList.invert();
      call->call->ident = tempName;
    } else if (var != nullptr) {
      var->modList.invert();
      var->modList.push(var->Ident);
      var->modList.invert();
      var->Ident = tempName;
    } else if (bubble != nullptr) {
      ast::Expr *bubbleRoot = bubble->expr;
      while (auto *castNode = dynamic_cast<ast::ExplicitCast *>(bubbleRoot))
        bubbleRoot = castNode->expr;
      auto bubbleCall = dynamic_cast<ast::CallExpr *>(bubbleRoot);
      auto bubbleVar = dynamic_cast<ast::Var *>(bubbleRoot);
      if (bubbleCall != nullptr) {
        bubbleCall->call->modList.invert();
        bubbleCall->call->modList.push(bubbleCall->call->ident);
        bubbleCall->call->modList.invert();
        bubbleCall->call->ident = tempName;
      } else if (bubbleVar != nullptr) {
        bubbleVar->modList.invert();
        bubbleVar->modList.push(bubbleVar->Ident);
        bubbleVar->modList.invert();
        bubbleVar->Ident = tempName;
      } else {
        this->alert("Cannot extend an expression of this type", true, __FILE__,
                    __LINE__);
      }
    } else {
      this->alert("Cannot extend an expression of this type", true, __FILE__,
                  __LINE__);
    }

    output =
        this->GenExpr(extension, OutputFile, size, typeHint, preferLocalReturn);

    // Recursive extension generation can assign more scope symbols and grow
    // ScopeManager's symbol vector, invalidating the pointer captured above.
    // Resolve the hidden receiver again before reading or updating its
    // lifecycle state.
    tempSymbol = gen::scope::ScopeManager::getInstance()->get(tempName);

    // An owned value used only as a borrowed receiver still owns its backing
    // allocation. Once the complete chain has produced a value independent of
    // that receiver, preserve the result and release the hidden receiver now;
    // waiting for lexical scope exit lets loop iterations overwrite this slot.
    // Address-like primitives can borrow the receiver's storage (cstr(),
    // for example). Keep that owner in the lexical scope just as for a
    // borrowed class result; only scalar values are independent of it.
    const bool primitiveResult = parse::PRIMITIVE_TYPES.find(output.type) !=
                                 parse::PRIMITIVE_TYPES.end();
    const bool addressResult = output.type == "adr" ||
                               output.type == "generic" ||
                               output.type == "any" || output.type == "object";
    // Function results mark primitives owned too; that flag does not make
    // an address independent of the receiver it points into.
    const bool resultOutlivesReceiver =
        !addressResult &&
        (primitiveResult || output.type == "void" || output.owned);
    if (tempSymbol != nullptr && tempSymbol->owned && tempSymbol->sold == -1 &&
        resultOutlivesReceiver) {
      std::string savedResult;
      std::string resultRegister;
      if (output.type != "void") {
        ast::Type resultType(output.type, output.size);
        resultType.opType = output.op;
        const int resultMod = gen::scope::ScopeManager::getInstance()->assign(
            "", resultType, false);
        savedResult = "-" + std::to_string(resultMod) + "(%rbp)";

        resultRegister = output.op == asmc::Float
                             ? registers()["%xmm0"]->get(output.size)
                             : registers()["%rax"]->get(output.size);

        auto *stage = new asmc::Mov();
        stage->logicalLine = logicalLine();
        stage->from = output.access;
        stage->to = resultRegister;
        stage->size = output.size;
        stage->op = output.op;
        OutputFile.text << stage;

        auto *save = new asmc::Mov();
        save->logicalLine = logicalLine();
        save->from = resultRegister;
        save->to = savedResult;
        save->size = output.size;
        save->op = output.op;
        OutputFile.text << save;
      }

      // assign() may grow the scope symbol vector, so resolve the hidden
      // receiver again instead of retaining a pointer across that operation.
      tempSymbol = gen::scope::ScopeManager::getInstance()->get(tempName);
      if (tempSymbol != nullptr) {
        if (auto *cleanup = deScope(*tempSymbol)) {
          OutputFile << *cleanup;
          delete cleanup;
        }
        tempSymbol->sold = logicalLine();
      }
      if (!savedResult.empty()) {
        auto *restore = new asmc::Mov();
        restore->logicalLine = logicalLine();
        restore->from = savedResult;
        restore->to = resultRegister;
        restore->size = output.size;
        restore->op = output.op;
        OutputFile.text << restore;
        output.access = resultRegister;
      }
    }
  }

  return output;
}

} // namespace gen
