#ifndef GEN
#define GEN

#include <array>
#include <filesystem>
#include <functional>
#include <set>
#include <tuple>
#include <unordered_map>
#include <vector>

#include "ASM.hpp"
#include "CodeGenerator/Expr.hpp"
#include "CodeGenerator/IntTypes.hpp"
#include "CodeGenerator/Types.hpp"
#include "HashMap.hpp"
#include "LinkedList.hpp"
#include "LinkedListS.hpp"
#include "Parser/AST.hpp"
#include "Parser/AST/Statements/Match.hpp"
#include "Parser/Parser.hpp"
namespace gen {

class CodeGenerator {
public:
  struct StackCleanup {
    int objectOffset = 0;
    int nodeOffset = 0;
  };
  using InferredTypeCallback = std::function<void(
      const std::string &, const std::string &, const ast::Type &, int)>;

  // One generic instantiation whose body is currently being generated.
  // Frames form a stack (nested instantiations nest), and `alert`
  // renders diagnostics against the innermost frame: the template's
  // definition file and source, the source with the real types filled
  // in, and the chain of instantiation sites that led here. Frames are
  // pushed by every path that generates a specialized body — class
  // instantiation, lazy concrete/lifecycle method emission, and
  // generic function specialization.
  struct InstantiationFrame {
    std::string description; // template `Name` with types `A, B`
    std::string definitionFile;
    std::string definitionSource;
    std::unordered_map<std::string, std::string> genericMap;
    // Fallback line in the definition file for alerts raised before
    // any statement line is current (e.g. during class layout).
    int definitionLine = 0;
    std::string siteFile;
    int siteLine = 0;
    std::string siteSource;
  };

  struct EnvState {
    links::LinkedList<Symbol> SymbolTable;
    links::LinkedList<Symbol> GlobalSymbolTable;
    links::SLinkedList<ast::Function, std::string> nameTable;
    links::SLinkedList<ast::Function, std::string> genericFunctions;
    std::unordered_map<std::string, ast::Class *> genericTypes;
    HashMap<ast::Statement *> includedMemo;
    HashMap<ast::Statement *> includedClasses;
    HashMap<std::string> nameSpaceTable;
    std::set<std::string> activeImports;
    std::set<std::string> completedClassImports;
    std::unordered_map<std::string, std::string> genericTypeConversions;
    std::set<std::string> generatedFunctionNames;
    std::set<std::string> generatedLazyConcreteMethodNames;
    links::SLinkedList<gen::Type *, std::string> typeList;
    links::SLinkedList<ast::Type, std::string> TypeList;
    std::unordered_map<std::string, ast::Transform> transforms;
    gen::Class *scope;
    ast::Type returnType;
    bool inFunction;
    bool globalScope;
    std::string lambdaReturns;
    asmc::Size lambdaSize;
    int tempCount;
    ast::Function *currentFunction;
    ast::Match *matchScope;
  };

  CodeGenerator(std::string moduleId, parse::Parser &parser,
                const std::string &source = "", const std::string &cwd = "",
                const std::string &diagnosticFile = "");
  ~CodeGenerator();
  CodeGenerator(CodeGenerator &&) noexcept;
  CodeGenerator &operator=(CodeGenerator &&) noexcept;
  CodeGenerator(const CodeGenerator &) = delete;
  CodeGenerator &operator=(const CodeGenerator &) = delete;

  Type **getType(std::string ident, asmc::File &OutputFile);
  // Finds a generated type by its bare (unqualified) class name when
  // exactly one registered type carries that bare name; nullptr when
  // there is no match or the bare name is ambiguous. Used for
  // expression positions (static/enum access) where variables are
  // resolved first and a still-bare class name reaches code generation.
  Type **findTypeByBareName(const std::string &bareName);
  // Resolve a type name that may be spelled bare or semi-qualified
  // (wrapper spellings such as "option<mod$Value>" produced by
  // toExpr, Lowerer-composed names) to its registered entry, or
  // nullptr when it does not denote a registered class -- unlike
  // getType this never raises the not-found alert, so it is safe for
  // speculative lookups (cleanup registration, accessor checks).
  Type **findType(const std::string &typeName, asmc::File &file);
  asmc::File GenArgs(ast::Statement *STMT, asmc::File &OutputFile,
                     const ast::Function &func, int &index);
  ast::Function GenCall(ast::Call *call, asmc::File &OutputFile);
  Expr GenExpr(ast::Expr *expr, asmc::File &OutputFile,
               asmc::Size size = asmc::AUTO, std::string typeHint = "",
               bool preferLocalReturn = false);
  std::string InferExprType(ast::Expr *expr);
  gen::Expr prepareCompound(ast::Compound compound, asmc::File &OutputFile,
                            bool isDiv = false);
  gen::Expr genArithmetic(asmc::ArithInst *, ast::Compound compound,
                          asmc::File &OutputFile);
  // Generate an explicit conversion (`expr as Type` / `as wrap`):
  // the checked, wrapping, and dereference forms of design section
  // 4. Implemented in GenCast.cpp.
  gen::Expr genExplicitCast(ast::ExplicitCast *cast, asmc::File &OutputFile);
  // Emit the instructions that widen the integer value held in the
  // named register from the source type's width to the destination
  // type's width, preserving the value: sign-extend a signed source,
  // zero-extend an unsigned one. The bits above the source width are
  // not assumed to hold anything. Same-width and narrower destinations
  // emit nothing; narrowing is never emitted implicitly.
  void emitIntegerExtension(asmc::File &OutputFile, const std::string &reg,
                            const utils::IntTypeInfo &src,
                            const utils::IntTypeInfo &dst);
  asmc::File memMove(std::string from, std::string to, int bytes);
  asmc::File setOffset(std::string to, int offset, std::string from,
                       asmc::Size size, asmc::OpType op = asmc::Hard);
  ast::Expr *imply(ast::Expr *expr, std::string typeName, bool panic = true);
  bool canAssign(ast::Type type, std::string typeName, std::string fmt,
                 bool strict = false, bool panic = true);

