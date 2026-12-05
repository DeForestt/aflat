#pragma once
#include "Parser/AST.hpp"
#include "Parser/Parser.hpp"

namespace ast {
/**
 * @class Function
 * @brief Represents a function declaration.
 */
class Function : public Member, public Statement {
public:
  ScopeMod scope = Public;
  bool safe = false; // is this a class method that does not mutate
                     // the class instance?
  Type type;
  Type useType = Type("", asmc::QWord);
  std::string scopeName = "global";
  std::string decorator = "";
  std::string decNSP = "";
  std::vector<std::string> decoratorTemplateTypes;
  bool hidden = false;
  Ident ident;
  Statement *args = nullptr;
  Statement *statement = nullptr;
  Op op = None;
  int req = 0;
  std::vector<int> optConvertionIndices; // indices of optional arguments that
                                         // need to be converted
  std::vector<Type> argTypes;
  std::vector<std::string> genericTypes;
  // The file (and its source text) this function was defined in, when
  // known. Import stamps it for functions coming from another module;
  // used to report diagnostics raised while generating a generic
  // specialization against the definition rather than the caller.
  std::string definitionFile = "";
  std::string definitionSource = "";
  links::LinkedList<Expr *> decoratorArgs;
  bool wasGeneric = false;
  std::vector<bool> mutability;
  std::vector<bool> readOnly; // if the argument is read only
  bool isLambda = false;
  bool isAsync = false;
  bool isAsyncBody = false;
  bool sinksReceiver = false;
  int asyncStateCounter = 0;
  int nextAsyncState() { return ++asyncStateCounter; }
  std::string asyncStateLabel(int state) const {
    return "__af_async_state_" +
           (scopeName == "global" ? "" : scopeName + "_") + ident.ident + "_" +
           std::to_string(state);
  }
  std::string asyncStartLabel() const {
    return "__af_async_start_" +
           (scopeName == "global" ? "" : scopeName + "_") + ident.ident;
  }
  bool flex = false;
  bool mask = false;
  bool has_return = false;
  bool optional = false;
  bool error = false; // if the function can return an error
  bool autoType = false;
  bool globalLocked = false;    // if the function is locked to the global scope
  bool returnImmutable = false; // if callers must bind return to immutable sym
  bool returnLowOwnership = false; // if the return value does not yield owner
  // `-> local T` uses caller-provided stack storage instead of the normal
  // pointer return ABI.
  bool returnsLocal = false;
  int localReturnDestinationOffset = 0;
  // `-> &T?` / `-> &T!`: the wrapper is owned, but its T payload is a loan.
  bool returnPayloadLoan = false;
  int overloadIndex = 0;

  Function() = default;
  Function(const string &ident, const ScopeMod &scope, const Type &type,
           const Op op, const std::string &scopeName,
           links::LinkedList<lex::Token *> &tokens, parse::Parser &parser,
           bool optional, bool safe = false, bool sinksReceiver = false);
  Function(const ScopeMod &scope, links::LinkedList<lex::Token *> &tokens,
           std::vector<std::string> genericTypes, parse::Parser &parser,
           bool safe = false, bool isAsync = false, bool sinksReceiver = false);
  Function(const Function &Other, bool locked, bool copyBody = true)
      : scope(Other.scope), type(Other.type), op(Other.op),
        scopeName(Other.scopeName), ident(Other.ident), args(nullptr),
        statement(nullptr), decorator(Other.decorator), decNSP(Other.decNSP),
        decoratorTemplateTypes(Other.decoratorTemplateTypes),
        decoratorArgs(Other.decoratorArgs), argTypes(Other.argTypes),
        req(Other.req), optConvertionIndices(Other.optConvertionIndices),
        mutability(Other.mutability), isLambda(Other.isLambda),
        mask(Other.mask), has_return(Other.has_return),
        optional(Other.optional), useType(Other.useType),
        genericTypes(Other.genericTypes), definitionFile(Other.definitionFile),
        definitionSource(Other.definitionSource), autoType(Other.autoType),
        globalLocked(Other.globalLocked), safe(Other.safe),
        isAsync(Other.isAsync), isAsyncBody(Other.isAsyncBody),
        sinksReceiver(Other.sinksReceiver),
        asyncStateCounter(Other.asyncStateCounter), readOnly(Other.readOnly),
        returnImmutable(Other.returnImmutable),
        returnLowOwnership(Other.returnLowOwnership),
        returnsLocal(Other.returnsLocal),
        localReturnDestinationOffset(Other.localReturnDestinationOffset),
        returnPayloadLoan(Other.returnPayloadLoan), error(Other.error) {
    this->logicalLine = Other.logicalLine;
    this->locked = locked;
    this->hidden = Other.hidden;
    this->when = Other.when;
    // Specializations clone their AST so deepCopy resets parser-only coverage
    // points. Declaration shells deliberately omit the implementation body.
    this->args = deepCopy(Other.args);
    this->statement = copyBody ? deepCopy(Other.statement) : nullptr;
    if (copyBody && this->statement == nullptr && Other.statement != nullptr &&
        typeid(*Other.statement) == typeid(Statement)) {
      // An empty body parses to a bare Statement node, which deepCopy does
      // not reconstruct. Copy it verbatim so the clone is not mistaken for
      // a declaration shell (statement == nullptr) downstream -- that
      // confusion dropped empty-bodied methods of generic classes at
      // instantiation time (no body was ever emitted for them).
      this->statement = new Statement(*Other.statement);
    }
  }
  gen::GenerationResult const generate(gen::CodeGenerator &generator) override;
  gen::Expr toExpr(gen::CodeGenerator &generator);

private:
  void parseFunctionBody(links::LinkedList<lex::Token *> &tokens,
                         parse::Parser &parser);
};

void resetSharedGenericFunctionEmissions();
}; // namespace ast
