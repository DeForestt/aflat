#include "Parser/AST/Statements/Function.hpp"

#include "CodeGenerator/CodeGenerator.hpp"
#include "CodeGenerator/Scope/ScopeManager.hpp"
#include "Parser/AST.hpp"
#include "Parser/AST/Expressions/List.hpp"
#include "Scanner.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <regex>
#include <set>

namespace ast {
namespace {

bool isConcreteGenericScope(const std::string &scopeName) {
  return scopeName.find('<') != std::string::npos;
}

// True when every path through `statement` ends in a return, so code
// appended after it would be unreachable. Mirrors the helper of the same
// name in If.cpp (kept file-local there).
bool bodyDefinitelyReturns(const ast::Statement *statement) {
  if (statement == nullptr)
    return false;
  if (dynamic_cast<const ast::Return *>(statement) != nullptr)
    return true;
  if (const auto *sequence = dynamic_cast<const ast::Sequence *>(statement))
    return bodyDefinitelyReturns(sequence->Statement1) ||
           bodyDefinitelyReturns(sequence->Statement2);
  if (const auto *branch = dynamic_cast<const ast::If *>(statement))
    return branch->elseStatement != nullptr &&
           bodyDefinitelyReturns(branch->statement) &&
           bodyDefinitelyReturns(branch->elseStatement);
  return false;
}

// Collect the declared parameter names of a function: its args are a
// statement tree of Declare nodes (DecAssign for defaulted parameters),
// chained by Sequences.
void collectParamNames(const ast::Statement *stmt, std::set<std::string> &out) {
  if (stmt == nullptr)
    return;
  if (const auto *sequence = dynamic_cast<const ast::Sequence *>(stmt)) {
    collectParamNames(sequence->Statement1, out);
    collectParamNames(sequence->Statement2, out);
    return;
  }
  if (const auto *declare = dynamic_cast<const ast::Declare *>(stmt)) {
    out.insert(declare->ident);
    return;
  }
  if (const auto *decAssign = dynamic_cast<const ast::DecAssign *>(stmt)) {
    if (decAssign->declare != nullptr)
      out.insert(decAssign->declare->ident);
  }
}

// True when `expr` mentions any name in `names` as a variable, reference,
// or dereference. Used to decide whether a field-default expression
// depends on a constructor parameter: such defaults are written against
// `init`'s scope and cannot be generated inside a `__from__` body, whose
// parameters are different. Calls are walked through their arguments
// (the callee name itself is a function, not a variable); lambda bodies
// open a fresh scope and are not walked.
bool exprReferencesAny(const ast::Expr *expr,
                       const std::set<std::string> &names) {
  if (expr == nullptr)
    return false;
  if (exprReferencesAny(expr->extention, names))
    return true;
  if (const auto *var = dynamic_cast<const ast::Var *>(expr)) {
    if (names.count(var->Ident) > 0)
      return true;
    for (int i = 0; i < var->indices.count; i++)
      if (exprReferencesAny(var->indices.get(i), names))
        return true;
    return false;
  }
  if (const auto *ref = dynamic_cast<const ast::Reference *>(expr))
    return names.count(ref->Ident) > 0;
  if (const auto *deref = dynamic_cast<const ast::DeReference *>(expr))
    return names.count(deref->Ident) > 0;
  if (const auto *compound = dynamic_cast<const ast::Compound *>(expr))
    return exprReferencesAny(compound->expr1, names) ||
           exprReferencesAny(compound->expr2, names);
  if (const auto *ifExpr = dynamic_cast<const ast::IfExpr *>(expr))
    return exprReferencesAny(ifExpr->expr, names) ||
           exprReferencesAny(ifExpr->trueExpr, names) ||
           exprReferencesAny(ifExpr->falseExpr, names);
  if (const auto *callExpr = dynamic_cast<const ast::CallExpr *>(expr)) {
    if (callExpr->call != nullptr) {
      // A method call's receiver travels in `publify`; it is a variable.
      if (!callExpr->call->publify.empty() &&
          names.count(callExpr->call->publify) > 0)
        return true;
      for (int i = 0; i < callExpr->call->Args.count; i++)
        if (exprReferencesAny(callExpr->call->Args.get(i), names))
          return true;
    }
    return false;
  }
  if (const auto *newExpr = dynamic_cast<const ast::NewExpr *>(expr)) {
    for (int i = 0; i < newExpr->args.count; i++)
      if (exprReferencesAny(newExpr->args.get(i), names))
        return true;
    return false;
  }
  if (const auto *structList = dynamic_cast<const ast::StructList *>(expr)) {
    for (int i = 0; i < structList->args.count; i++)
      if (exprReferencesAny(structList->args.get(i), names))
        return true;
    return false;
  }
  if (const auto *list = dynamic_cast<const ast::List *>(expr)) {
    for (const ast::Expr *item : list->items)
      if (exprReferencesAny(item, names))
        return true;
    return false;
  }
  if (const auto *fstring = dynamic_cast<const ast::FStringLiteral *>(expr)) {
    for (const ast::Expr *arg : fstring->args)
      if (exprReferencesAny(arg, names))
        return true;
    return false;
  }
  if (const auto *unionCtor = dynamic_cast<const ast::UnionConstructor *>(expr))
    return exprReferencesAny(unionCtor->expr, names);
  if (const auto *paren = dynamic_cast<const ast::ParenExpr *>(expr))
    return exprReferencesAny(paren->expr, names);
  if (const auto *parenLow = dynamic_cast<const ast::parenExpr *>(expr))
    return exprReferencesAny(parenLow->expr, names);
  if (const auto *buy = dynamic_cast<const ast::Buy *>(expr))
    return exprReferencesAny(buy->expr, names);
  if (const auto *negate = dynamic_cast<const ast::Not *>(expr))
    return exprReferencesAny(negate->expr, names);
  if (const auto *bubble = dynamic_cast<const ast::Bubble *>(expr))
    return exprReferencesAny(bubble->expr, names);
  if (const auto *cast = dynamic_cast<const ast::ExplicitCast *>(expr))
    return exprReferencesAny(cast->expr, names);
  if (const auto *asyncExpr = dynamic_cast<const ast::AsyncExpression *>(expr))
    return exprReferencesAny(asyncExpr->expr, names);
  if (const auto *match = dynamic_cast<const ast::Match *>(expr))
    return exprReferencesAny(match->expr, names);
  return false;
}

std::string functionEmissionKey(std::string label) {
  label.erase(std::remove_if(label.begin(), label.end(),
                             [](unsigned char c) { return std::isspace(c); }),
              label.end());
  return label;
}

int maxFrameOffset(const asmc::File &file) {
  static const std::regex rbpOffsetPattern(R"(-([0-9]+)\(%rbp\))");
  int maxOffset = 0;
  for (auto *inst : file.text) {
    if (inst == nullptr) {
      continue;
    }
    const auto text = inst->toString();
    for (auto it =
             std::sregex_iterator(text.begin(), text.end(), rbpOffsetPattern);
         it != std::sregex_iterator(); ++it) {
      maxOffset = std::max(maxOffset, std::stoi((*it)[1].str()));
    }
  }
  return maxOffset;
}

int alignFrameSize(int bytes) { return ((bytes + 15) / 16) * 16; }

asmc::Mov *movq(const std::string &from, const std::string &to, int line) {
  auto *mov = new asmc::Mov();
  mov->from = from;
  mov->to = to;
  mov->size = asmc::QWord;
  mov->logicalLine = line;
  return mov;
}

asmc::File asyncConstructor(const Function &function,
                            const std::string &constructorLabel,
                            const std::string &bodyLabel, int capturedArgs) {
  asmc::File file;
  const int argc = capturedArgs;
  static const std::array<std::string, 6> regs = {"%rdi", "%rsi", "%rdx",
                                                  "%rcx", "%r8",  "%r9"};

  auto *global = new asmc::LinkTask();
  global->command = "global";
  global->operand = constructorLabel;
  file.linker << global;
  auto *label = new asmc::Label();
  label->label = constructorLabel;
  label->logicalLine = function.logicalLine;
  file.text << label;
  auto *push = new asmc::Push();
  push->op = "%rbp";
  push->logicalLine = function.logicalLine;
  file.text << push;
  file.text << movq("%rsp", "%rbp", function.logicalLine);
  auto *sub = new asmc::Subq();
  sub->op1 = "$64";
  sub->op2 = "%rsp";
  sub->logicalLine = function.logicalLine;
  file.text << sub;

  for (int i = 0; i < argc; ++i)
    file.text << movq(regs[i], "-" + std::to_string((i + 1) * 8) + "(%rbp)",
                      function.logicalLine);

  auto *bodyAddress = new asmc::Lea();
  bodyAddress->from = bodyLabel + "(%rip)";
  bodyAddress->to = "%rdi";
  bodyAddress->logicalLine = function.logicalLine;
  file.text << bodyAddress;
  for (int i = 0; i < std::min(argc, 5); ++i)
    file.text << movq("-" + std::to_string((i + 1) * 8) + "(%rbp)", regs[i + 1],
                      function.logicalLine);
  if (argc == 6) {
    file.text << movq("-48(%rbp)", "%rax", function.logicalLine);
    file.text << movq("%rax", "(%rsp)", function.logicalLine);
  }

  auto *call = new asmc::Call();
  call->function = "af_task_create" + std::to_string(argc);
  call->logicalLine = function.logicalLine;
  file.text << call;
  auto *ret = new asmc::Return();
  ret->logicalLine = function.logicalLine;
  file.text << ret;
  return file;
}

asmc::File asyncMainWrapper(const std::string &constructorLabel, int line) {
  asmc::File file;
  auto *global = new asmc::LinkTask();
  global->command = "global";
  global->operand = "main";
  file.linker << global;
  auto *label = new asmc::Label();
  label->label = "main";
  label->logicalLine = line;
  file.text << label;
  auto *push = new asmc::Push();
  push->op = "%rbp";
  file.text << push;
  file.text << movq("%rsp", "%rbp", line);
  auto *construct = new asmc::Call();
  construct->function = constructorLabel;
  file.text << construct;
  file.text << movq("%rax", "%rdi", line);
  auto *run = new asmc::Call();
  run->function = "af_task_run";
  file.text << run;
  auto *ret = new asmc::Return();
  file.text << ret;
  return file;
}

std::vector<asmc::Instruction *> asyncDispatch(const Function &function) {
  std::vector<asmc::Instruction *> instructions;
  instructions.push_back(movq("%rbp", "%rdi", function.logicalLine));
  instructions.push_back(movq("%rsp", "%rsi", function.logicalLine));
  // Enter the task's typed frame: af_task_frame_enter measures the
  // frame extent from %rbp-%rsp (the optimizer passes can grow the
  // prologue allocation after this dispatch is emitted, so no
  // compile-time constant is trusted), maps the frame on first entry
  // (copying the prologue's saved-argument region into it) and
  // transplants this entry's stack-top pair into the frame top. It
  // returns the frame top in %rax and the frame floor in %rdx; the
  // body then runs with %rbp aimed at the frame top and %rsp at the
  // floor. The frame never moves again, so locals keep their
  // addresses across suspensions.
  auto *enter = new asmc::Call();
  enter->function = "af_task_frame_enter";
  enter->logicalLine = function.logicalLine;
  instructions.push_back(enter);
  instructions.push_back(movq("%rax", "%rbp", function.logicalLine));
  instructions.push_back(movq("%rdx", "%rsp", function.logicalLine));
  auto *state = new asmc::Call();
  state->function = "af_task_frame_state";
  state->logicalLine = function.logicalLine;
  instructions.push_back(state);
  for (int state = 1; state <= function.asyncStateCounter; ++state) {
    auto *compare = new asmc::Cmp();
    compare->from = "$" + std::to_string(state);
    compare->to = "%eax";
    compare->size = asmc::DWord;
    compare->logicalLine = function.logicalLine;
    instructions.push_back(compare);
    auto *jump = new asmc::Je();
    jump->to = function.asyncStateLabel(state);
    jump->logicalLine = function.logicalLine;
    instructions.push_back(jump);
  }
  auto *validStart = new asmc::Cmp();
  validStart->from = "$0";
  validStart->to = "%eax";
  validStart->size = asmc::DWord;
  validStart->logicalLine = function.logicalLine;
  instructions.push_back(validStart);
  auto *startJump = new asmc::Je();
  startJump->to = function.asyncStartLabel();
  startJump->logicalLine = function.logicalLine;
  instructions.push_back(startJump);
  instructions.push_back(movq("%rax", "%rdi", function.logicalLine));
  auto *invalid = new asmc::Call();
  invalid->function = "af_task_invalid_state";
  invalid->logicalLine = function.logicalLine;
  instructions.push_back(invalid);
  auto *invalidReturn = new asmc::Return();
  invalidReturn->logicalLine = function.logicalLine;
  instructions.push_back(invalidReturn);
  auto *start = new asmc::Label();
  start->label = function.asyncStartLabel();
  start->logicalLine = function.logicalLine;
  instructions.push_back(start);
  return instructions;
}

} // namespace

void resetSharedGenericFunctionEmissions() {}

void Function::parseFunctionBody(links::LinkedList<lex::Token *> &tokens,
                                 parse::Parser &parser) {
  const int declarationLine = this->logicalLine > 0 ? this->logicalLine : 1;
  if (tokens.head == nullptr) {
    throw err::Exception(
        "Line: " + std::to_string(declarationLine) +
        " Incomplete function declaration: expected `{` to begin the body "
        "or `;` for a declaration");
  }
  if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr) {
    auto sym = *dynamic_cast<lex::OpSym *>(tokens.peek());

    // Check for a ':'
    if (sym.Sym == ':') {
      // make the next word a decorator.
      tokens.pop();
      auto *decor = dynamic_cast<lex::LObj *>(tokens.pop());
      if (decor == nullptr)
        throw err::Exception("Line: " + std::to_string(declarationLine) +
                             " Expected Identifier after ':'");
      this->decorator = decor->meta;
      this->decoratorTemplateTypes =
          parser.parseTemplateTypeList(tokens, decor->lineCount);

      auto nextSym = dynamic_cast<lex::OpSym *>(tokens.peek());
      if (nextSym == nullptr)
        throw err::Exception("Line: " + std::to_string(declarationLine) +
                             " Expected a function body after decorator");
      sym = *nextSym;
      if (sym.Sym == '.') {
        tokens.pop();
        auto *lob = dynamic_cast<lex::LObj *>(tokens.pop());
        if (lob == nullptr)
          throw err::Exception("Line: " + std::to_string(declarationLine) +
                               " Expected Identifier after '.'");
        this->decNSP = this->decorator;
        this->decorator = lob->meta;
        this->decoratorTemplateTypes =
            parser.parseTemplateTypeList(tokens, lob->lineCount);

        if (dynamic_cast<lex::OpSym *>(tokens.peek()) == nullptr)
          throw err::Exception("Line: " + std::to_string(declarationLine) +
                               " Expected a function body after decorator");
        sym = *dynamic_cast<lex::OpSym *>(tokens.peek());
      };
      if (sym.Sym == '(') {
        tokens.pop();
        if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr &&
            dynamic_cast<lex::OpSym *>(tokens.peek())->Sym == ')') {
          auto symp = dynamic_cast<lex::OpSym *>(tokens.pop());
          if (symp->Sym != ')')
            throw err::Exception("Expected closed parenthesis got " +
                                 std::string(1, symp->Sym));
        } else {
          bool pop = false;
          do {
            if (pop)
              tokens.pop();
            this->decoratorArgs.push(parser.parseExpr(tokens));
            pop = true;
          } while (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr &&
                   dynamic_cast<lex::OpSym *>(tokens.peek())->Sym == ',');
          if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr) {
            auto symp = dynamic_cast<lex::OpSym *>(tokens.pop());
            if (symp->Sym != ')')
              throw err::Exception("Expected closed parenthesis got " +
                                   std::string(1, symp->Sym));
          }
        }
      };
      if (dynamic_cast<lex::OpSym *>(tokens.peek()) == nullptr)
        throw err::Exception("Line: " + std::to_string(declarationLine) +
                             " Expected a function body");
      sym = *dynamic_cast<lex::OpSym *>(tokens.peek());
    }

    if (sym.Sym == '{') {
      tokens.pop();
      parser.pushAsyncContext(this->isAsync);
      this->statement = parser.parseStmt(tokens);
      parser.popAsyncContext();
      if (tokens.head != nullptr)
        this->logicalLine = lex::tokenLine(tokens.peek());
    } else if (sym.Sym == ';') {
      this->statement = nullptr;
      this->logicalLine = sym.lineCount;
    } else {
      throw err::Exception(
          "Line: " + std::to_string(declarationLine) +
          " Incomplete function declaration: expected `{` to begin the body "
          "or `;` for a declaration");
    }
  } else
    throw err::Exception(
        "Line: " + std::to_string(declarationLine) +
        " Incomplete function declaration: expected `{` to begin the body "
        "or `;` for a declaration");
}