  void pushEnv();
  void popEnv();

  std::tuple<std::string, gen::Symbol, bool, asmc::File, gen::Symbol *>
  resolveSymbol(std::string ident, links::LinkedList<std::string> modList,
                asmc::File &OutputFile, links::LinkedList<ast::Expr *> indicies,
                bool internal = false);

  asmc::File GenSTMT(ast::Statement *stmt);
  asmc::File ImportsOnly(ast::Statement *stmt, bool emitFunctions = true);
  links::LinkedList<gen::Symbol>
  GenTable(ast::Statement *STMT, links::LinkedList<gen::Symbol> &table);
  bool whenSatisfied(const ast::When &when);
  void alert(std::string message, bool error = true, const char *file = nullptr,
             int line = 0);
  static void enableAlertTrace(bool enable);
  void pushInstantiationFrame(InstantiationFrame frame);
  void popInstantiationFrame();
  const std::vector<InstantiationFrame> &instantiationStack() const;
  // Build the frame for generating a body of the concrete generic
  // class `cls` (its Ident carries the type arguments). The site is
  // the generator's current diagnostic position. `definitionLine` is a
  // fallback line in the definition file (see InstantiationFrame).
  InstantiationFrame makeClassInstantiationFrame(gen::Class *cls,
                                                 int definitionLine = 0);
  // The (file, line, source) of the code currently being generated
  // from: the active source location when there is one, else the
  // innermost instantiation frame's definition file (the line counter
  // walks that file's lines), else the module being compiled.
  std::tuple<std::string, int, std::string> instantiationSite() const;
  gen::Type **instantiateGenericClass(ast::Class *cls,
                                      const std::vector<std::string> &types,
                                      std::string &newName,
                                      asmc::File &OutputFile);
  void ensureGenericLifecycleMethod(gen::Class *cls, asmc::File &OutputFile);
  void ensureGenericMethod(gen::Class *cls, const std::string &methodName,
                           asmc::File &OutputFile);
  asmc::File *deScope(gen::Symbol &sym);
  bool hasError() const;
  void setInferredTypeCallback(InferredTypeCallback callback);
  void reportInferredType(const std::string &identifier, const ast::Type &type,
                          int line) const;

