#ifndef PARSE
#define PARSE

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "LinkedList.hpp"
#include "LinkedListS.hpp"
#include "Parser/AST.hpp"
#include "Parser/AST/Statements.hpp"
#include "Scanner.hpp"

namespace parse {

// The byte width of every primitive type. Fixed-width types are
// constant; the target-sized types (adr, isize, usize) take their width
// from the compilation target (gen::currentTarget()).
std::unordered_map<std::string, int> buildPrimitiveTypes();
static std::unordered_map<std::string, int> PRIMITIVE_TYPES =
    buildPrimitiveTypes();

struct Annotation {
  std::string name;
  std::vector<std::string> args;
  std::unordered_map<std::string, std::string> namedArgs;
};

class Parser {
public:
  Parser(int mutability = 0);
  ~Parser();
  Parser(Parser &&) noexcept;
  Parser &operator=(Parser &&) noexcept;
  Parser(const Parser &) = delete;
  Parser &operator=(const Parser &) = delete;

  ast::Statement *parseStmt(links::LinkedList<lex::Token *> &tokens,
                            bool singleStmt = false);
  ast::Expr *parseExpr(links::LinkedList<lex::Token *> &tokens);
  bool consumeDoubleAmpersandIfPresent(links::LinkedList<lex::Token *> &tokens,
                                       const std::string &context = "");
  void requireDoubleAmpersand(links::LinkedList<lex::Token *> &tokens,
                              const std::string &context = "");

  ast::Statement *parseArgs(links::LinkedList<lex::Token *> &tokens,
                            char delimn, char close,
                            std::vector<ast::Type> &types, int &requiered,
                            std::vector<bool> &mutability,
                            std::vector<int> &optConvertionIndices,
                            std::vector<bool> &readOnly, bool forEach);

  ast::Statement *parseArgs(links::LinkedList<lex::Token *> &tokens,
                            char delimn, char close,
                            std::vector<ast::Type> &types, int &requiered,
                            std::vector<bool> &mutability,
                            std::vector<int> &optConvertionIndices,
                            std::vector<bool> &readOnly);
  void addType(std::string name, asmc::OpType opType, asmc::Size size,
               bool unique = false);
  void addType(std::string name, asmc::OpType opType, asmc::Size size,
               bool isGeneric, bool unique = false);
  ast::Type parseFPointerType(links::LinkedList<lex::Token *> &tokens,
                              const std::string typeName);
  ast::ConditionalExpr *parseCondition(links::LinkedList<lex::Token *> &tokens);
  std::vector<std::string>
  parseTemplateTypeList(links::LinkedList<lex::Token *> &tokens, int lineCount);
  ast::When parseWhenClause(links::LinkedList<lex::Token *> &tokens,
                            int lineCount);
  links::LinkedList<ast::Expr *>
  parseCallArgsList(links::LinkedList<lex::Token *> &tokens);

  links::SLinkedList<ast::Type, std::string> &getTypeList();
  const links::SLinkedList<ast::Type, std::string> &getTypeList() const;

  // Class namespacing: the identity of the file this parser is parsing.
  // moduleId is the readable canonical module ("Collections/Vector",
  // "src/keys/mod"); fileDir is the directory import paths resolve
  // against. Set by whoever creates the parser for a concrete file.
  void setModuleInfo(const std::string &moduleId, const std::string &fileDir);
  const std::string &moduleId() const;
  const std::string &fileDir() const;

  // Set by parseStmt from the declaration keyword token: true while
  // the class/union/enum being constructed came from a preprocessor
  // include (a stdlib head file), so every file sees the same prelude
  // declarations. declarationModuleId() gives such declarations the
  // shared "prelude" module instead of the including file's module --
  // spliced declarations must have one identity in every compilation.
  bool currentDeclGenerated = false;
  std::string declarationModuleId() const;

  // Record that the class `bareName`, defined in module `readableModule`
  // with qualified identity `qualified`, is visible in this file under
  // the written key `writtenKey` -- the bare name itself, or
  // "alias.Name" when the import was namespaced with `under`.
  void addClassBinding(const std::string &writtenKey,
                       const std::string &bareName,
                       const std::string &qualified,
                       const std::string &readableModule);
  // Whether `name` was used as an `under` alias for a class import in
  // this file (so `name.Class` may appear in type positions).
  bool isImportAlias(const std::string &name) const;

  // When `first` is an import alias and the tokens ahead are '.' + an
  // identifier, consume them and return "alias.Name"; else return first.
  // Used by statement constructors that read a type name directly.
  std::string extendDottedTypeName(links::LinkedList<lex::Token *> &tokens,
                                   const std::string &first);

  // Resolve a written type name -- bare, "alias.Name", or a composite
  // "Base<Arg, ...>" -- to the qualified identity it names in this
  // file. Names that do not denote a class visible here (primitives,
  // forward references, already-qualified names) are returned
  // unchanged. A bare name that two visible modules both define throws
  // err::Exception: ambiguity is reported where the name is used, never
  // guessed at.
  std::string resolveWrittenType(const std::string &written, int line);

  // Throw the ambiguity error if `name` is a bare class name that two
  // visible modules define. For type positions that resolve eagerly
  // at parse time (declaration funnels, argument lists, casts, `new`),
  // where the resolution walk never sees the written name.
  void checkBareTypeUse(const std::string &name, int line);

  // Post-parse pass over a whole file's AST: rewrite every written type
  // name to its qualified identity (see resolveWrittenType).
  void resolveFileTypes(ast::Statement *root);
  ast::Statement &getOutput();
  const ast::Statement &getOutput() const;
  int getMutability() const;
  void setMutability(int value);
  void pushAsyncContext(bool isAsync);
  void popAsyncContext();
  bool inAsyncContext() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl;
};
}; // namespace parse

#endif