Function::Function(const string &ident, const ScopeMod &scope, const Type &type,
                   const Op op, const std::string &scopeName,
                   links::LinkedList<lex::Token *> &tokens,
                   parse::Parser &parser, bool optional, bool safe,
                   bool sinksReceiver)
    : scope(scope), type(type), op(op), scopeName(scopeName),
      optional(optional), safe(safe), sinksReceiver(sinksReceiver) {
  this->ident.ident = ident;
  this->useType = type;
  this->returnLowOwnership = type.isLoan;
  this->args = parser.parseArgs(tokens, ',', ')', this->argTypes, this->req,
                                this->mutability, this->optConvertionIndices,
                                this->readOnly);

  parseFunctionBody(tokens, parser);
}

Function::Function(const ScopeMod &scope,
                   links::LinkedList<lex::Token *> &tokens,
                   std::vector<std::string> genericTypes, parse::Parser &parser,
                   bool safe, bool isAsync, bool sinksReceiver)
    : scope(scope), genericTypes(genericTypes), safe(safe), isAsync(isAsync),
      sinksReceiver(sinksReceiver) {
  // updated function syntax
  // func <ident>(<args>) -> <type> { <body> }
  const int declarationLine =
      tokens.head != nullptr ? lex::tokenLine(tokens.peek()) : 1;
  const auto ident = tokens.head != nullptr
                         ? dynamic_cast<lex::LObj *>(tokens.pop())
                         : nullptr;
  if (ident == nullptr)
    throw err::Exception("Line: " + std::to_string(declarationLine) +
                         " Expected Identifier in function declaration");

  this->ident.ident = ident->meta;
  this->logicalLine = ident->lineCount;

  auto openBracket = tokens.head != nullptr
                         ? dynamic_cast<lex::OpSym *>(tokens.pop())
                         : nullptr;
  if (openBracket == nullptr || openBracket->Sym != '(')
    throw err::Exception("Line: " + std::to_string(ident->lineCount) +
                         " Expected '(' after function name");
  this->args = parser.parseArgs(tokens, ',', ')', this->argTypes, this->req,
                                this->mutability, this->optConvertionIndices,
                                this->readOnly);

  auto arrow = tokens.head != nullptr
                   ? dynamic_cast<lex::Symbol *>(tokens.peek())
                   : nullptr;
  bool ampersandReturn = false;
  if (arrow && arrow->meta == "->") {
    tokens.pop();

    while (true) {
      if (auto modifier = tokens.head != nullptr
                              ? dynamic_cast<lex::LObj *>(tokens.peek())
                              : nullptr) {
        if (modifier->meta == "immutable") {
          this->returnImmutable = true;
          tokens.pop();
          continue;
        }
        if (modifier->meta == "loan") {
          this->returnLowOwnership = true;
          tokens.pop();
          continue;
        }
        if (modifier->meta == "local") {
          this->returnsLocal = true;
          tokens.pop();
          continue;
        }
      }
      break;
    }

    if (auto loanMarker = tokens.head != nullptr
                              ? dynamic_cast<lex::OpSym *>(tokens.peek())
                              : nullptr;
        loanMarker != nullptr && loanMarker->Sym == '&') {
      if (this->returnLowOwnership)
        throw err::Exception("Cannot combine `loan` and `&` return syntax on "
                             "line " +
                             std::to_string(ident->lineCount));
      ampersandReturn = true;
      tokens.pop();
    }

    auto typeName = tokens.head != nullptr
                        ? dynamic_cast<lex::LObj *>(tokens.pop())
                        : nullptr;
    if (typeName == nullptr)
      throw err::Exception("Line: " + std::to_string(ident->lineCount) +
                           " Expected a return type after `->`");
    parser.checkBareTypeUse(typeName->meta, typeName->lineCount);
    auto type =
        parser
            .getTypeList()[parser.extendDottedTypeName(tokens, typeName->meta)];
    if (type == nullptr)
      type = new Type(typeName->meta, asmc::QWord);
    auto templateTypeList =
        parser.parseTemplateTypeList(tokens, typeName->lineCount);

    auto typenameStr = type->typeName;
    if (!templateTypeList.empty()) {
      typenameStr += "<";
      for (size_t i = 0; i < templateTypeList.size(); ++i) {
        typenameStr += templateTypeList[i];
        if (i != templateTypeList.size() - 1) {
          typenameStr += ",";
        }
      }
      typenameStr += ">";
    };

    this->type = Type(typenameStr, type->size);
    this->type.opType = type->opType;
    this->type.isGeneric = type->isGeneric;
    this->type.safeType = type->safeType;
    this->type.pedantic = type->pedantic;
    this->type.typeHint = type->typeHint;
  } else {
    this->type = *parser.getTypeList()["void"];
    this->autoType = true;
  }
  this->useType = this->type;

  auto optional = tokens.head != nullptr
                      ? dynamic_cast<lex::Ref *>(tokens.peek())
                      : nullptr;
  if (optional != nullptr) {
    this->optional = true;
    tokens.pop();
  } else if (auto opSym = tokens.head != nullptr
                              ? dynamic_cast<lex::OpSym *>(tokens.peek())
                              : nullptr) {
    if (opSym->Sym == '!') {
      this->error = true;
      tokens.pop();
    }
  }

  if (ampersandReturn) {
    if (this->optional || this->error) {
      this->returnPayloadLoan = true;
    } else {
      // `-> &T` is the direct spelling of the existing `-> loan T` form.
      this->returnLowOwnership = true;
      this->type.isLoan = true;
      this->useType.isLoan = true;
    }
  }

  parseFunctionBody(tokens, parser);
}