  parse::Parser &parser();
  const parse::Parser &parser() const;
  gen::Class *&scope();
  const gen::Class *scope() const;
  ast::Match *&matchScope();
  const ast::Match *matchScope() const;
  ast::Type &returnType();
  const ast::Type &returnType() const;
  int &scopePop();
  const int &scopePop() const;
  int &mutability();
  const int &mutability() const;
  int &labelCount();
  const int &labelCount() const;
  int &intArgsCounter();
  const int &intArgsCounter() const;
  int &selectReg();
  const int &selectReg() const;
  bool &globalScope();
  const bool &globalScope() const;
  bool &inFunction();
  const bool &inFunction() const;
  bool &returnFlag();
  const bool &returnFlag() const;
  bool &errorFlag();
  const bool &errorFlag() const;
  bool &suppressLazyMethodEmission();
  const bool &suppressLazyMethodEmission() const;
  bool &suppressOwnershipEffects();
  const bool &suppressOwnershipEffects() const;
  bool &emittingLazyConcreteMethod();
  const bool &emittingLazyConcreteMethod() const;
  HashMap<ast::Statement *> &includedMemo();
  HashMap<ast::Statement *> &includedClasses();
  HashMap<std::string> &nameSpaceTable();
  std::set<std::string> &activeImports();
  std::set<std::string> &completedClassImports();
  std::unordered_map<std::string, std::string> &genericTypeConversions();
  std::set<std::string> &generatedFunctionNames();
  const std::set<std::string> &generatedFunctionNames() const;
  std::set<std::string> &generatedLazyConcreteMethodNames();
  const std::set<std::string> &generatedLazyConcreteMethodNames() const;
  asmc::File &deferredMethods();
  const asmc::File &deferredMethods() const;
  std::set<std::string> &generatedClassNames();
  ast::Function *&currentFunction();
  const ast::Function *currentFunction() const;
  std::string &lambdaReturns();
  const std::string &lambdaReturns() const;
  asmc::Size &lambdaSize();
  const asmc::Size &lambdaSize() const;
  links::SLinkedList<gen::Type *, std::string> &typeList();
  const links::SLinkedList<gen::Type *, std::string> &typeList() const;
  std::unordered_map<std::string, ast::Class *> &genericTypes();
  const std::unordered_map<std::string, ast::Class *> &genericTypes() const;
  links::SLinkedList<asmc::Register, std::string> &registers();
  const links::SLinkedList<asmc::Register, std::string> &registers() const;
  links::LinkedList<Symbol> &SymbolTable();
  const links::LinkedList<Symbol> &SymbolTable() const;
  links::LinkedList<Symbol> &GlobalSymbolTable();
  const links::LinkedList<Symbol> &GlobalSymbolTable() const;
  links::SLinkedList<ast::Function, std::string> &nameTable();
  const links::SLinkedList<ast::Function, std::string> &nameTable() const;
  links::SLinkedList<ast::Function, std::string> &genericFunctions();
  const links::SLinkedList<ast::Function, std::string> &
  genericFunctions() const;
  links::SLinkedList<ast::Type, std::string> &TypeList();
  const links::SLinkedList<ast::Type, std::string> &TypeList() const;
  std::unordered_map<std::string, ast::Transform> &transforms();
  const std::unordered_map<std::string, ast::Transform> &transforms() const;
  std::vector<EnvState> &envStack();
  const std::vector<EnvState> &envStack() const;
  std::array<asmc::Register, 6> &intArgs();
  const std::array<asmc::Register, 6> &intArgs() const;
  int &logicalLine();
  const int &logicalLine() const;
  int &tempCount();
  const int &tempCount() const;
  std::filesystem::path &cwd();
  const std::filesystem::path &cwd() const;
  std::string &moduleId();
  const std::string &moduleId() const;
  const std::string &diagnosticFile() const;
  std::string &source();
  const std::string &source() const;
  void pushSourceLocation(const std::optional<ast::SourceLocation> &location);
  void popSourceLocation();
  bool hasGeneratedSourceLocation() const;
  links::LinkedList<std::string> &breakContext();
  const links::LinkedList<std::string> &breakContext() const;
  links::LinkedList<std::string> &continueContext();
  const links::LinkedList<std::string> &continueContext() const;
  bool validateLoanAssignment(gen::Expr expr, const gen::Symbol &sym);
  void beginStackCleanupFrame(bool functionRoot = false);
  std::vector<StackCleanup> endStackCleanupFrame();
  StackCleanup registerStackCleanup(int objectOffset);
  void suppressStackCleanup(int objectOffset);
  asmc::File emitStackCleanupTransfer(const Expr &expr);
  // Move a stack-origin value's bytes into a fresh heap allocation and
  // transfer its stack cleanup record to the allocation, turning the
  // expression into an ordinary owned heap value. The caller must have
  // established that the value's ownership is transferable (the
  // consumable predicate: needsDrop and transferable with a live cleanup
  // record). Emits into `file` and rewrites `expr` in place.
  void heapBox(Expr &expr, asmc::File &file);
  asmc::File emitStackCleanupRegistration(const StackCleanup &cleanup,
                                          const std::string &typeName);
  // True when destroying a value of this type is provably a no-op: the
  // type has no user-defined destructor and every inline-owned field /
  // union payload is itself trivially destructible. Cleanup emission
  // points (deScope, stack-cleanup registration) skip the destructor
  // call for such types. Memoized per type; recursive types and
  // anything unresolved resolve to false (conservative).
  bool isTriviallyDestructible(gen::Class *cls);
  asmc::File emitStackCleanupHeadReset();
  int stackCleanupHeadOffset() const;
  asmc::File emitStackCleanups(bool allFunctionScopes = false);
  void beginLoopCleanup();
  void endLoopCleanup();
  asmc::File emitLoopExitCleanups(int level);
  asmc::File emitFunctionExitCleanups();

private:
  asmc::File emitStackCleanupsAt(int headOffset);
  static bool traceAlert;
  struct Impl;
  std::unique_ptr<Impl> impl;
};

// RAII guard for one InstantiationFrame, in the style of the source
// location scopes used by GenSTMT/GenExpr.
class InstantiationScope {
public:
  InstantiationScope(CodeGenerator &generator,
                     CodeGenerator::InstantiationFrame frame)
      : generator(generator) {
    generator.pushInstantiationFrame(std::move(frame));
  }

  ~InstantiationScope() { generator.popInstantiationFrame(); }

  InstantiationScope(const InstantiationScope &) = delete;
  InstantiationScope &operator=(const InstantiationScope &) = delete;

private:
  CodeGenerator &generator;
};
} // namespace gen

#endif