gen::GenerationResult const Function::generate(gen::CodeGenerator &generator) {
  if (generator.scope() != nullptr && !this->globalLocked && !this->isLambda &&
      this->statement != nullptr && !this->hidden &&
      (this->ident.ident == "__class_accessor__" ||
       this->ident.ident.rfind("__class_accessor___ovl", 0) == 0) &&
      !this->argTypes.empty()) {
    generator.alert(
        "__class_accessor__ should declare zero explicit arguments; "
        "implicit accessor calls pass no arguments",
        false);
  }
  if (this->sinksReceiver &&
      (generator.scope() == nullptr || this->isLambda || this->globalLocked)) {
    generator.alert("sink can only be used on class methods", true, __FILE__,
                    __LINE__);
  }

  auto registerGenericFunction = [&]() {
    // A generic function's home module: diagnostics raised while a
    // specialization is generated belong to the definition. Import
    // stamps imported functions; a same-module function takes the
    // module currently being compiled.
    if (this->definitionFile.empty()) {
      this->definitionFile = generator.diagnosticFile();
      this->definitionSource = generator.source();
    }
    auto &functions = generator.genericFunctions();
    const std::string baseIdent = this->ident.ident;
    int nextOverload = 0;
    const std::string overloadPrefix = baseIdent + "_ovl";
    for (const auto &candidate : functions) {
      if (candidate.ident.ident == baseIdent ||
          candidate.ident.ident.rfind(overloadPrefix, 0) == 0)
        nextOverload = std::max(nextOverload, candidate.overloadIndex + 1);
    }
    if (nextOverload > 0) {
      this->overloadIndex = nextOverload;
      this->ident.ident += "_ovl" + std::to_string(nextOverload);
    }
    functions << *this;
  };

  if (this->isAsync && this->statement != nullptr) {
    if (!this->genericTypes.empty()) {
      registerGenericFunction();
      return {asmc::File(), std::nullopt};
    }
    // A lambda is a free function even when it textually sits inside
    // a class: it captures no receiver, so it never takes the method
    // treatment (an extra captured `my` argument in the task ABI).
    const bool asyncMethod =
        !this->isLambda && generator.scope() != nullptr && !globalLocked;
    const bool hiddenDefinition =
        this->hidden ||
        (generator.scope() != nullptr && generator.scope()->hidden &&
         !generator.emittingLazyConcreteMethod());
    if (hiddenDefinition) {
      auto *bodyStatement = this->statement;
      this->statement = nullptr;
      auto registration = this->generate(generator);
      this->statement = bodyStatement;
      // Concrete generic classes retain hidden bodies for lazy emission.
      // Async registration temporarily removes the body, so restore it on
      // the registered method as well as on the original AST node.
      if (generator.scope() != nullptr &&
          isConcreteGenericScope(generator.scope()->Ident)) {
        auto *registered = generator.scope()->nameTable[this->ident.ident];
        if (registered != nullptr)
          registered->statement = bodyStatement;
      }
      return registration;
    }
    const std::string declaredIdent = this->ident.ident;
    const int capturedArgs =
        static_cast<int>(this->argTypes.size()) + (asyncMethod ? 1 : 0);
    if (capturedArgs > 6)
      generator.alert("async functions support at most six arguments", true,
                      __FILE__, __LINE__);
    if (this->type.opType == asmc::Float)
      generator.alert("async functions cannot return float yet", true, __FILE__,
                      __LINE__);
    for (const auto &arg : this->argTypes) {
      if (arg.opType == asmc::Float)
        generator.alert("async functions cannot capture float arguments yet",
                        true, __FILE__, __LINE__);
    }

    auto *bodyStatement = this->statement;
    this->statement = nullptr;
    auto registration = this->generate(generator);
    this->statement = bodyStatement;
    if (asyncMethod)
      this->ident.ident = declaredIdent;

    Function body(*this, false);
    body.ident.ident = "__af_async_body_" + this->ident.ident;
    body.isAsync = false;
    body.isAsyncBody = true;
    body.globalLocked = !asyncMethod;
    auto bodyFile = body.generate(generator).file;

    const bool isMain = this->ident.ident == "main";
    const std::string constructorLabel =
        isMain        ? "__af_async_main"
        : asyncMethod ? "pub_" + this->scopeName + "_" + this->ident.ident
                      : this->ident.ident;
    const std::string bodyLabel =
        asyncMethod ? "pub_" + this->scopeName + "_" + body.ident.ident
                    : body.ident.ident;
    asmc::File file;
    file << registration.file;
    file << bodyFile;
    auto constructorFile =
        asyncConstructor(*this, constructorLabel, bodyLabel, capturedArgs);
    if (this->scope == ast::Export) {
      const std::string exportedLabel =
          generator.moduleId() + '.' + constructorLabel;
      auto *global = new asmc::LinkTask();
      global->command = "global";
      global->operand = exportedLabel;
      global->logicalLine = this->logicalLine;
      file.linker << global;
      auto *label = new asmc::Label();
      label->label = exportedLabel;
      label->logicalLine = this->logicalLine;
      // Generated instruction lists are reversed before assembly is written.
      // Append the alias after the constructor label here so it appears
      // immediately before that label in the emitted assembly.
      constructorFile.text.append(label);
    }
    file << constructorFile;
    if (isMain) {
      if (!this->argTypes.empty())
        generator.alert("async main cannot take arguments", true, __FILE__,
                        __LINE__);
      file << asyncMainWrapper(constructorLabel, this->logicalLine);
    }
    return {file, std::nullopt};
  }
  // if the function is generic, do not generate code for it. It will be
  // generated when it is called with specific types.
  if (this->genericTypes.size() > 0) {
    registerGenericFunction();
    return {asmc::File(), std::nullopt};
  }

  bool hidden = false;
  asmc::File file;
  ast::Function *saveFunc = generator.currentFunction();
  int saveIntArgs = generator.intArgsCounter();
  bool isLambda = this->isLambda;

  auto sameSignature = [&](const ast::Function &other) {
    if (this->argTypes.size() != other.argTypes.size() ||
        this->type.typeName != other.type.typeName ||
        this->returnsLocal != other.returnsLocal ||
        this->sinksReceiver != other.sinksReceiver || this->req != other.req ||
        this->mutability != other.mutability ||
        this->readOnly != other.readOnly)
      return false;
    for (size_t i = 0; i < this->argTypes.size(); ++i) {
      const auto &left = this->argTypes[i];
      const auto &right = other.argTypes[i];
      if (left.typeName != right.typeName || left.isRvalue != right.isRvalue ||
          left.isLocal != right.isLocal || left.isLoan != right.isLoan ||
          left.isReference != right.isReference ||
          left.arraySize != right.arraySize)
        return false;
    }
    return true;
  };

  auto assignOverloadSuffix =
      [&](links::SLinkedList<ast::Function, std::string> &table,
          bool requireGlobalScope) {
        if (this->isLambda)
          return;
        const bool concreteGenericBody =
            this->statement != nullptr && !this->hidden &&
            isConcreteGenericScope(this->scopeName);
        if (concreteGenericBody) {
          for (const auto &candidate : table) {
            if (candidate.ident.ident == this->ident.ident &&
                candidate.scopeName == this->scopeName &&
                sameSignature(candidate) &&
                (candidate.hidden || candidate.statement == nullptr))
              return;
          }
        }
        if (auto *firstInstance = table[this->ident.ident]) {
          bool forwardDeclaration =
              (firstInstance->statement == nullptr &&
               this->statement != nullptr &&
               (requireGlobalScope || sameSignature(*firstInstance)));
          const bool deferredHiddenBody =
              firstInstance->hidden && !this->hidden &&
              firstInstance->scopeName == this->scopeName &&
              firstInstance->ident.ident == this->ident.ident &&
              sameSignature(*firstInstance);
          if (!forwardDeclaration && !deferredHiddenBody &&
              !firstInstance->wasGeneric &&
              (!requireGlobalScope || this->scopeName == "global")) {
            this->overloadIndex = 1;
            while (auto *candidate =
                       table[this->ident.ident + "_ovl" +
                             std::to_string(this->overloadIndex)]) {
              // Class declaration passes already reserve overload slots.
              // Their bodies must reuse those labels for the existing ABI.
              // A new shell reserves a fresh slot. Only a matching body can
              // reuse a slot reserved by the declaration pass.
              if (this->statement != nullptr && sameSignature(*candidate) &&
                  (candidate->hidden || candidate->statement == nullptr))
                break;
              ++this->overloadIndex;
            }
            this->ident.ident += "_ovl" + std::to_string(this->overloadIndex);
          }
        }
      };

  if (generator.scope() == nullptr || this->globalLocked) {
    assignOverloadSuffix(generator.nameTable(), true);
    if (!this->isLambda) {
      generator.nameTable() << *this;
    }
  } else {
    if (!this->isLambda)
      this->scopeName = generator.scope()->Ident;
    assignOverloadSuffix(generator.scope()->nameTable, false);
    generator.scope()->nameTable << *this;
    if (this->op != ast::None)
      if (!this->isLambda)
        this->scopeName = generator.scope()->Ident;
    generator.scope()->overloadTable << *this;
    if (this->scope == ast::Public)
      if (!this->isLambda)
        generator.scope()->publicNameTable << *this;
  }

  if (this->statement != nullptr && !this->hidden) {
    std::string emittedLabel;
    if (generator.scope() == nullptr || this->isLambda || this->globalLocked)
      emittedLabel = this->ident.ident;
    else
      emittedLabel =
          "pub_" + generator.scope()->Ident + "_" + this->ident.ident;
    if (this->scopeName != "global")
      emittedLabel = "pub_" + this->scopeName + "_" + this->ident.ident;

    const auto emissionKey = functionEmissionKey(emittedLabel);
    if (isConcreteGenericScope(this->scopeName) && !this->isAsyncBody &&
        generator.generatedLazyConcreteMethodNames().find(emissionKey) ==
            generator.generatedLazyConcreteMethodNames().end())
      return {file, std::nullopt};

    if (isConcreteGenericScope(this->scopeName) &&
        generator.suppressLazyMethodEmission())
      return {file, std::nullopt};

    if (!generator.generatedFunctionNames().insert(emissionKey).second)
      return {file, std::nullopt};
  }

  if (this->statement != nullptr && !this->hidden) {
    gen::scope::ScopeManager::getInstance()->pushScope(true);
    generator.currentFunction() = this;
    bool saveIn = generator.inFunction();
    generator.inFunction() = true;
    gen::Class *saveScope = generator.scope();
    bool saveGlobal = generator.globalScope();
    generator.globalScope() = false;

    auto label = new asmc::Label;
    label->logicalLine = this->logicalLine;
    if (generator.scope() == nullptr || this->isLambda || this->globalLocked)
      label->label = this->ident.ident;
    else
      label->label =
          "pub_" + generator.scope()->Ident + "_" + this->ident.ident;
    if (this->scopeName != "global") {
      label->label = "pub_" + this->scopeName + "_" + this->ident.ident;
      gen::Type *tScope = *generator.typeList()[this->scopeName];
      if (tScope == nullptr)
        generator.alert("Failed to locate function Scope");
      if (dynamic_cast<gen::Class *>(tScope) == nullptr)
        generator.alert("Can only scope to  a class");
      generator.scope() = dynamic_cast<gen::Class *>(tScope);
      if (generator.scope()->hidden) {
        hidden = true;
      }
    }

    asmc::Push *push = new asmc::Push();
    push->logicalLine = this->logicalLine;
    push->op = "%rbp";
    asmc::Mov *mov = new asmc::Mov();
    mov->logicalLine = this->logicalLine;
    mov->size = asmc::QWord;
    mov->from = "%rsp";
    mov->to = "%rbp";

    if (this->scope == ast::Export) {
      auto link = new asmc::LinkTask();
      link->logicalLine = this->logicalLine;
      link->command = "global";
      link->operand = generator.moduleId() + '.' + label->label;
      file.linker.push(link);
      auto label2 = new asmc::Label();
      label2->label = generator.moduleId() + '.' + label->label;
      file.text << label2;
    }

    file.text.push(label);
    file.text.push(push);
    file.text.push(mov);
    // push the callee preserved registers
    auto push2 = new asmc::Push();
    push2->logicalLine = this->logicalLine;
    push2->op = "%rbx";
    file.text.push(push2);
    auto push3 = new asmc::Push();
    push3->logicalLine = this->logicalLine;

    int AlignmentLoc = file.text.count;
    generator.intArgsCounter() = 0;

    this->useType = this->type;

    if (generator.scope() != nullptr && this->type.typeName == "Self") {
      this->useType = Type(generator.scope()->Ident, asmc::QWord);
      // needs to change useType in the class nameTables
      auto cl = generator.typeList()[this->scopeName];
      if (cl != nullptr) {
        auto c = dynamic_cast<gen::Class *>(*cl);
        if (c != nullptr) {
          auto privateFunc = c->nameTable[this->ident.ident];
          if (privateFunc != nullptr) {
            privateFunc->useType = this->useType;
          }
          auto publicFunc = c->publicNameTable[this->ident.ident];
          if (publicFunc != nullptr) {
            publicFunc->useType = this->useType;
          }
        }
      }
    }

    generator.returnType() = this->useType;
    generator.beginStackCleanupFrame(true);

    if (this->returnsLocal) {
      if (!this->optional && !this->error &&
          (parse::PRIMITIVE_TYPES.find(this->useType.typeName) !=
               parse::PRIMITIVE_TYPES.end() ||
           this->useType.typeName == "void")) {
        generator.alert("local returns require a union, struct, class, or "
                        "object type",
                        true, __FILE__, __LINE__);
      }
      ast::Type destinationType("adr", asmc::QWord);
      const int destinationOffset =
          gen::scope::ScopeManager::getInstance()->assign(
              "__local_return_destination", destinationType, false, false);
      this->localReturnDestinationOffset = destinationOffset;
      auto *saveDestination = new asmc::Mov();
      saveDestination->logicalLine = this->logicalLine;
      saveDestination->size = asmc::QWord;
      saveDestination->from =
          generator.intArgs()[generator.intArgsCounter()].get(asmc::QWord);
      saveDestination->to = "-" + std::to_string(destinationOffset) + "(%rbp)";
      file.text << saveDestination;
      generator.intArgsCounter()++;
    }

    auto link = new asmc::LinkTask();
    link->logicalLine = this->logicalLine;
    link->command = "global";
    link->operand = label->label;

    if (generator.scope() != nullptr && !this->isLambda &&
        !this->globalLocked) {
      // add the opo to the arguments of the function
      auto movy = new asmc::Mov();
      movy->logicalLine = this->logicalLine;
      movy->from =
          generator.intArgs()[generator.intArgsCounter()].get(asmc::QWord);

      auto ty = ast::Type();
      ty.typeName = generator.scope()->Ident;
      ty.size = asmc::QWord;
      const bool isConstructor = this->ident.ident == "init" ||
                                 this->ident.ident.rfind("init_ovl", 0) == 0;
      const bool ownsReceiver = this->sinksReceiver || isConstructor ||
                                this->ident.ident.rfind("__from__", 0) == 0;
      ty.isLoan = !ownsReceiver;

      int byteMod = gen::scope::ScopeManager::getInstance()->assign(
          "my", ty, false, false, this->safe);
      auto my = gen::scope::ScopeManager::getInstance()->get("my");
      my->owned = ownsReceiver;
      if (!ownsReceiver)
        my->loanProvenance = gen::LoanProvenance::FunctionInput;

      movy->size = asmc::QWord;
      movy->to = "-" + std::to_string(byteMod) + +"(%rbp)";
      file.text << movy;
      generator.intArgsCounter()++;
    };
    int counter = 0;
    auto argmute = generator.GenArgs(this->args, file, *this, counter);
    if (!isLambda && this->scope == ast::Public &&
        (!hidden || isConcreteGenericScope(this->scopeName))) {
      if (isConcreteGenericScope(this->scopeName))
        link->command = "weak";
      file.linker.push(link);
    }

    file << argmute;
    const int asyncDispatchLocation = file.text.count;

    // if the function is 'init' and scope is a class, add the default value
    const bool isConstructor = this->ident.ident == "init" ||
                               this->ident.ident.rfind("init_ovl", 0) == 0;
    // `__from__` functions construct `my` exactly as `init` does (the
    // receiver-ownership logic above already treats them as
    // constructors), so they must run the same field-default
    // initializers: without them a class-type field -- above all a
    // `local` field -- is left as uninitialized memory in every
    // `__from__`-built object, and its cleanup (del) later runs on
    // garbage.
    const bool isFrom = this->ident.ident.rfind("__from__", 0) == 0;
    if ((isConstructor || isFrom) && generator.scope() != nullptr &&
        !globalLocked) {
      // A field default is written against `init`'s parameters. Inside a
      // `__from__` body those parameters do not exist, so a default that
      // references one cannot be generated there: it is skipped, and the
      // `__from__` body owns that field (DeForestt's vector/deque
      // `__from__` bodies hand-assign exactly the fields whose defaults
      // are parameter-dependent). Defaults that reference no constructor
      // parameter run in `__from__` exactly as in `init`.
      std::set<std::string> constructorParams;
      if (isFrom) {
        for (auto &candidate : generator.scope()->nameTable) {
          if (candidate.ident.ident == "init" ||
              candidate.ident.ident.rfind("init_ovl", 0) == 0)
            collectParamNames(candidate.args, constructorParams);
        }
      }
      // add all of the default values from the scopes list
      for (ast::DecAssign it : generator.scope()->defaultValues) {
        if (isFrom && !constructorParams.empty() &&
            exprReferencesAny(it.expr, constructorParams))
          continue;
        ast::Assign assign = ast::Assign();
        assign.Ident = ("my");
        assign.override = true;
        assign.expr = it.expr;
        assign.modList = LinkedList<std::string>();
        assign.modList.push(it.declare->ident);
        file << generator.GenSTMT(&assign);
      }
    }

    asmc::File statement = generator.GenSTMT(this->statement);
    // check if the last statement is a return statement
    if (statement.text.count > 0) {
      if (!generator.currentFunction()->has_return) {
        // if the function name is init then we need to alert to return
        // 'my'. A fallible constructor whose body definitely returns is
        // the one exception: its explicit return already sold 'my' to
        // the result wrapper, so generating the appended return would
        // trip the sold-variable check. (For infallible constructors
        // the appended return is dead code, but its generation feeds
        // the ownership bookkeeping for the class, so it stays.)
        if (isConstructor &&
            !(this->error && bodyDefinitelyReturns(this->statement))) {
          auto returnStmt = new ast::Return();
          returnStmt->logicalLine = this->logicalLine;
          auto var = new ast::Var();
          var->Ident = "my";
          returnStmt->expr = var;
          statement << generator.GenSTMT(returnStmt);
        } else {
          // Falling off the body must release the same owners as an explicit
          // return, including heap locals and consumed arguments.
          statement << generator.emitFunctionExitCleanups();
          asmc::Return *ret = new asmc::Return();
          ret->logicalLine = this->logicalLine;
          statement.text.push(ret);
        };
      }
    } else {
      statement << generator.emitFunctionExitCleanups();
      auto pop = new asmc::Pop();
      pop->logicalLine = this->logicalLine;
      pop->op = "%rbx";
      statement.text.push(pop);
      auto ret = new asmc::Return();
      ret->logicalLine = this->logicalLine;
      statement.text.push(ret);
    }
    file << statement;

    const int stackCleanupHead = generator.stackCleanupHeadOffset();
    generator.endStackCleanupFrame();

    auto sub = new asmc::Subq;
    sub->logicalLine = this->logicalLine;
    const int trackedFrame =
        gen::scope::ScopeManager::getInstance()->getStackAlignment();
    const int emittedFrame = alignFrameSize(maxFrameOffset(file));
    const int frameSize = std::max(trackedFrame, emittedFrame);
    sub->op1 = "$" + std::to_string(frameSize);
    sub->op2 = generator.registers()["%rsp"]->get(asmc::QWord);
    file.text.insert(sub, AlignmentLoc + 1);
    if (stackCleanupHead != 0) {
      auto *clearCleanupHead = new asmc::Mov();
      clearCleanupHead->logicalLine = this->logicalLine;
      clearCleanupHead->from = "$0";
      clearCleanupHead->to = "-" + std::to_string(stackCleanupHead) + "(%rbp)";
      clearCleanupHead->size = asmc::QWord;
      // The head lives in this function's frame, so establish the frame
      // before writing its null sentinel.
      file.text.insert(clearCleanupHead, AlignmentLoc + 2);
    }
    if (this->isAsyncBody) {
      auto dispatch = asyncDispatch(*this);
      // insert() uses a one-based position. Account for both prologue
      // insertions so dispatch runs after every incoming argument is saved:
      // af_task_frame_enter may clobber the argument registers.
      int location =
          asyncDispatchLocation + 2 + (stackCleanupHead != 0 ? 1 : 0);
      for (auto *instruction : dispatch)
        file.text.insert(instruction, location++);
    }

    generator.scope() = saveScope;
    generator.globalScope() = saveGlobal;
    generator.inFunction() = saveIn;
    gen::scope::ScopeManager::getInstance()->popScope(&generator, file, true);
  }

  generator.intArgsCounter() = saveIntArgs;
  generator.currentFunction() = saveFunc;
  return {file, std::nullopt};
};

gen::Expr Function::toExpr(gen::CodeGenerator &generator) {
  gen::Expr output;
  auto tn = useType.typeName != "" ? useType.typeName : type.typeName;
  if (tn == "Self") {
    if (scopeName != "global")
      tn = scopeName;
    else if (generator.scope() != nullptr)
      tn = generator.scope()->Ident;
  }
  if (this->returnPayloadLoan)
    tn = "&" + tn;
  output.type = this->optional ? "option<" + tn + ">"
                : this->error  ? "result<" + tn + ">"
                               : tn;
  if (this->isAsync)
    output.type = "task<" + output.type + ">";
  output.size = this->isAsync || this->optional || this->error
                    ? asmc::QWord
                    : this->type.size;
  output.access = generator.registers()["%rax"]->get(output.size);
  // Classify the completed return type, not a wrapper's payload. Options,
  // results, and tasks are returned as pointers even when they contain floats.
  if (output.type == "float") {
    output.access = generator.registers()["%xmm0"]->get(output.size);
    output.op = asmc::Float;
  }
  output.owned = output.type != "void" && !this->returnLowOwnership;
  output.transferable = output.owned;
  output.requiresImmutableBinding = this->returnImmutable;
  if (this->returnImmutable)
    output.immutableBindingSource = this->ident.ident;
  return output;
};
} // namespace ast
