#include "Parser/Parser.hpp"

#include <algorithm>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <unordered_set>
#include <utility>

#include "CodeGenerator/TargetInfo.hpp"
#include "CodeGenerator/Utils.hpp"
#include "Exceptions.hpp"
#include "Parser/AST.hpp"
#include "Parser/AST/Expressions/Bubble.hpp"
#include "Parser/AST/Expressions/List.hpp"
#include "Parser/AST/Statements/Match.hpp"
#include "Scanner.hpp"

ast::Expr *prioritizeExpr(ast::Expr *expr);

namespace parse {
namespace {

std::string escapeStringLiteral(const std::string &value) {
  std::string result = "\"";
  for (char c : value) {
    if (c == '"' || c == '\\') {
      result += '\\';
    }
    result += c;
  }
  result += '"';
  return result;
}

std::string tokenToSource(const lex::Token *token) {
  if (auto *ident = dynamic_cast<const lex::LObj *>(token))
    return ident->meta;
  if (auto *symbol = dynamic_cast<const lex::Symbol *>(token))
    return symbol->meta;
  if (auto *op = dynamic_cast<const lex::OpSym *>(token))
    return std::string(1, op->Sym);
  if (auto *integer = dynamic_cast<const lex::INT *>(token))
    return integer->value;
  if (auto *longLit = dynamic_cast<const lex::Long *>(token))
    return longLit->value;
  if (auto *floatLit = dynamic_cast<const lex::FloatLit *>(token))
    return floatLit->value;
  if (auto *stringLit = dynamic_cast<const lex::StringObj *>(token))
    return escapeStringLiteral(stringLit->value);
  if (auto *fstringLit = dynamic_cast<const lex::FStringObj *>(token))
    return "f" + escapeStringLiteral(fstringLit->value);
  if (auto *charLit = dynamic_cast<const lex::CharObj *>(token))
    return "'" + std::string(1, charLit->value) + "'";
  if (dynamic_cast<const lex::Ref *>(token))
    return "$";
  return "";
}

std::string parseAnnotationValue(links::LinkedList<lex::Token *> &tokens,
                                 int lineCount) {
  std::string value;
  int nestedParens = 0;
  int nestedBrackets = 0;
  int nestedBraces = 0;

  while (tokens.peek() != nullptr) {
    auto *op = dynamic_cast<lex::OpSym *>(tokens.peek());
    if (op != nullptr) {
      if (nestedParens == 0 && nestedBrackets == 0 && nestedBraces == 0 &&
          (op->Sym == ',' || op->Sym == ')')) {
        break;
      }

      if (op->Sym == '(')
        ++nestedParens;
      else if (op->Sym == ')' && nestedParens > 0)
        --nestedParens;
      else if (op->Sym == '[')
        ++nestedBrackets;
      else if (op->Sym == ']' && nestedBrackets > 0)
        --nestedBrackets;
      else if (op->Sym == '{')
        ++nestedBraces;
      else if (op->Sym == '}' && nestedBraces > 0)
        --nestedBraces;
    }

    value += tokenToSource(tokens.pop());
  }

  if (value.empty()) {
    throw err::Exception("Expected annotation argument value on line " +
                         std::to_string(lineCount));
  }

  return value;
}

} // namespace

struct Parser::Impl {
  Impl(Parser &parser, int mutability);

  void addType(std::string name, asmc::OpType opType, asmc::Size size,
               bool unique = false);
  void addType(std::string name, asmc::OpType opType, asmc::Size size,
               bool isGeneric, bool unique = false);
  ast::Statement *parseStmt(links::LinkedList<lex::Token *> &tokens,
                            bool singleStmt = false);
  links::LinkedList<ast::Expr *>
  parseCallArgsList(links::LinkedList<lex::Token *> &tokens);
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
  ast::Type parseFPointerType(links::LinkedList<lex::Token *> &tokens,
                              const std::string typeName);
  bool consumeAngleClose(links::LinkedList<lex::Token *> &tokens);
  std::string resolveTaskWrapper(links::LinkedList<lex::Token *> &tokens,
                                 const std::string &baseName);
  std::string parseNestedTypeName(links::LinkedList<lex::Token *> &tokens,
                                  int lineCount);
  ast::Type parseDeclaredType(links::LinkedList<lex::Token *> &tokens,
                              const std::string &baseName, int lineCount);
  ast::ConditionalExpr *parseCondition(links::LinkedList<lex::Token *> &tokens);
  std::vector<std::string>
  parseTemplateTypeList(links::LinkedList<lex::Token *> &tokens, int lineCount);
  ast::When parseWhenClause(links::LinkedList<lex::Token *> &tokens,
                            int lineCount);
  ast::Expr *parseExpr(links::LinkedList<lex::Token *> &tokens);

  ast::Statement Output;
  links::SLinkedList<ast::Type, std::string> typeList;
  int mutability;
  std::vector<bool> asyncContexts;
  Parser &parser;

  // Class namespacing state for the file being parsed.
  std::string moduleId;
  std::string fileDir;
  struct ClassBinding {
    std::string qualified;
    std::string readableModule;
  };
  std::unordered_map<std::string, std::vector<ClassBinding>> bareBindings;
  std::unordered_map<std::string, ClassBinding> aliasBindings;
  std::unordered_set<std::string> importAliases;
  std::string resolveWrittenType(const std::string &written, int line);
  void checkBareTypeUse(const std::string &name, int line);
  // When `first` is an import alias and the tokens ahead are '.' + an
  // identifier, consume them and return "alias.Name"; else return first.
  std::string extendDottedName(links::LinkedList<lex::Token *> &tokens,
                               const std::string &first);
};

} // namespace parse

std::unordered_map<std::string, int> parse::buildPrimitiveTypes() {
  const int pointerWidth = gen::currentTarget().pointerWidthBytes;
  return {{"int", 4},
          {"short", 2},
          {"char", 1},
          {"long", 8},
          {"adr", pointerWidth},
          {"byte", 1},
          {"float", 4},
          {"bool", 1},
          {"generic", 8},
          {"number", 8},
          {"i8", 1},
          {"i16", 2},
          {"i32", 4},
          {"i64", 8},
          {"isize", pointerWidth},
          {"u8", 1},
          {"u16", 2},
          {"u32", 4},
          {"u64", 8},
          {"usize", pointerWidth}};
}

parse::Parser::Impl::Impl(Parser &parser, int mutability) : parser(parser) {
  this->typeList.foo = ast::Type::compare;
  this->mutability = mutability;

  // The target-sized types (adr, isize, usize) register at the target's
  // pointer width; every other primitive has a fixed width.
  const asmc::Size pointerSize =
      gen::utils::toSize(gen::currentTarget().pointerWidthBytes);

  this->addType("int", asmc::Hard, asmc::DWord);
  this->addType("short", asmc::Hard, asmc::Word);
  this->addType("char", asmc::Hard, asmc::Byte);
  this->addType("long", asmc::Hard, asmc::QWord);
  this->addType("adr", asmc::Hard, pointerSize);
  this->addType("byte", asmc::Hard, asmc::Byte);
  // Explicitly sized integer types. The sized names are canonical; the
  // legacy names above are aliases of the matching sized type (char is
  // i8, byte is u8, short is i16, int is i32, long is i64, adr is usize).
  this->addType("i8", asmc::Hard, asmc::Byte);
  this->addType("i16", asmc::Hard, asmc::Word);
  this->addType("i32", asmc::Hard, asmc::DWord);
  this->addType("i64", asmc::Hard, asmc::QWord);
  this->addType("u8", asmc::Hard, asmc::Byte);
  this->addType("u16", asmc::Hard, asmc::Word);
  this->addType("u32", asmc::Hard, asmc::DWord);
  this->addType("u64", asmc::Hard, asmc::QWord);
  this->addType("isize", asmc::Hard, pointerSize);
  this->addType("usize", asmc::Hard, pointerSize);
  this->addType("float", asmc::Float, asmc::DWord);
  this->addType("bool", asmc::Hard, asmc::Byte);
  this->addType("generic", asmc::Hard, asmc::QWord, true, false);
  this->addType("void", asmc::Hard, asmc::QWord);
  this->addType("any", asmc::Hard, asmc::QWord, true, false);
  this->addType("object", asmc::Hard, asmc::QWord, true, false);
  this->addType("Self", asmc::Hard, asmc::QWord);
  // create a dummy type for let
  this->addType("let", asmc::Hard, asmc::QWord, true, false);
  // create a dummy type for typeOf
  this->addType("typeOf", asmc::Hard, asmc::QWord, true, false);
}

void parse::Parser::Impl::addType(std::string name, asmc::OpType opType,
                                  asmc::Size size, bool unique) {
  ast::Type type;
  type.typeName = name;
  type.opType = opType;
  type.size = size;
  type.uniqueType = unique;

  this->typeList << type;
}

void parse::Parser::Impl::addType(std::string name, asmc::OpType opType,
                                  asmc::Size size, bool isGeneric,
                                  bool unique) {
  ast::Type type = ast::Type(name, size);
  type.opType = opType;
  type.isGeneric = isGeneric;
  type.uniqueType = unique;

  this->typeList << type;
}

namespace {

// Names that never denote a user class: the parser's dummy types and
// internal encodings. Written type names in this set (or in
// PRIMITIVE_TYPES) pass through resolution untouched.
bool isReservedTypeName(const std::string &name) {
  static const std::unordered_set<std::string> reserved = {
      "void",   "any",  "let",      "typeOf", "generic",
      "object", "Self", "NULLTYPE", "struct", "--std--flex--function"};
  return reserved.count(name) != 0;
}

std::string trimTypeName(const std::string &name) {
  const auto first = name.find_first_not_of(" \t");
  if (first == std::string::npos)
    return "";
  const auto last = name.find_last_not_of(" \t");
  return name.substr(first, last - first + 1);
}

// Split a composite type argument list at top-level commas, respecting
// nested <> template brackets.
std::vector<std::string> splitTemplateArgs(const std::string &inner) {
  std::vector<std::string> args;
  int depth = 0;
  std::string current;
  for (char c : inner) {
    if (c == '<')
      ++depth;
    else if (c == '>')
      --depth;
    if (c == ',' && depth == 0) {
      args.push_back(current);
      current.clear();
    } else {
      current += c;
    }
  }
  if (!trimTypeName(current).empty() || !args.empty())
    args.push_back(current);
  return args;
}

} // namespace

std::string parse::Parser::Impl::resolveWrittenType(const std::string &written,
                                                    int line) {
  const std::string name = trimTypeName(written);
  if (name.empty())
    return written;
  if (name.rfind("--std--", 0) == 0)
    return written;
  if (!name.empty() && (name.front() == '&' || name.front() == '~')) {
    return name.substr(0, 1) + resolveWrittenType(name.substr(1), line);
  }
  const auto lt = name.find('<');
  if (lt != std::string::npos) {
    // Find the '>' that matches this '<', not the last '>' in the
    // string: a flex (function-type) encoding carries a suffix after a
    // templated component -- `task<int>~int~` is the flex type whose
    // return type is task<int>, and `int~vector<int>~` has a templated
    // argument -- and dropping everything past the final '>' mangles
    // the name into one no type is registered under.
    size_t gt = std::string::npos;
    int depth = 0;
    for (size_t i = lt; i < name.size(); ++i) {
      if (name[i] == '<')
        ++depth;
      else if (name[i] == '>' && --depth == 0) {
        gt = i;
        break;
      }
    }
    if (gt == std::string::npos || gt <= lt)
      return written;
    const std::string base = resolveWrittenType(name.substr(0, lt), line);
    const auto args = splitTemplateArgs(name.substr(lt + 1, gt - lt - 1));
    std::string out = base + "<";
    for (size_t i = 0; i < args.size(); ++i) {
      if (i > 0)
        out += ",";
      out += resolveWrittenType(args[i], line);
    }
    out += ">";
    if (gt + 1 < name.size())
      out += resolveWrittenType(name.substr(gt + 1), line);
    return out;
  }
  if (name.find('$') != std::string::npos)
    return name; // already a qualified identity
  if (isReservedTypeName(name) ||
      parse::PRIMITIVE_TYPES.find(name) != parse::PRIMITIVE_TYPES.end())
    return name;
  if (name.find('.') != std::string::npos) {
    auto it = this->aliasBindings.find(name);
    if (it != this->aliasBindings.end())
      return it->second.qualified;
    return name;
  }
  auto it = this->bareBindings.find(name);
  if (it == this->bareBindings.end() || it->second.empty())
    return name;
  const std::string &qualified = it->second.front().qualified;
  for (const auto &binding : it->second) {
    if (binding.qualified != qualified) {
      throw err::Exception(
          "Line: " + std::to_string(line) + " Type " + name +
          " is ambiguous: it is defined in both " +
          it->second.front().readableModule + " and " + binding.readableModule +
          ". Namespace one of the imports with `under` to disambiguate.");
    }
  }
  return qualified;
}

void parse::Parser::Impl::checkBareTypeUse(const std::string &name, int line) {
  // Type positions that copy a type-list entry at parse time resolve
  // eagerly, before the resolution walk can see the name; the lazy
  // ambiguity rule still applies at those uses. Names that are not
  // bare class names (variables, keywords, primitives, dotted or
  // qualified spellings) are not class uses and pass silently.
  if (name.empty() || name.find_first_of(".<$") != std::string::npos)
    return;
  auto it = this->bareBindings.find(name);
  if (it == this->bareBindings.end() || it->second.size() < 2)
    return;
  const std::string &qualified = it->second.front().qualified;
  for (const auto &binding : it->second) {
    if (binding.qualified != qualified) {
      throw err::Exception(
          "Line: " + std::to_string(line) + " Type " + name +
          " is ambiguous: it is defined in both " +
          it->second.front().readableModule + " and " + binding.readableModule +
          ". Namespace one of the imports with `under` to disambiguate.");
    }
  }
}

std::string
parse::Parser::Impl::extendDottedName(links::LinkedList<lex::Token *> &tokens,
                                      const std::string &first) {
  if (this->importAliases.count(first) == 0 || tokens.count < 2)
    return first;
  auto *dot = dynamic_cast<lex::OpSym *>(tokens.get(0));
  auto *member = dynamic_cast<lex::LObj *>(tokens.get(1));
  if (dot == nullptr || dot->Sym != '.' || member == nullptr)
    return first;
  tokens.pop();
  tokens.pop();
  return first + "." + member->meta;
}

int getOpPriority(ast::Op op) {
  switch (op) {
  case ast::AndBit:
  case ast::OrBit:
  case ast::Great:
  case ast::Less:
    return 1;
  case ast::CompEqu:
  case ast::NotEqu:
  case ast::LessCmp:
  case ast::GreatCmp:
  case ast::Leq:
  case ast::Geq:
    return 2;
  case ast::Plus:
  case ast::Minus:
    return 3;
  case ast::Mul:
  case ast::Div:
    return 4;
  case ast::Mod:
  case ast::Carrot:
    return 5;
  default:
    throw err::Exception("Unknown operator");
  }
};

/*
 * function name: Parser::parseStmt
 * description: Recursive function that parses a statement and returns the AST
 * as a Statement parameters: LinkedList<Token> &tokens - the list of tokens to
 * parse return: AST::Statement - the parsed statement
 */
ast::Statement *
parse::Parser::Impl::parseStmt(links::LinkedList<lex::Token *> &tokens,
                               bool singleStmt) {
  ast::Statement *output = new ast::Statement;
  std::vector<parse::Annotation> annotations;
  std::optional<ast::When> whenClause;

  if (tokens.head == nullptr) {
    return output;
  };

  // annotations
  // @Ident(Argument, Argument)
  auto atSym = dynamic_cast<lex::OpSym *>(tokens.peek());
  while (atSym != nullptr && atSym->Sym == '@') {
    tokens.pop();
    auto annotation = parse::Annotation();
    auto ident = dynamic_cast<lex::LObj *>(tokens.pop());
    if (ident == nullptr)
      throw err::Exception("Expected identifier after @ on line " +
                           std::to_string(atSym->lineCount));
    annotation.name = ident->meta;
    auto openParen = dynamic_cast<lex::OpSym *>(tokens.peek());
    if (!openParen || openParen->Sym != '(') {
      atSym = openParen;
      annotations.push_back(annotation);
      continue;
    }
    tokens.pop();
    while (tokens.peek() != nullptr) {
      auto close = dynamic_cast<lex::OpSym *>(tokens.peek());
      if (close && close->Sym == ')') {
        break;
      }

      auto arg = dynamic_cast<lex::LObj *>(tokens.pop());
      if (arg == nullptr) {
        throw err::Exception("Expected annotation argument on line " +
                             std::to_string(atSym->lineCount));
      }

      auto maybeEquals = dynamic_cast<lex::OpSym *>(tokens.peek());
      if (maybeEquals && maybeEquals->Sym == '=') {
        tokens.pop();
        annotation.namedArgs[arg->meta] =
            parseAnnotationValue(tokens, atSym->lineCount);
      } else {
        annotation.args.push_back(arg->meta);
      }

      auto comma = dynamic_cast<lex::OpSym *>(tokens.peek());
      if (comma && comma->Sym == ',') {
        tokens.pop();
      } else {
        break;
      }
    }
    if (openParen) {
      auto closeParen = dynamic_cast<lex::OpSym *>(tokens.pop());
      if (!closeParen || closeParen->Sym != ')') {
        if (closeParen) {
          throw err::Exception("Expected ')' after annotation on line " +
                               std::to_string(atSym->lineCount) + " got " +
                               closeParen->Sym);
        } else
          throw err::Exception("Expected ')' after annotation on line " +
                               std::to_string(atSym->lineCount));
      }
    }
    annotations.push_back(annotation);
    atSym = dynamic_cast<lex::OpSym *>(tokens.peek());
  }

  // ellipsis statement ...
  auto dot = dynamic_cast<lex::OpSym *>(tokens.peek());
  if (dot && dot->Sym == '.' && tokens.size() >= 3) {
    auto dot2 = dynamic_cast<lex::OpSym *>(tokens.get(1));
    auto dot3 = dynamic_cast<lex::OpSym *>(tokens.get(2));
    if (dot2 && dot2->Sym == '.' && dot3 && dot3->Sym == '.') {
      tokens.pop();
      tokens.pop();
      tokens.pop();
      auto ellipsis = new ast::Ellipsis();
      ellipsis->logicalLine = dot->lineCount;
      output = ellipsis;
    }
  }

  // Pointer stores may target computed addresses. Parse parenthesized targets
  // as expressions instead of sending them through implicit-return parsing.
  auto pointerTargetStart = dynamic_cast<lex::OpSym *>(tokens.peek());
  bool parenthesizedPointerStore = false;
  if (pointerTargetStart != nullptr && pointerTargetStart->Sym == '(') {
    int depth = 0;
    for (int i = 0; i < tokens.size(); ++i) {
      auto *op = dynamic_cast<lex::OpSym *>(tokens.get(i));
      if (op == nullptr)
        continue;
      if (op->Sym == '(')
        ++depth;
      else if (op->Sym == ')' && --depth == 0) {
        auto *equals = i + 1 < tokens.size()
                           ? dynamic_cast<lex::OpSym *>(tokens.get(i + 1))
                           : nullptr;
        auto *colon = i + 2 < tokens.size()
                          ? dynamic_cast<lex::OpSym *>(tokens.get(i + 2))
                          : nullptr;
        parenthesizedPointerStore = equals != nullptr && equals->Sym == '=' &&
                                    colon != nullptr && colon->Sym == ':';
        break;
      }
    }
  }
  if (parenthesizedPointerStore) {
    auto *target = this->parseExpr(tokens);
    auto *equals = dynamic_cast<lex::OpSym *>(tokens.peek());
    if (equals == nullptr || equals->Sym != '=') {
      delete target;
      throw err::Exception(
          "Line: " + std::to_string(pointerTargetStart->lineCount) +
          " expected =: after pointer store target");
    }
    tokens.pop();
    auto *colon = dynamic_cast<lex::OpSym *>(tokens.peek());
    if (colon == nullptr || colon->Sym != ':') {
      delete target;
      throw err::Exception("Line: " + std::to_string(equals->lineCount) +
                           " expected ':' after '=' in pointer store");
    }
    tokens.pop();
    auto *pointerAssign = new ast::PointerAssign();
    pointerAssign->logicalLine = pointerTargetStart->lineCount;
    pointerAssign->target = target;
    pointerAssign->expr = this->parseExpr(tokens);
    output = pointerAssign;
  }

  if (dynamic_cast<ast::PointerAssign *>(output) == nullptr &&
      dynamic_cast<lex::LObj *>(tokens.peek()) != nullptr) {
    auto obj = *dynamic_cast<lex::LObj *>(tokens.peek());
    auto safeType = false;
    auto dynamicType = false;
    auto pedantic = false;
    auto uniqueType = false;
    auto ownershipModifier = std::string();
    auto asyncFunction = false;
    auto sinkFunction = false;
    auto isLoan = false;
    auto scope = ast::Public;
    std::vector<std::string> typeNames;
    tokens.pop();

    bool isMutable = true;
    bool isImmutable = false;
    if (this->mutability == 0)
      isMutable = true;
    else
      isMutable = false;

    // Declaration modifiers can be combined in either order (for example,
    // `export async fn` and `async export fn`).  Consume them together so
    // validation is performed against the declaration itself, rather than an
    // access modifier that happens to follow a semantic modifier.
    static const std::unordered_set<std::string> modifiers = {
        "safe",      "dynamic", "pedantic", "types",   "when",   "unique",
        "shared",    "async",   "sink",     "loan",    "const",  "mutable",
        "immutable", "local",   "public",   "private", "static", "export"};

    bool localField = false;

    if (modifiers.count(obj.meta)) {
      while (modifiers.count(obj.meta)) {
        if (obj.meta == "safe")
          safeType = true;
        else if (obj.meta == "async")
          asyncFunction = true;
        else if (obj.meta == "sink")
          sinkFunction = true;
        else if (obj.meta == "dynamic")
          dynamicType = true;
        else if (obj.meta == "pedantic")
          pedantic = true;
        else if (obj.meta == "unique") {
          if (ownershipModifier == "shared")
            throw err::Exception(
                "Type cannot be both shared and unique on line " +
                std::to_string(obj.lineCount));
          uniqueType = true;
          ownershipModifier = "unique";
        } else if (obj.meta == "shared") {
          if (ownershipModifier == "unique")
            throw err::Exception(
                "Type cannot be both unique and shared on line " +
                std::to_string(obj.lineCount));
          uniqueType = false;
          ownershipModifier = "shared";
        } else if (obj.meta == "loan")
          isLoan = true;
        else if (obj.meta == "types") {
          // types(type1, type2, ...)
          auto OpenParen = dynamic_cast<lex::OpSym *>(tokens.pop());
          if (!OpenParen || OpenParen->Sym != '(') {
            throw err::Exception("Expected '(' after types on line " +
                                 std::to_string(obj.lineCount));
          }
          auto typeIdent = dynamic_cast<lex::LObj *>(tokens.pop());
          if (!typeIdent)
            throw err::Exception("Expected identifier after types on line " +
                                 std::to_string(obj.lineCount));
          typeNames.push_back(typeIdent->meta);
          this->addType(typeIdent->meta, asmc::Hard, asmc::QWord, true, false);
          auto comma = dynamic_cast<lex::OpSym *>(tokens.peek());
          while (comma && comma->Sym == ',') {
            tokens.pop();
            typeIdent = dynamic_cast<lex::LObj *>(tokens.pop());
            if (!typeIdent)
              throw err::Exception("Expected identifier after types on line " +
                                   std::to_string(obj.lineCount));
            this->addType(typeIdent->meta, asmc::Hard, asmc::QWord, true,
                          false);
            typeNames.push_back(typeIdent->meta);
            comma = dynamic_cast<lex::OpSym *>(tokens.peek());
          }
          if (dynamic_cast<lex::OpSym *>(tokens.peek()) == nullptr ||
              dynamic_cast<lex::OpSym *>(tokens.pop())->Sym != ')') {
            throw err::Exception("Expected ')' after types on line " +
                                 std::to_string(obj.lineCount));
          }
        } else if (obj.meta == "when") {
          auto openParen = dynamic_cast<lex::OpSym *>(tokens.pop());
          if (!openParen || openParen->Sym != '(') {
            throw err::Exception("Expected '(' after when on line " +
                                 std::to_string(obj.lineCount));
          }
          whenClause = this->parseWhenClause(tokens, obj.lineCount);
        } else if (obj.meta == "const") {
          isMutable = false;
        } else if (obj.meta == "mutable") {
          isMutable = true;
        } else if (obj.meta == "immutable") {
          isMutable = false;
          isImmutable = true;
        } else if (obj.meta == "local") {
          localField = true;
        } else if (obj.meta == "public") {
          scope = ast::Public;
        } else if (obj.meta == "private") {
          scope = ast::Private;
        } else if (obj.meta == "static") {
          scope = ast::Static;
        } else if (obj.meta == "export") {
          scope = ast::Export;
        }
        if (dynamic_cast<lex::LObj *>(tokens.peek()) != nullptr) {
          obj = *dynamic_cast<lex::LObj *>(tokens.peek());
          tokens.pop();
        } else {
          throw err::Exception("Expected type after modifier on line " +
                               std::to_string(obj.lineCount));
        }
      }

      // check if object.meta is class or function
      static const std::unordered_set<std::string> classFunction = {"class",
                                                                    "fn"};
      if (classFunction.count(obj.meta) == 0 &&
          (dynamicType || pedantic || safeType)) {
        throw err::Exception(
            "safe/dynamic/pedantic can only be used with classes or functions "
            "on line " +
            std::to_string(obj.lineCount) + " got " + obj.meta);
      };
      if (asyncFunction && obj.meta != "fn" && obj.meta != "foreach") {
        throw err::Exception(
            "async can only be used with functions or foreach loops on line " +
            std::to_string(obj.lineCount));
      }
      if (sinkFunction && obj.meta != "fn") {
        throw err::Exception("sink can only be used with functions on line " +
                             std::to_string(obj.lineCount));
      }
    }

    static const std::unordered_set<std::string> ownershipTargets = {
        "class", "union", "struct"};
    if (!ownershipModifier.empty() && ownershipTargets.count(obj.meta) == 0) {
      throw err::Exception("unique/shared can only be used with classes, "
                           "unions or structs on line " +
                           std::to_string(obj.lineCount));
    }
    // Owning is the safe default. Types that intentionally use aliasing or
    // reference counting must opt out with `shared`.
    if (ownershipModifier.empty() && ownershipTargets.count(obj.meta) != 0)
      uniqueType = true;

    if (obj.meta == "const") {
      isMutable = false;
      if (dynamic_cast<lex::LObj *>(tokens.peek()) == nullptr)
        throw err::Exception("Expected statement after public on line " +
                             std::to_string(obj.lineCount));
      obj = *dynamic_cast<lex::LObj *>(tokens.peek());
      tokens.pop();
    } else if (obj.meta == "immutable") {
      isMutable = false;
      isImmutable = true;
      if (dynamic_cast<lex::LObj *>(tokens.peek()) == nullptr)
        throw err::Exception("Expected statement after public on line " +
                             std::to_string(obj.lineCount));
      obj = *dynamic_cast<lex::LObj *>(tokens.peek());
      tokens.pop();
    } else if (obj.meta == "mutable") {
      if (mutability == 2)
        throw err::Exception("Cannot use a mutable variable in safe "
                             "mode, please set config "
                             "mutability to promiscuous or strict");
      isMutable = true;
      if (dynamic_cast<lex::LObj *>(tokens.peek()) == nullptr)
        throw err::Exception("Expected statement after public on line " +
                             std::to_string(obj.lineCount));
      obj = *dynamic_cast<lex::LObj *>(tokens.peek());
      tokens.pop();
    };
    // check if the next token is a scope modifier
    if (obj.meta == "public") {
      // set the scope modifier to public
      scope = ast::Public;
      if (dynamic_cast<lex::LObj *>(tokens.peek()) == nullptr)
        throw err::Exception("Expected statement after public on line " +
                             std::to_string(obj.lineCount));
      obj = *dynamic_cast<lex::LObj *>(tokens.peek());
      tokens.pop();
    } else if (obj.meta == "private") {
      // set the scope modifier to private
      scope = ast::Private;
      if (dynamic_cast<lex::LObj *>(tokens.peek()) == nullptr)
        throw err::Exception("Expected statement after private one line " +
                             std::to_string(obj.lineCount));
      obj = *dynamic_cast<lex::LObj *>(tokens.peek());
      tokens.pop();
    } else if (obj.meta == "static") {
      // set the scope modifier to static
      scope = ast::Static;
      if (dynamic_cast<lex::LObj *>(tokens.peek()) == nullptr)
        throw err::Exception("Expected statement after static on line " +
                             std::to_string(obj.lineCount));
      obj = *dynamic_cast<lex::LObj *>(tokens.peek());
      tokens.pop();
    } else if (obj.meta == "export") {
      // set the scope modifier to static
      scope = ast::Export;
      if (dynamic_cast<lex::LObj *>(tokens.peek()) == nullptr)
        throw err::Exception("Expected statement after static on line " +
                             std::to_string(obj.lineCount));
      obj = *dynamic_cast<lex::LObj *>(tokens.peek());
      tokens.pop();
    }

    // A namespaced class in type position: `db.Table x;` -- when the
    // leading identifier is an import alias, fold the dotted name into
    // obj.meta so every lookup below uses the "alias.Name" key.
    obj.meta = this->extendDottedName(tokens, obj.meta);
    this->checkBareTypeUse(obj.meta, obj.lineCount);
    obj.meta = this->resolveTaskWrapper(tokens, obj.meta);

    // Declare a variable
    static const std::unordered_set<std::string> statementKeywords = {
        "return",   "resolve", "fn",     "match",  "push",      "pull",
        "note",     "if",      "while",  "for",    "foreach",   "struct",
        "class",    "union",   "enum",   "import", "transform", "delete",
        "continue", "break",   "else",   "pause",  "yield",     "await",
        "spawn",    "run",     "cancel", "detach"};

    if (statementKeywords.count(obj.meta) == 0 &&
        typeList[obj.meta] == nullptr &&
        dynamic_cast<lex::LObj *>(tokens.peek()) != nullptr) {
      ast::Type placeholder;
      placeholder.typeName = obj.meta;
      placeholder.opType = asmc::Hard;
      placeholder.size = asmc::QWord;
      this->typeList << placeholder;
    }

    auto memberAccess = dynamic_cast<lex::OpSym *>(tokens.peek());
    if (typeList[obj.meta] != nullptr &&
        !(memberAccess != nullptr && memberAccess->Sym == '.')) {
      auto type = this->parseDeclaredType(tokens, obj.meta, obj.lineCount);
      type.isLoan = isLoan;

      const auto ref = dynamic_cast<lex::Ref *>(tokens.peek());
      bool optional = false;
      if (ref) {
        tokens.pop();
        optional = true;
      }

      std::string requestType = "";
      links::LinkedList<std::string> modList;
      // Handle typeOf
      if (obj.meta == "typeOf") {
        auto OpenParen = dynamic_cast<lex::OpSym *>(tokens.pop());
        if (!OpenParen || OpenParen->Sym != '(') {
          throw err::Exception("Expected '(' after typeOf on line " +
                               std::to_string(obj.lineCount));
        }
        auto ident = dynamic_cast<lex::LObj *>(tokens.pop());
        if (!ident)
          throw err::Exception("Expected identifier after typeOf on line " +
                               std::to_string(obj.lineCount));
        requestType = ident->meta;

        auto dot = dynamic_cast<lex::OpSym *>(tokens.peek());
        while (dot && dot->Sym == '.') {
          tokens.pop();
          auto mod = dynamic_cast<lex::LObj *>(tokens.pop());
          if (!mod)
            throw err::Exception("Expected identifier after typeOf on line " +
                                 std::to_string(obj.lineCount));
          modList << mod->meta;
          dot = dynamic_cast<lex::OpSym *>(tokens.peek());
        }

        auto CloseParen = dynamic_cast<lex::OpSym *>(tokens.pop());
        if (!CloseParen || CloseParen->Sym != ')') {
          throw err::Exception("Expected ')' after typeOf on line " +
                               std::to_string(obj.lineCount));
        }
      }

      const auto refSym = dynamic_cast<lex::OpSym *>(tokens.peek());
      if (refSym && refSym->Sym == '&') {
        type.isReference = true;
        type.refSize = type.size;
        type.size = asmc::QWord;
        tokens.pop();
      }
      // ensures the the current token is an Ident
      if (dynamic_cast<lex::LObj *>(tokens.peek()) != nullptr) {
        const auto ident = *dynamic_cast<lex::LObj *>(tokens.pop());

        auto sym = dynamic_cast<lex::OpSym *>(tokens.peek());
        if (sym && sym->Sym != ';') {
          auto sym = *dynamic_cast<lex::OpSym *>(tokens.peek());
          auto overload = ast::Op::None;
          std::string scopeName = "global";
          if (sym.Sym == '<') {
            tokens.pop();
            auto *next = dynamic_cast<lex::OpSym *>(tokens.peek());
            if (next != nullptr) {
              if (next->Sym == '>') {
                overload = ast::Op::Less;
              } else if (next->Sym == '<') {
                overload = ast::Op::Great;
              } else if (next->Sym == '+') {
                overload = ast::Op::Plus;
              } else if (next->Sym == '-') {
                overload = ast::Op::Minus;
              } else if (next->Sym == '*') {
                overload = ast::Op::Mul;
              } else if (next->Sym == '^') {
                overload = ast::Op::Carrot;
              } else if (next->Sym == '/') {
                overload = ast::Op::Div;
              } else if (next->Sym == '%') {
                overload = ast::Op::Mod;
              } else if (next->Sym == '!') {
                overload = ast::Op::NotEqu;
              } else if (next->Sym == '&') {
                overload = ast::Op::AndBit;
              } else if (next->Sym == '|') {
                overload = ast::Op::OrBit;
              } else if (next->Sym == '=') {
                overload = ast::Op::Equ;
              } else {
                throw err::Exception("Expected and overload operator on line " +
                                     std::to_string(obj.lineCount));
              }
            } else {
              auto nextSym = dynamic_cast<lex::Symbol *>(tokens.peek());
              if (nextSym == nullptr)
                throw err::Exception("Expected and overload operator on line " +
                                     std::to_string(obj.lineCount));
              if (nextSym->meta == "==") {
                overload = ast::Op::CompEqu;
              } else if (nextSym->meta == "!=") {
                overload = ast::Op::NotEqu;
              } else if (nextSym->meta == ">=") {
                overload = ast::Op::Geq;
              } else if (nextSym->meta == "<=") {
                overload = ast::Op::Leq;
              } else if (nextSym->meta == ">") {
                overload = ast::Op::GreatCmp;
              } else if (nextSym->meta == "<") {
                overload = ast::Op::LessCmp;
              } else {
                throw err::Exception("Expected and overload operator on line " +
                                     std::to_string(obj.lineCount));
              }
            }
            tokens.pop();
            next = dynamic_cast<lex::OpSym *>(tokens.pop());
            if (next == nullptr)
              throw err::Exception("Expected a close operator " +
                                   std::to_string(obj.lineCount));
            if (next->Sym != '>')
              throw err::Exception("Expected a close operator  " +
                                   std::to_string(obj.lineCount) + +" got " +
                                   next->Sym);
            if (dynamic_cast<lex::OpSym *>(tokens.peek()) == nullptr)
              throw err::Exception("Expected a symbol on line " +
                                   std::to_string(obj.lineCount));
            sym = *dynamic_cast<lex::OpSym *>(tokens.peek());
          }
          if (sym.Sym == '@') {
            tokens.pop();
            if (dynamic_cast<lex::LObj *>(tokens.peek()) != nullptr) {
              auto scopeObj = *dynamic_cast<lex::LObj *>(tokens.pop());
              scopeName = scopeObj.meta;
            } else
              throw err::Exception(
                  "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
                  "Expected Scope Name");
            if (dynamic_cast<lex::OpSym *>(tokens.peek()) == nullptr)
              throw err::Exception(
                  "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
                  " Can Only Scope a Function");
            sym = *dynamic_cast<lex::OpSym *>(tokens.peek());
            if (sym.Sym != '(')
              throw err::Exception(
                  "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
                  " Can Only Scope a Function");
          }
          // Checking for Parenthesis to see if it is a function
          if (sym.Sym == '(') {
            tokens.pop();
            output = new ast::Function(ident.meta, scope, type, overload,
                                       scopeName, tokens, parser, optional,
                                       safeType, sinkFunction);
            dynamic_cast<ast::Function *>(output)->returnsLocal =
                dynamic_cast<ast::Function *>(output)->returnsLocal ||
                localField;
            output->logicalLine = obj.lineCount;
            output->when = whenClause;
          } else if (sym.Sym == '=') {
            tokens.pop();
            auto decl = new ast::Declare(ident.meta, scope, obj.meta, isMutable,
                                         type, requestType, modList);
            decl->readOnly = isImmutable;
            decl->local = localField;
            output = new ast::DecAssign(decl, isMutable, tokens, parser,
                                        annotations);
            output->logicalLine = obj.lineCount;
          }
        } else {
          auto decl = new ast::Declare(ident.meta, scope, obj.meta, isMutable,
                                       type, requestType, modList);
          decl->readOnly = isImmutable;
          decl->local = localField;
          output = decl;
        }
      } else if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr) {
        auto sym = dynamic_cast<lex::OpSym *>(tokens.peek());
        links::LinkedList<ast::Expr *> indices;
        if (sym->Sym == '[') {
          while (sym != nullptr && sym->Sym == '[') {
            tokens.pop();
            indices.push(this->parseExpr(tokens));
            auto closeBracket = dynamic_cast<lex::OpSym *>(tokens.pop());
            if (closeBracket == nullptr || closeBracket->Sym != ']')
              throw err::Exception("Expected a close bracket on line " +
                                   std::to_string(obj.lineCount));
            sym = dynamic_cast<lex::OpSym *>(tokens.peek());
          }
          auto arr = new ast::DecArr;
          auto ident = dynamic_cast<lex::LObj *>(tokens.pop());
          if (ident == nullptr)
            throw err::Exception("Expected a name on line " +
                                 std::to_string(obj.lineCount));
          arr->ident = ident->meta;
          if (this->typeList[obj.meta] == nullptr)
            throw err::Exception("Line: " + std::to_string(obj.lineCount) +
                                 " Unknown type " + obj.meta);
          arr->type = *this->typeList[obj.meta];
          arr->indices = indices;
          arr->mut = isMutable;
          arr->scope = scope;
          arr->logicalLine = obj.lineCount;
          output = arr;

          // Check for equal sign
          auto eq = dynamic_cast<lex::OpSym *>(tokens.peek());
          if (eq != nullptr && eq->Sym == '=') {
            tokens.pop();
            auto assign = new ast::DecAssignArr;
            assign->declare = arr;
            assign->expr = this->parseExpr(tokens);
            assign->mute = isMutable;
            assign->logicalLine = obj.lineCount;
            output = assign;
          }
        } else if (sym->Sym == '{') {
          tokens.pop();
          output = new ast::Destructure(isMutable, tokens, parser);
        } else
          throw err::Exception(
              "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
              " Expected a symbol or a declaration");
      } else {
        throw err::Exception("Line: " + std::to_string(obj.lineCount) +
                             "Unparsable token found");
      }
    } else if (obj.meta == "return") {
      output = new ast::Return(tokens, parser);
    } else if (obj.meta == "resolve") {
      auto ret = new ast::Return(tokens, parser);
      ret->resolver = true;
      output = ret;
    } else if (obj.meta == "fn") {
      output = new ast::Function(scope, tokens, typeNames, parser, safeType,
                                 asyncFunction, sinkFunction);
      output->when = whenClause;
    } else if (obj.meta == "pause") {
      if (asyncContexts.empty() || !asyncContexts.back()) {
        throw err::Exception(
            "pause may only be used inside an async fn on line " +
            std::to_string(obj.lineCount));
      }
      auto pause = new ast::Pause();
      pause->logicalLine = obj.lineCount;
      pause->expr = this->parseExpr(tokens);
      if (pause->expr == nullptr)
        throw err::Exception("pause requires an expression on line " +
                             std::to_string(obj.lineCount));
      output = pause;
    } else if (obj.meta == "yield") {
      if (asyncContexts.empty() || !asyncContexts.back()) {
        throw err::Exception(
            "yield may only be used inside an async fn on line " +
            std::to_string(obj.lineCount));
      }
      auto yield = new ast::Yield();
      yield->logicalLine = obj.lineCount;
      output = yield;
    } else if (obj.meta == "cancel" || obj.meta == "detach") {
      auto *control = new ast::TaskControl();
      control->logicalLine = obj.lineCount;
      control->kind = obj.meta == "cancel" ? ast::TaskControlKind::Cancel
                                           : ast::TaskControlKind::Detach;
      control->expr = this->parseExpr(tokens);
      output = control;
    } else if (obj.meta == "await" || obj.meta == "spawn" ||
               obj.meta == "run") {
      if (obj.meta == "await" &&
          (asyncContexts.empty() || !asyncContexts.back())) {
        throw err::Exception(
            "await may only be used inside an async fn on line " +
            std::to_string(obj.lineCount));
      }
      if (obj.meta == "run" && !asyncContexts.empty() && asyncContexts.back()) {
        throw err::Exception("run cannot be used inside an async fn; use await "
                             "instead on line " +
                             std::to_string(obj.lineCount));
      }
      auto *keyword = new lex::LObj();
      keyword->meta = obj.meta;
      keyword->lineCount = obj.lineCount;
      keyword->column = obj.column;
      tokens.push(keyword);
      output = this->parseExpr(tokens);
    } else if (obj.meta == "match") {
      output = new ast::Match(tokens, parser);
      output->logicalLine = obj.lineCount;
    } else if (obj.meta == "push") {
      auto push = new ast::Push;
      push->expr = this->parseExpr(tokens);
      push->logicalLine = obj.lineCount;
      output = push;
    } else if (obj.meta == "pull") {
      auto pull = new ast::Pull;
      pull->expr = this->parseExpr(tokens);
      pull->logicalLine = obj.lineCount;
      output = pull;
      if (whenClause)
        output->when = whenClause;
      if (singleStmt)
        return output;
    } else if (obj.meta == "note") {
      auto expr = this->parseExpr(tokens);
      auto str = dynamic_cast<ast::StringLiteral *>(expr);
      if (!str)
        throw err::Exception("Expected string after note on line " +
                             std::to_string(obj.lineCount));
      std::cout << "Parsing: " << str->val << std::endl;
      auto note = new ast::Note(str->val);
      note->logicalLine = obj.lineCount;
      output = note;
    } else if (obj.meta == "if") {
      output = new ast::If(tokens, parser);
    } else if (obj.meta == "while") {
      output = new ast::While(tokens, parser);
    } else if (obj.meta == "for") {
      output = new ast::For(tokens, parser);
    } else if (obj.meta == "foreach") {
      output = new ast::ForEach(tokens, parser, asyncFunction);
    } else if (obj.meta == "struct") {
      output = new ast::Struct(tokens, parser, uniqueType);
    } else if (obj.meta == "class") {
      parser.currentDeclGenerated = obj.generated;
      output = new ast::Class(tokens, parser, safeType, dynamicType, pedantic,
                              uniqueType, annotations, typeNames);
    } else if (obj.meta == "union") {
      parser.currentDeclGenerated = obj.generated;
      output = new ast::Union(tokens, parser, uniqueType, typeNames);
    } else if (obj.meta == "enum") {
      parser.currentDeclGenerated = obj.generated;
      output = new ast::Enum(tokens, parser);
    } else if (obj.meta == "import") {
      output = new ast::Import(tokens, parser);
    } else if (obj.meta == "transform") {
      output = new ast::Transform(tokens);
    } else if (obj.meta == "delete") {
      output = new ast::Delete(tokens, parser);
    } else if (obj.meta == "continue") {
      output = new ast::Continue(tokens);
      output->logicalLine = obj.lineCount;
    } else if (obj.meta == "break") {
      output = new ast::Break(tokens);
      output->logicalLine = obj.lineCount;
    } else if (obj.meta == "else") {
      throw err::Exception(
          "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
          " floating else, may have an extra semicolon before the else");
    } else {
      auto genericTypes = this->parseTemplateTypeList(tokens, obj.lineCount);

      output->when = whenClause;

      if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr) {
        auto sym = *dynamic_cast<lex::OpSym *>(tokens.pop());
        links::LinkedList<std::string> modList;
        while (sym.Sym == '.') {
          if (dynamic_cast<lex::LObj *>(tokens.peek()) != nullptr) {
            auto mod = *dynamic_cast<lex::LObj *>(tokens.pop());
            modList << mod.meta;
          } else
            throw err::Exception("Expected, Ident after dot. on line " +
                                 std::to_string(sym.lineCount));
          if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr) {
            sym = *dynamic_cast<lex::OpSym *>(tokens.pop());
          } else
            throw err::Exception("expected assignment operator got on line " +
                                 std::to_string(sym.lineCount) + " " + sym.Sym);
        }

        links::LinkedList<ast::Expr *> indices;
        if (sym.Sym == '[') {
          indices << this->parseExpr(tokens);
          if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr &&
              dynamic_cast<lex::OpSym *>(tokens.peek())->Sym == ']') {
            tokens.pop();
          } else
            throw err::Exception("Expected ']'");

          while (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr &&
                 dynamic_cast<lex::OpSym *>(tokens.peek())->Sym == '[') {
            tokens.pop();
            indices << this->parseExpr(tokens);
            if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr &&
                dynamic_cast<lex::OpSym *>(tokens.peek())->Sym == ']') {
              tokens.pop();
            } else {
              throw err::Exception(
                  "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
                  " Expected ]");
            }
          }
          if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr) {
            sym = *dynamic_cast<lex::OpSym *>(tokens.pop());
          } else {
            throw err::Exception(
                "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
                " Expected some symbol after array");
          }
        }

        if (sym.Sym == '=') {
          output = new ast::Assign(obj.meta, indices, modList, tokens, parser);
        } else if (sym.Sym == '(') {
          auto call = new ast::Call(obj.meta, this->parseCallArgsList(tokens),
                                    modList, genericTypes);
          call->logicalLine = obj.lineCount;
          if (auto equals = dynamic_cast<lex::OpSym *>(tokens.peek());
              equals != nullptr && equals->Sym == '=') {
            tokens.pop();
            auto *colon = dynamic_cast<lex::OpSym *>(tokens.peek());
            if (colon == nullptr || colon->Sym != ':')
              throw err::Exception(
                  "Line: " + std::to_string(equals->lineCount) +
                  " expected ':' after '=' in pointer store");
            tokens.pop();
            auto *target = new ast::CallExpr();
            target->logicalLine = obj.lineCount;
            target->call = call;
            auto *pointerAssign = new ast::PointerAssign();
            pointerAssign->logicalLine = obj.lineCount;
            pointerAssign->target = target;
            pointerAssign->expr = this->parseExpr(tokens);
            output = pointerAssign;
          } else if (auto dot = dynamic_cast<lex::OpSym *>(tokens.peek());
                     dot != nullptr && dot->Sym == '.') {
            tokens.pop();
            auto callExpr = new ast::CallExpr();
            callExpr->templateTypes = genericTypes;
            callExpr->call = call;
            callExpr->logicalLine = obj.lineCount;
            auto next = this->parseExpr(tokens);
            if (auto compound = dynamic_cast<ast::Compound *>(next)) {
              callExpr->extention = compound->expr1;
              compound->expr1 = callExpr;
              output = prioritizeExpr(compound);
            } else {
              callExpr->extention = next;
              output = callExpr;
            }
          } else {
            output = call;
          }
          output->logicalLine = obj.lineCount;
        } else if (sym.Sym == '+') {
          output = new ast::Inc(obj.meta, tokens);
        } else if (sym.Sym == '-') {
          output = new ast::Dec(obj.meta, tokens);
        } else {
          // lets write everythig back to the tokens...
          auto s = new lex::OpSym();
          s->Sym = sym.Sym;
          s->lineCount = sym.lineCount;
          tokens.push(s);
          for (int i = 0; i < modList.size(); i++) {
            auto s = new lex::LObj();
            s->meta = modList.pop();
            s->lineCount = sym.lineCount;
            tokens.push(s);
          }

          auto name = new lex::LObj();
          name->meta = obj.meta;
          name->lineCount = obj.lineCount;
          tokens.push(name);

          auto ret = new ast::Return();
          ret->implicit = true;
          ret->logicalLine = obj.lineCount;
          ret->expr = this->parseExpr(tokens);
          output = ret;
        }
      } else {
        // also an implicit return
        auto var = new ast::Var;
        var->Ident = obj.meta;
        var->logicalLine = obj.lineCount;
        auto ret = new ast::Return;
        ret->logicalLine = obj.lineCount;
        ret->expr = var;
        auto terminator = dynamic_cast<lex::OpSym *>(tokens.peek());
        ret->implicit = terminator == nullptr || terminator->Sym != ';';
        output = ret;
      }
    }
    // Preserve the statement keyword/type token independently from debug
    // locations derived by individual AST constructors. In particular,
    // foreach and continue otherwise inherit a match label or closing brace.
    output->coverageLine = obj.lineCount;
    if (whenClause)
      output->when = whenClause;
  } else if (dynamic_cast<ast::PointerAssign *>(output) == nullptr &&
             tokens.peek() && tokens.count > 0) {
    auto close_curl = dynamic_cast<lex::OpSym *>(tokens.peek());
    if (!close_curl || (close_curl->Sym != '}' && close_curl->Sym != ';')) {
      auto ret = new ast::Return(tokens, parser);
      ret->implicit = true;
      output = ret;
      if (whenClause)
        output->when = whenClause;
      // if the next token is not a semicolon, add one
      if (tokens.peek()) {
        auto opSym = dynamic_cast<lex::OpSym *>(tokens.peek());
        if (!opSym || opSym->Sym != ';') {
          auto semicolon = new lex::OpSym();
          semicolon->Sym = ';';
          semicolon->lineCount = lex::tokenLine(tokens.peek());
          tokens.push(semicolon);
        }
      }
    }
  }

  if (singleStmt) {
    if (whenClause)
      output->when = whenClause;
    auto call = dynamic_cast<ast::Call *>(output);

    if (!call) {
      if (whenClause)
        output->when = whenClause;
      return output;
    }

    if (tokens.peek()) {
      // implicit return exceptions
      // 1. if the next token is a semicolon, it is internal and should not be
      // an implicit return
      // 2. if the next token is an else, it is internal and should not be an
      // implicit return
      auto OpSym = dynamic_cast<lex::OpSym *>(tokens.peek());
      if (OpSym && OpSym->Sym == ';') {
        if (whenClause)
          output->when = whenClause;
        return output;
      }
      auto els = dynamic_cast<lex::LObj *>(tokens.peek());
      if (els && els->meta == "else") {
        if (whenClause)
          output->when = whenClause;
        return output;
      }
    }
    auto ret = new ast::Return;
    auto callExpr = new ast::CallExpr;
    callExpr->call = call;
    ret->expr = callExpr;
    ret->implicit = true;
    if (whenClause)
      ret->when = whenClause;
    this->Output = *ret;
    return ret;
  }
  if (tokens.head == nullptr) {
    this->Output = *output;
    if (whenClause)
      output->when = whenClause;
    return output;
  } else if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr &&
             tokens.head->next != nullptr) {
    auto obj = *dynamic_cast<lex::OpSym *>(tokens.peek());
    tokens.pop();
    if (obj.Sym == ';') {
      auto s = new ast::Sequence;
      s->Statement1 = output;
      s->Statement2 = parser.parseStmt(tokens, false);
      this->Output = *s;
      // The when clause guards the statement it prefixes, not the whole
      // sequence: attach it to that statement, as every other parse path
      // does. Attaching it to the Sequence would gate all following
      // statements on this statement's predicates.
      if (whenClause)
        output->when = whenClause;
      return s;
    } else if (obj.Sym == '}') {
      this->Output = *output;
      // if the output is a call, we need to return it
      // note that this will only work if you omit the semicolon
      if (dynamic_cast<ast::Call *>(output) != nullptr) {
        auto ret = new ast::Return;
        auto callExpr = new ast::CallExpr;
        callExpr->call = dynamic_cast<ast::Call *>(output);
        ret->expr = callExpr;
        ret->implicit = true;
        if (whenClause)
          ret->when = whenClause;
        return ret;
      }
      // check if the next token is a semicolon if not, treat it like a swquence
      if (tokens.peek()) {
        auto opSym = dynamic_cast<lex::OpSym *>(tokens.peek());
        if (!opSym || (opSym->Sym != ';' && opSym->Sym != ')' &&
                       opSym->Sym != ',' && opSym->Sym != '}')) {
          // check for else
          auto els = dynamic_cast<lex::LObj *>(tokens.peek());
          if (!els || els->meta != "else") {
            auto semicolon = new lex::OpSym();
            semicolon->Sym = ';';
            semicolon->lineCount = lex::tokenLine(tokens.peek());
            tokens.push(semicolon);
          }
        }
      }
      if (whenClause)
        output->when = whenClause;
      return output;
    } else if (obj.Sym == '!') {
      // A statement-level discarded bubble, `call()!;`: the `!`
      // belongs to the call's result. Returning the bare call here
      // abandoned the rest of the body to the caller, which reparsed
      // it outside the function — in an async fn the next await then
      // failed with "await may only be used inside an async fn", and
      // in a sync fn a following return reported "cannot return
      // outside of a function". Make the statement the bubble itself
      // (an expression statement: evaluate, propagate the error,
      // discard the value), then sequence like the `;` case so the
      // rest of the body stays in this function.
      if (auto call = dynamic_cast<ast::Call *>(output)) {
        auto callExpr = new ast::CallExpr();
        callExpr->logicalLine = call->logicalLine;
        callExpr->call = call;
        auto bubble = new ast::Bubble(callExpr);
        bubble->logicalLine = obj.lineCount;
        output = bubble;
      }
      this->Output = *output;
      if (whenClause)
        output->when = whenClause;
      if (tokens.peek() != nullptr) {
        auto next = dynamic_cast<lex::OpSym *>(tokens.peek());
        if (next != nullptr && next->Sym == ';' &&
            tokens.head->next != nullptr) {
          tokens.pop();
          auto s = new ast::Sequence;
          s->Statement1 = output;
          s->Statement2 = parser.parseStmt(tokens, false);
          this->Output = *s;
          // The statement already carries the when clause (attached
          // above); do not also gate the sequence tail on it.
          return s;
        }
      }
      return output;
    }
  } else if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr &&
             tokens.head->next == nullptr) {
    auto obj = *dynamic_cast<lex::OpSym *>(tokens.peek());
    tokens.pop();
    if (obj.Sym == '}') {
      this->Output = *output;
      return nullptr;
    } else if (obj.Sym == ';') {
      this->Output = *output;
      if (whenClause)
        output->when = whenClause;
      return output;
    }
  }
  if (whenClause)
    output->when = whenClause;
  return output;
}

links::LinkedList<ast::Expr *> parse::Parser::Impl::parseCallArgsList(
    links::LinkedList<lex::Token *> &tokens) {
  links::LinkedList<ast::Expr *> args;
  if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr &&
      dynamic_cast<lex::OpSym *>(tokens.peek())->Sym == ')') {
    tokens.pop();
  } else {
    bool pop = false;
    do {
      if (pop)
        tokens.pop();
      args.push(this->parseExpr(tokens));
      pop = true;
    } while (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr &&
             dynamic_cast<lex::OpSym *>(tokens.peek())->Sym == ',');
    if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr) {
      auto sym = dynamic_cast<lex::OpSym *>(tokens.pop());
      if (sym->Sym != ')')
        throw err::Exception("Line: " + std::to_string(sym->lineCount) +
                             " Expected closed parenthesis got '" + sym->Sym +
                             "'");
    }
  }
  return args;
}

ast::Statement *parse::Parser::Impl::parseArgs(
    links::LinkedList<lex::Token *> &tokens, char deliminator, char close,
    std::vector<ast::Type> &types, int &required, std::vector<bool> &mutability,
    std::vector<int> &optConvertionIndices, std::vector<bool> &readOnly) {
  return this->parseArgs(tokens, deliminator, close, types, required,
                         mutability, optConvertionIndices, readOnly, false);
}

ast::Statement *parse::Parser::Impl::parseArgs(
    links::LinkedList<lex::Token *> &tokens, char deliminator, char close,
    std::vector<ast::Type> &types, int &required, std::vector<bool> &mutability,
    std::vector<int> &optConvertionIndices, std::vector<bool> &readOnly,
    bool foreach) {
  auto output = new ast::Statement();
  if (tokens.head == nullptr) {
    throw err::Exception(
        "Incomplete parameter list: expected `)` or a parameter declaration");
  }
  auto sym = dynamic_cast<lex::OpSym *>(tokens.peek());
  if (sym == nullptr) {
    // a question mark denotes an optional argument that is implicitly converted
    // from `NULL` or `VALUE` to `Option<VALUE>`
    if (dynamic_cast<lex::Ref *>(tokens.peek()) == nullptr) {
      required++;
    } else {
      tokens.pop();
      optConvertionIndices.push_back(types.size());
    }
  } else if (sym->Sym == '*')
    tokens.pop();

  if (dynamic_cast<lex::LObj *>(tokens.peek()) != nullptr) {
    auto obj = *dynamic_cast<lex::LObj *>(tokens.peek());
    bool isMutable;
    bool isImmutable = false;
    if (this->mutability == 0)
      isMutable = true;
    else
      isMutable = false;
    tokens.pop();
    if (obj.meta == "const") {
      isMutable = false;
      if (dynamic_cast<lex::LObj *>(tokens.peek()) == nullptr)
        throw err::Exception("Expected statement after public on line " +
                             std::to_string(obj.lineCount));
      obj = *dynamic_cast<lex::LObj *>(tokens.peek());
      tokens.pop();
    } else if (obj.meta == "immutable") {
      isMutable = false;
      isImmutable = true;
      if (dynamic_cast<lex::LObj *>(tokens.peek()) == nullptr)
        throw err::Exception("Expected statement after public on line " +
                             std::to_string(obj.lineCount));
      obj = *dynamic_cast<lex::LObj *>(tokens.peek());
      tokens.pop();
    } else if (obj.meta == "mutable") {
      if (this->mutability == 2)
        throw err::Exception("Cannot use a mutable variable in safe "
                             "mode, please set config "
                             "mutability to promiscuous or strict");
      isMutable = true;
      if (dynamic_cast<lex::LObj *>(tokens.peek()) == nullptr)
        throw err::Exception("Expected statement after public on line " +
                             std::to_string(obj.lineCount));
      obj = *dynamic_cast<lex::LObj *>(tokens.peek());
      tokens.pop();
    };

    bool isLocal = false;
    if (obj.meta == "local") {
      isLocal = true;
      auto *typeName = dynamic_cast<lex::LObj *>(tokens.pop());
      if (typeName == nullptr)
        throw err::Exception("Expected a type after local in parameter list");
      obj = *typeName;
    }
    obj.meta = this->extendDottedName(tokens, obj.meta);
    this->checkBareTypeUse(obj.meta, obj.lineCount);
    auto dec = new ast::Declare();
    dec->local = isLocal;
    dec->type = this->parseDeclaredType(tokens, obj.meta, obj.lineCount);

    dec->type.isLocal = isLocal;
    std::string requestType = "";
    links::LinkedList<std::string> modList;
    // Handle typeOf
    if (obj.meta == "typeOf") {
      auto OpenParen = dynamic_cast<lex::OpSym *>(tokens.pop());
      if (!OpenParen || OpenParen->Sym != '(') {
        throw err::Exception("Expected '(' after typeOf on line " +
                             std::to_string(obj.lineCount));
      }
      auto ident = dynamic_cast<lex::LObj *>(tokens.pop());
      if (!ident)
        throw err::Exception("Expected identifier after typeOf on line " +
                             std::to_string(obj.lineCount));
      requestType = ident->meta;

      auto dot = dynamic_cast<lex::OpSym *>(tokens.peek());
      while (dot && dot->Sym == '.') {
        tokens.pop();
        auto mod = dynamic_cast<lex::LObj *>(tokens.pop());
        if (!mod)
          throw err::Exception("Expected identifier after typeOf on line " +
                               std::to_string(obj.lineCount));
        modList << mod->meta;
        dot = dynamic_cast<lex::OpSym *>(tokens.peek());
      }

      auto CloseParen = dynamic_cast<lex::OpSym *>(tokens.pop());
      if (!CloseParen || CloseParen->Sym != ')') {
        throw err::Exception("Expected ')' after typeOf on line " +
                             std::to_string(obj.lineCount));
      }
    }

    // check if the type is a reference
    const auto refSym = dynamic_cast<lex::OpSym *>(tokens.peek());
    if (refSym && refSym->Sym == '&') {
      // check if the type is an rval reference
      tokens.pop();
      if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr &&
          dynamic_cast<lex::OpSym *>(tokens.peek())->Sym == '&') {
        tokens.pop();
        dec->type.isRvalue = true;
      } else {
        dec->type.isReference = true;
        dec->type.refSize = dec->type.size;
        dec->type.size = asmc::QWord;
      }
    }

    // ensures the the current token is an Ident
    if (dynamic_cast<lex::LObj *>(tokens.peek()) != nullptr) {
      auto ident = *dynamic_cast<lex::LObj *>(tokens.peek());
      tokens.pop();
      dec->ident = ident.meta;
      dec->mut = isMutable;
      dec->readOnly = isImmutable;
      dec->requestType = requestType;
      dec->modList = modList;
      output = dec;
      types.push_back(dec->type);
      mutability.push_back(isMutable);
      readOnly.push_back(isImmutable);
    }
  }

  if (tokens.head == nullptr) {
    throw err::Exception(
        "Incomplete parameter list: expected `)` or a parameter declaration");
  }

  auto obj = dynamic_cast<lex::OpSym *>(tokens.peek());
  auto lobj = dynamic_cast<lex::LObj *>(tokens.peek());

  if (obj || (lobj && foreach)) {
    auto obj = dynamic_cast<lex::OpSym *>(tokens.peek());
    auto lobj = dynamic_cast<lex::LObj *>(tokens.peek());
    tokens.pop();

    if (obj && obj->Sym == deliminator) {
      auto s = new ast::Sequence;
      s->Statement1 = output;
      s->Statement2 =
          this->parseArgs(tokens, deliminator, close, types, required,
                          mutability, optConvertionIndices, readOnly);
      return s;
    } else if (obj && obj->Sym == close) {
      return output;
    } else if (lobj && lobj->meta == "in") {
      return output;
    } else if (obj) {
      throw err::Exception(
          "Incomplete parameter list: expected `)` or a parameter declaration "
          "before `" +
          std::string(1, obj->Sym) + "`");
    }
  } else {
    throw err::Exception("Expected a symbol or a declaration");
  }
  return output;
}

bool parse::Parser::Impl::consumeAngleClose(
    links::LinkedList<lex::Token *> &tokens) {
  const auto closeSym = dynamic_cast<lex::Symbol *>(tokens.peek());
  if (closeSym != nullptr && closeSym->meta == ">") {
    tokens.pop();
    return true;
  }

  const auto closeOp = dynamic_cast<lex::OpSym *>(tokens.peek());
  if (closeOp != nullptr && closeOp->Sym == '>') {
    tokens.pop();
    auto newSym = new lex::Symbol();
    newSym->meta = ">";
    tokens << newSym;
    return true;
  }

  return false;
}

// The compiler synthesizes the return type of every async function as
// the string `task<T>` (Function::toExpr), but `task` itself is not a
// declared type anywhere, so a user-written `task<T>` in type position
// never resolved: the declaration was not even recognized as one. When
// the base name is `task` and a `<` follows, parse the wrapped type and
// register the full `task<...>` spelling as a real type so every later
// lookup (including a following flex argument list) resolves it.
std::string
parse::Parser::Impl::resolveTaskWrapper(links::LinkedList<lex::Token *> &tokens,
                                        const std::string &baseName) {
  if (baseName != "task")
    return baseName;
  const auto sym = dynamic_cast<lex::Symbol *>(tokens.peek());
  if (sym == nullptr || sym->meta != "<")
    return baseName;
  tokens.pop();
  const auto inner =
      this->parseNestedTypeName(tokens, lex::tokenLine(tokens.peek()));
  if (!this->consumeAngleClose(tokens))
    throw err::Exception("Expected > to close task<...> type on line " +
                         std::to_string(lex::tokenLine(tokens.peek())));
  const auto name = "task<" + inner + ">";
  if (this->typeList[name] == nullptr) {
    auto type = ast::Type(name, asmc::QWord);
    this->typeList << type;
  }
  return name;
}

// Parse one complete type in an element position (a flex argument, a
// task<...> payload, a template argument): a base name followed by any
// combination of a task<...> wrapper spelling, a ::<...> template list,
// or a nested flex <...> argument list. Returns the full type name.
std::string parse::Parser::Impl::parseNestedTypeName(
    links::LinkedList<lex::Token *> &tokens, int lineCount) {
  const auto tok = dynamic_cast<lex::LObj *>(tokens.pop());
  if (tok == nullptr)
    throw err::Exception("Type expected on line " +
                         std::to_string(lex::tokenLine(tokens.peek())));
  auto name = this->extendDottedName(tokens, tok->meta);
  name = this->resolveTaskWrapper(tokens, name);
  const auto sym = dynamic_cast<lex::Symbol *>(tokens.peek());
  if (sym != nullptr && sym->meta == "<")
    return this->parseFPointerType(tokens, name).typeName;
  auto templates = this->parseTemplateTypeList(tokens, lineCount);
  if (!templates.empty()) {
    name += "<" + templates[0];
    for (size_t i = 1; i < templates.size(); ++i)
      name += "," + templates[i];
    name += ">";
    const auto flexSym = dynamic_cast<lex::Symbol *>(tokens.peek());
    if (flexSym != nullptr && flexSym->meta == "<")
      return this->parseFPointerType(tokens, name).typeName;
  }
  return name;
}

// Parse the suffixes of a declared type whose base name has just been
// read: a task<...> wrapper, a flex <...> argument list, a ::<...>
// template list, or a template list followed by a flex argument list
// (a flex type whose return type is itself templated).
ast::Type
parse::Parser::Impl::parseDeclaredType(links::LinkedList<lex::Token *> &tokens,
                                       const std::string &baseName,
                                       int lineCount) {
  const auto name = this->resolveTaskWrapper(tokens, baseName);
  const auto sym = dynamic_cast<lex::Symbol *>(tokens.peek());
  if (sym != nullptr && sym->meta == "<")
    return this->parseFPointerType(tokens, name);
  ast::Type type = this->typeList[name] != nullptr
                       ? *this->typeList[name]
                       : ast::Type(name, asmc::QWord);
  auto templateTypes = this->parseTemplateTypeList(tokens, lineCount);
  if (!templateTypes.empty()) {
    type.typeName += "<" + templateTypes[0];
    for (size_t i = 1; i < templateTypes.size(); ++i)
      type.typeName += "," + templateTypes[i];
    type.typeName += ">";
    const auto flexSym = dynamic_cast<lex::Symbol *>(tokens.peek());
    if (flexSym != nullptr && flexSym->meta == "<")
      return this->parseFPointerType(tokens, type.typeName);
  }
  return type;
}

ast::Type
parse::Parser::Impl::parseFPointerType(links::LinkedList<lex::Token *> &tokens,
                                       const std::string typeName) {
  tokens.pop();
  auto callTypeList = std::vector<ast::Type>();
  std::string newTypeName = typeName + "~";
  int requiredCount = 0;
  std::vector<int> optConvertionIndices;
  const auto consumeClose = [this, &tokens]() {
    return this->consumeAngleClose(tokens);
  };

  while (true) {
    if (consumeClose()) {
      break;
    }
    if (dynamic_cast<lex::Ref *>(tokens.peek()) == nullptr) {
      if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr &&
          dynamic_cast<lex::OpSym *>(tokens.peek())->Sym == '*')
        tokens.pop();
      else
        requiredCount++;
    } else {
      tokens.pop();
      optConvertionIndices.push_back(callTypeList.size());
    }
    const auto argName =
        this->parseNestedTypeName(tokens, lex::tokenLine(tokens.peek()));
    newTypeName += argName;
    const auto argType = this->typeList[argName];
    callTypeList.push_back(
        argType != nullptr ? *argType : ast::Type(argName, asmc::QWord));

    const auto comma = dynamic_cast<lex::OpSym *>(tokens.peek());
    if (comma != nullptr && comma->Sym == ',') {
      tokens.pop();
      newTypeName += "__af_fp_arg__";
    } else {
      if (consumeClose()) {
        break;
      }
      throw err::Exception("Expected , or > on line " +
                           std::to_string(lex::tokenLine(tokens.peek())));
    }
  }

  auto type = ast::Type(newTypeName + "~", asmc::QWord);
  type.fPointerArgs.returnType = typeList[typeName]
                                     ? new ast::Type(*typeList[typeName])
                                     : new ast::Type(typeName, asmc::QWord);
  type.fPointerArgs.argTypes = callTypeList;
  type.fPointerArgs.isFPointer = true;
  type.fPointerArgs.requiredArgs = requiredCount;

  return type;
}

std::vector<std::string> parse::Parser::Impl::parseTemplateTypeList(
    links::LinkedList<lex::Token *> &tokens, int lineCount) {
  std::vector<std::string> list;
  if (tokens.head == nullptr)
    return list;
  auto templateSym = dynamic_cast<lex::Symbol *>(tokens.peek());
  if (templateSym != nullptr && templateSym->meta == "::") {
    tokens.pop();
    if (dynamic_cast<lex::Symbol *>(tokens.peek()) == nullptr ||
        dynamic_cast<lex::Symbol *>(tokens.peek())->meta != "<") {
      throw err::Exception("Expected < after :: on line " +
                           std::to_string(lineCount));
    }
    tokens.pop();
    while (tokens.peek() != nullptr) {
      bool loanType = false;
      if (auto *loanMarker = dynamic_cast<lex::OpSym *>(tokens.peek());
          loanMarker != nullptr && loanMarker->Sym == '&') {
        loanType = true;
        tokens.pop();
      }
      if (dynamic_cast<lex::LObj *>(tokens.peek()) == nullptr)
        throw err::Exception("Expected type in template list on line " +
                             std::to_string(lineCount));
      auto typeName = *dynamic_cast<lex::LObj *>(tokens.pop());
      typeName.meta = this->extendDottedName(tokens, typeName.meta);
      typeName.meta = this->resolveTaskWrapper(tokens, typeName.meta);
      const auto nestedTemplate = dynamic_cast<lex::Symbol *>(tokens.peek());
      const bool hasNestedTemplate =
          nestedTemplate != nullptr &&
          (nestedTemplate->meta == "::" || nestedTemplate->meta == "<");
      if (this->typeList[typeName.meta] == nullptr && !hasNestedTemplate)
        throw err::Exception("Unknown type " + typeName.meta);
      auto tname = typeName.meta;
      const auto functionPointerSym =
          dynamic_cast<lex::Symbol *>(tokens.peek());
      if (functionPointerSym != nullptr && functionPointerSym->meta == "<") {
        tname = this->parseFPointerType(tokens, typeName.meta).typeName;
      } else {
        // recursing into nested template types
        auto l = this->parseTemplateTypeList(tokens, lineCount);
        if (!l.empty()) {
          tname += "<" + l[0];
          for (size_t i = 1; i < l.size(); ++i) {
            tname += "," + l[i];
          }
          tname += ">";
        }
      }
      if (loanType)
        tname = "&" + tname;
      list.push_back(tname);
      auto k = tokens.peek();
      if (dynamic_cast<lex::OpSym *>(k) != nullptr &&
          dynamic_cast<lex::OpSym *>(k)->Sym == ',') {
        tokens.pop();
      } else if (dynamic_cast<lex::Symbol *>(k) != nullptr &&
                 dynamic_cast<lex::Symbol *>(k)->meta == ">") {
        tokens.pop();
        break;
      } else if (dynamic_cast<lex::OpSym *>(k) != nullptr &&
                 dynamic_cast<lex::OpSym *>(k)->Sym == '>') {
        tokens.pop();
        auto newSym = new lex::Symbol();
        newSym->meta = ">";
        tokens << newSym;
        break;
      } else {
        throw err::Exception("Expected , or > after template list on line " +
                             std::to_string(lineCount) + " near " + tname +
                             " but got " + lex::tokenText(tokens.peek()));
      }
    }
  }
  return list;
}

ast::When
parse::Parser::Impl::parseWhenClause(links::LinkedList<lex::Token *> &tokens,
                                     int lineCount) {
  ast::When when;
  while (true) {
    auto typeTok = dynamic_cast<lex::LObj *>(tokens.pop());
    if (!typeTok)
      throw err::Exception("Expected type in when clause on line " +
                           std::to_string(lineCount));

    auto opTok = dynamic_cast<lex::LObj *>(tokens.pop());
    if (!opTok)
      throw err::Exception("Expected operator in when clause on line " +
                           std::to_string(lineCount));

    ast::WhenPredicat pred;
    pred.typeName = typeTok->meta;
    if (opTok->meta == "is") {
      pred.op = ast::WhenOperator::IS;
      auto identTok = dynamic_cast<lex::LObj *>(tokens.pop());
      if (!identTok)
        throw err::Exception("Expected identifier after 'is' on line " +
                             std::to_string(lineCount));
      if (identTok->meta == "not") {
        pred.negated = true;
        identTok = dynamic_cast<lex::LObj *>(tokens.pop());
        if (!identTok)
          throw err::Exception(
              "Expected identifier after 'not' in when clause on line " +
              std::to_string(lineCount));
      }
      pred.ident = identTok->meta;
    } else if (opTok->meta == "signs") {
      pred.op = ast::WhenOperator::SIGNS;
      auto identTok = dynamic_cast<lex::LObj *>(tokens.pop());
      if (!identTok)
        throw err::Exception("Expected type after 'signs' on line " +
                             std::to_string(lineCount));
      pred.ident = identTok->meta;
    } else if (opTok->meta == "has") {
      pred.op = ast::WhenOperator::HAS;
      auto identTok = dynamic_cast<lex::LObj *>(tokens.pop());
      if (!identTok)
        throw err::Exception("Expected identifier after 'has' on line " +
                             std::to_string(lineCount));
      pred.ident = identTok->meta;
    } else if (opTok->meta == "missing") {
      pred.op = ast::WhenOperator::HAS;
      pred.negated = true;
      auto identTok = dynamic_cast<lex::LObj *>(tokens.pop());
      if (!identTok)
        throw err::Exception("Expected identifier after 'missing' on line " +
                             std::to_string(lineCount));
      pred.ident = identTok->meta;
    } else {
      throw err::Exception("Unexpected operator '" + opTok->meta +
                           "' in when clause on line " +
                           std::to_string(lineCount));
    }

    auto close = dynamic_cast<lex::OpSym *>(tokens.peek());
    if (close && close->Sym == ')') {
      tokens.pop();
      when.predicates.push_back(pred);
      break;
    }

    auto joinTok = dynamic_cast<lex::LObj *>(tokens.peek());
    if (joinTok && (joinTok->meta == "and" || joinTok->meta == "or")) {
      tokens.pop();
      pred.join =
          (joinTok->meta == "and") ? ast::WhenJoiner::AND : ast::WhenJoiner::OR;
      when.predicates.push_back(pred);
      continue;
    }

    throw err::Exception("Expected 'and', 'or' or ')' in when clause on line " +
                         std::to_string(lineCount));
  }

  return when;
}

ast::ConditionalExpr *
parse::Parser::Impl::parseCondition(links::LinkedList<lex::Token *> &tokens) {
  auto output = new ast::ConditionalExpr();

  if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr) {
    auto sym = *dynamic_cast<lex::OpSym *>(tokens.pop());
    if (sym.Sym != '(')
      throw err::Exception(
          "Line: " + std::to_string(lex::tokenLine(tokens.peek())) + "\'" +
          sym.Sym + "\"" + "unOpened Condition.  Please open with: (");
  } else {
    throw err::Exception(
        "Line: " + std::to_string(lex::tokenLine(tokens.peek())) + " " +
        lex::tokenText(tokens.peek()) +
        " unOpened Condition.  Please open with: '('");
  }

  output->expr1 = this->parseExpr(tokens);

  if (dynamic_cast<lex::Symbol *>(tokens.peek()) != nullptr) {
    auto sym = *dynamic_cast<lex::Symbol *>(tokens.pop());
    if (sym.meta == "==") {
      output->op = ast::Equ;
    } else if (sym.meta == "!=") {
      output->op = ast::NotEqu;
    } else if (sym.meta == "<") {
      output->op = ast::Less;
    } else if (sym.meta == ">") {
      output->op = ast::Great;
    }
  } else
    throw err::Exception(
        "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
        " Condition with now conditional Operator");

  output->expr2 = this->parseExpr(tokens);

  if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr) {
    auto sym = *dynamic_cast<lex::OpSym *>(tokens.pop());
    if (sym.Sym != ')')
      throw err::Exception(
          "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
          " unTerminated Condition.  Please terminate with: )");
  } else
    throw err::Exception(
        "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
        " unTerminated Condition.  Please terminate with: )");

  return output;
}

ast::Expr *
parse::Parser::Impl::parseExpr(links::LinkedList<lex::Token *> &tokens) {
  if (tokens.head == nullptr) {
    throw err::Exception("Incomplete expression at end of input");
  }

  auto output = new ast::Expr();
  if (dynamic_cast<lex::StringObj *>(tokens.peek()) != nullptr) {
    auto stringObj = *dynamic_cast<lex::StringObj *>(tokens.peek());
    tokens.pop();
    auto *slit = new ast::StringLiteral();
    slit->logicalLine = stringObj.lineCount;
    slit->val = stringObj.value;
    output = slit;
  } else if (dynamic_cast<lex::FStringObj *>(tokens.peek())) {
    lex::Lexer lexer = lex::Lexer();
    auto fstringObj = *dynamic_cast<lex::FStringObj *>(tokens.peek());
    tokens.pop();
    auto *fstringLiteral = new ast::FStringLiteral();
    fstringLiteral->logicalLine = fstringObj.lineCount;
    fstringLiteral->val = fstringObj.value;
    fstringLiteral->original = fstringObj.value;
    fstringLiteral->uniqueLiteral = fstringObj.uniqueLiteral;

    std::size_t offset = 0;
    std::string original = fstringObj.value;

    // find each { and } and parse the expression in between
    while (true) {
      std::string::size_type pos = fstringObj.value.find('{', 0);
      if (pos == std::string::npos) {
        break;
      }
      std::string::size_type pos2 = fstringObj.value.find('}', 0);
      if (pos2 == std::string::npos)
        throw err::Exception(
            "Line: " + std::to_string(fstringObj.lineCount) +
            " unTerminated Fstring.  Please terminate with: }");
      std::string expr = fstringObj.value.substr(pos + 1, pos2 - pos - 1);

      // replace with %%% to avoid parsing errors
      fstringObj.value.replace(pos, pos2 - pos + 1, "%%%");

      int startLine =
          fstringObj.lineCount +
          std::count(original.begin(), original.begin() + pos + offset, '\n');
      auto tokes = lexer.Scan(expr, startLine);
      tokes.invert();
      auto exprAst = this->parseExpr(tokes);
      fstringLiteral->args.push_back(exprAst);

      offset += (pos2 - pos + 1) - 3;
    }

    fstringLiteral->val = fstringObj.value;
    output = fstringLiteral;
  } else if (dynamic_cast<lex::INT *>(tokens.peek()) != nullptr) {
    auto intObj = *dynamic_cast<lex::INT *>(tokens.pop());
    auto intLiteral = new ast::IntLiteral();
    intLiteral->logicalLine = intObj.lineCount;
    try {
      // check if the int is a hex or octal
      if (intObj.value.rfind("0x", 0) == 0) {
        intLiteral->val = std::stoll(intObj.value, nullptr, 16);
      } else if (intObj.value.rfind("0o", 0) == 0) {
        intLiteral->val = std::stoll(intObj.value.substr(2), nullptr, 8);
      } else {
        intLiteral->val = std::stoll(intObj.value);
      }
    } catch (const std::invalid_argument &) {
      delete intLiteral;
      throw err::Exception("Line: " + std::to_string(intObj.lineCount) +
                           " invalid integer literal `" + intObj.value + "`");
    } catch (const std::out_of_range &) {
      delete intLiteral;
      throw err::Exception("Line: " + std::to_string(intObj.lineCount) +
                           " integer literal `" + intObj.value +
                           "` is outside the signed 64-bit range");
    }

    output = intLiteral;
  } else if (dynamic_cast<lex::FloatLit *>(tokens.peek()) != nullptr) {
    auto floatObj = *dynamic_cast<lex::FloatLit *>(tokens.pop());
    auto flit = new ast::FloatLiteral();
    flit->logicalLine = floatObj.lineCount;
    flit->val = floatObj.value;
    output = flit;
  } else if (dynamic_cast<lex::Long *>(tokens.peek()) != nullptr) {
    auto intObj = *dynamic_cast<lex::Long *>(tokens.pop());
    auto longLiteral = new ast::LongLiteral();
    longLiteral->logicalLine = intObj.lineCount;

    try {
      std::size_t parsed = 0;
      const std::size_t prefix =
          !intObj.value.empty() && intObj.value.front() == '-' ? 1 : 0;
      const int base = intObj.value.compare(prefix, 2, "0x") == 0 ? 16 : 10;
      longLiteral->val = std::stoll(intObj.value, &parsed, base);
      if (parsed != intObj.value.size())
        throw std::invalid_argument("trailing characters");
    } catch (const std::invalid_argument &) {
      delete longLiteral;
      throw err::Exception("Line: " + std::to_string(intObj.lineCount) +
                           " invalid long literal `#" + intObj.value + "`");
    } catch (const std::out_of_range &) {
      delete longLiteral;
      throw err::Exception("Line: " + std::to_string(intObj.lineCount) +
                           " long literal `#" + intObj.value +
                           "` is outside the signed 64-bit range");
    }

    output = longLiteral;
  } else if (dynamic_cast<lex::LObj *>(tokens.peek()) != nullptr) {
    auto obj = *dynamic_cast<lex::LObj *>(tokens.pop());
    // `async fn` in expression position is an async anonymous
    // function. The statement parser claims `async` as a modifier for
    // named declarations, but an expression sees the raw tokens: when
    // `async` is immediately followed by `fn`, fold the pair into the
    // lambda parse below and mark the synthesized function async. An
    // `async` not followed by `fn` stays an ordinary identifier.
    bool exprAsyncLambda = false;
    if (obj.meta == "async" &&
        dynamic_cast<lex::LObj *>(tokens.peek()) != nullptr &&
        dynamic_cast<lex::LObj *>(tokens.peek())->meta == "fn") {
      tokens.pop();
      obj.meta = "fn";
      exprAsyncLambda = true;
    }
    links::LinkedList<std::string> modList;
    links::LinkedList<ast::Expr *> indices;
    auto clean = false;
    if (tokens.count > 0)
      if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr) {
        lex::OpSym sym = *dynamic_cast<lex::OpSym *>(tokens.peek());
        while (sym.Sym == '.') {
          tokens.pop();
          if (dynamic_cast<lex::LObj *>(tokens.peek()) != nullptr) {
            lex::LObj mod = *dynamic_cast<lex::LObj *>(tokens.pop());
            modList << mod.meta;
          } else
            throw err::Exception(
                "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
                " Expected, Ident after dot.");
          if (tokens.count > 0 &&
              dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr) {
            sym = *dynamic_cast<lex::OpSym *>(tokens.peek());
          } else
            break;
        }

        if (sym.Sym == '[') {
          tokens.pop();
          indices << this->parseExpr(tokens);
          if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr &&
              dynamic_cast<lex::OpSym *>(tokens.peek())->Sym == ']') {
            tokens.pop();
          } else
            throw err::Exception("Expected ']'");
          while (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr &&
                 dynamic_cast<lex::OpSym *>(tokens.peek())->Sym == '[') {
            tokens.pop();
            indices << this->parseExpr(tokens);
            if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr &&
                dynamic_cast<lex::OpSym *>(tokens.peek())->Sym == ']') {
              tokens.pop();
            } else {
              throw err::Exception(
                  "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
                  " Expected ]");
            }
          }
        } else if (sym.Sym == '@') {
          clean = true;
          tokens.pop();
        }
      }

    auto *var = new ast::Var();
    var->Ident = obj.meta;
    var->modList = modList;
    var->indices = indices;
    var->logicalLine = obj.lineCount;
    var->clean = clean;
    output = var;
    auto genericTypeList = this->parseTemplateTypeList(tokens, obj.lineCount);

    // check for the `->` operator if it is there that means that we are
    // constructing a union
    auto arrow = dynamic_cast<lex::Symbol *>(tokens.peek());
    if (arrow != nullptr && arrow->meta == "->") {
      tokens.pop();
      auto unionType = this->typeList[obj.meta];
      if (unionType == nullptr)
        throw err::Exception("Line: " + std::to_string(obj.lineCount) +
                             " Unknown type " + obj.meta);
      auto variantName = dynamic_cast<lex::LObj *>(tokens.pop());
      if (variantName == nullptr)
        throw err::Exception("Line: " + std::to_string(obj.lineCount) +
                             " Expected, Ident after ->");
      auto openParen = dynamic_cast<lex::OpSym *>(tokens.peek());
      if (!openParen || openParen->Sym != '(') {
        throw err::Exception("Line: " + std::to_string(obj.lineCount) +
                             " Expected, ( after ->");
      }
      tokens.pop();
      auto expr = this->parseExpr(tokens);
      if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr &&
          dynamic_cast<lex::OpSym *>(tokens.peek())->Sym == ')') {
        tokens.pop();
      } else {
        throw err::Exception("Line: " + std::to_string(obj.lineCount) +
                             " Expected, ) after union variant");
      }
      auto dynamic = false;
      output = new ast::UnionConstructor(*unionType, variantName->meta, expr,
                                         dynamic, genericTypeList);
    } else if (obj.meta == "new") {
      auto newExpr = new ast::NewExpr();
      newExpr->logicalLine = obj.lineCount;
      auto typeName = dynamic_cast<lex::LObj *>(tokens.pop());
      if (typeName == nullptr)
        throw err::Exception(
            "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
            " Expected, Ident after new.");
      const std::string newTypeName =
          this->extendDottedName(tokens, typeName->meta);
      this->checkBareTypeUse(newTypeName, obj.lineCount);
      auto nType = this->typeList[newTypeName];
      if (nType == nullptr)
        nType = new ast::Type(newTypeName, asmc::QWord);
      newExpr->type = *nType;
      newExpr->logicalLine = obj.lineCount;

      auto types = this->parseTemplateTypeList(tokens, obj.lineCount);
      // check for an arrow operator
      auto arrow = dynamic_cast<lex::Symbol *>(tokens.peek());
      if (arrow != nullptr && arrow->meta == "->") {
        tokens.pop();
        auto variantName = dynamic_cast<lex::LObj *>(tokens.pop());
        if (variantName == nullptr)
          throw err::Exception("Line: " + std::to_string(obj.lineCount) +
                               " Expected, Ident after ->");
        auto openParen = dynamic_cast<lex::OpSym *>(tokens.peek());
        if (!openParen || openParen->Sym != '(') {
          throw err::Exception("Line: " + std::to_string(obj.lineCount) +
                               " Expected, ( after ->");
        }
        tokens.pop();
        auto expr = this->parseExpr(tokens);
        if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr &&
            dynamic_cast<lex::OpSym *>(tokens.peek())->Sym == ')') {
          tokens.pop();
        } else {
          throw err::Exception("Line: " + std::to_string(obj.lineCount) +
                               " Expected, ) after union variant");
        }
        auto dynamic = true;
        output = new ast::UnionConstructor(*nType, variantName->meta, expr,
                                           dynamic, types);
        delete newExpr;
      } else {
        newExpr->templateTypes = std::move(types);

        if (!newExpr->templateTypes.empty()) {
          newExpr->type.typeName += "<" + newExpr->templateTypes[0];
          for (size_t i = 1; i < newExpr->templateTypes.size(); ++i) {
            newExpr->type.typeName += "," + newExpr->templateTypes[i];
          }
          newExpr->type.typeName += ">";
        }

        auto sym = dynamic_cast<lex::OpSym *>(tokens.peek());
        if (sym != nullptr && sym->Sym == '(') {
          tokens.pop();
          auto testSym = dynamic_cast<lex::OpSym *>(tokens.peek());
          newExpr->args = links::LinkedList<ast::Expr *>();
          if (testSym != nullptr && testSym->Sym == ')') {
            // Empty argument list, as in the call-argument parse
            // below; any other token starts an argument.
            tokens.pop();
          } else {
            bool pop = false;
            do {
              if (pop)
                tokens.pop();
              newExpr->args.push(this->parseExpr(tokens));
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
        }
        output = newExpr;
      }
    } else if (obj.meta == "match") {
      output = new ast::Match(tokens, parser);
      output->logicalLine = obj.lineCount;
    } else if (obj.meta == "if") {
      auto ifExpr = new ast::IfExpr();
      ifExpr->logicalLine = obj.lineCount;
      ifExpr->expr = this->parseExpr(tokens);
      ifExpr->trueExpr = this->parseExpr(tokens);
      // check for else
      if (dynamic_cast<lex::LObj *>(tokens.peek()) != nullptr &&
          dynamic_cast<lex::LObj *>(tokens.peek())->meta == "else") {
        tokens.pop();
        ifExpr->falseExpr = this->parseExpr(tokens);
      } else {
        ifExpr->falseExpr = nullptr;
      }
      output = ifExpr;
    } else if (obj.meta == "fn") {
      auto lambda = new ast::Lambda();
      lambda->logicalLine = obj.lineCount;
      auto openParen = dynamic_cast<lex::OpSym *>(tokens.pop());
      if (openParen == nullptr || openParen->Sym != '(')
        throw err::Exception("Expected '(' after fn on line " +
                             std::to_string(obj.lineCount));
      lambda->function = new ast::Function();
      lambda->function->isAsync = exprAsyncLambda;
      lambda->function->req = 0;
      lambda->function->args = this->parseArgs(
          tokens, ',', ')', lambda->function->argTypes, lambda->function->req,
          lambda->function->mutability, lambda->function->optConvertionIndices,
          lambda->function->readOnly);
      auto arrow = dynamic_cast<lex::Symbol *>(tokens.peek());
      auto dash = dynamic_cast<lex::OpSym *>(tokens.peek());
      if (arrow != nullptr && arrow->meta == "->") {
        tokens.pop();
        auto typeName = dynamic_cast<lex::LObj *>(tokens.pop());
        if (typeName == nullptr)
          throw err::Exception("Expected type after -> on line " +
                               std::to_string(obj.lineCount));
        auto type =
            this->typeList[this->extendDottedName(tokens, typeName->meta)];
        if (type == nullptr)
          throw err::Exception("Unknown type " + typeName->meta);
        lambda->function->type = *type;
      } else if (dash != nullptr && dash->Sym == '-') {
        tokens.pop();
        auto greater = dynamic_cast<lex::Symbol *>(tokens.pop());
        if (greater == nullptr || greater->meta != ">")
          throw err::Exception("Expected '>' after '-' on line " +
                               std::to_string(obj.lineCount));
        auto typeName = dynamic_cast<lex::LObj *>(tokens.pop());
        if (typeName == nullptr)
          throw err::Exception("Expected type after -> on line " +
                               std::to_string(obj.lineCount));
        auto type =
            this->typeList[this->extendDottedName(tokens, typeName->meta)];
        if (type == nullptr)
          throw err::Exception("Unknown type " + typeName->meta);
        lambda->function->type = *type;
      } else {
        lambda->function->type = *typeList["void"];
        lambda->function->autoType = true;
      }

      auto openCurl = dynamic_cast<lex::OpSym *>(tokens.peek());
      if (openCurl != nullptr && openCurl->Sym == '{') {
        tokens.pop();
        asyncContexts.push_back(exprAsyncLambda);
        lambda->function->statement = this->parseStmt(tokens, false);
        asyncContexts.pop_back();
      } else {
        asyncContexts.push_back(exprAsyncLambda);
        lambda->function->statement = this->parseStmt(tokens, true);
        asyncContexts.pop_back();
      }
      output = lambda;
    } else if (obj.meta == "await" || obj.meta == "spawn" ||
               obj.meta == "run") {
      if (obj.meta == "await" &&
          (asyncContexts.empty() || !asyncContexts.back())) {
        throw err::Exception(
            "await may only be used inside an async fn on line " +
            std::to_string(obj.lineCount));
      }
      if (obj.meta == "run" && !asyncContexts.empty() && asyncContexts.back()) {
        throw err::Exception("run cannot be used inside an async fn; use await "
                             "instead on line " +
                             std::to_string(obj.lineCount));
      }
      auto asyncExpr = new ast::AsyncExpression();
      asyncExpr->logicalLine = obj.lineCount;
      asyncExpr->kind = obj.meta == "await"   ? ast::AsyncExpressionKind::Await
                        : obj.meta == "spawn" ? ast::AsyncExpressionKind::Spawn
                                              : ast::AsyncExpressionKind::Run;
      asyncExpr->expr = this->parseExpr(tokens);
      output = asyncExpr;
    } else if (tokens.count > 0 &&
               dynamic_cast<lex::LObj *>(tokens.peek()) != nullptr) {
      auto asObject = *dynamic_cast<lex::LObj *>(tokens.peek());
      if (asObject.meta == "as") {
        tokens.pop();
        // `as wrap` is the wrapping conversion, never a dereference:
        // it applies to the identifier's value directly.
        if (tokens.count > 0 &&
            dynamic_cast<lex::LObj *>(tokens.peek()) != nullptr &&
            dynamic_cast<lex::LObj *>(tokens.peek())->meta == "wrap") {
          tokens.pop();
          auto wrapType = dynamic_cast<lex::LObj *>(tokens.pop());
          if (wrapType == nullptr)
            throw err::Exception(
                "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
                " Expected typename after 'as wrap'");
          if (this->typeList[wrapType->meta] == nullptr)
            throw err::Exception(
                "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
                " Unknown Type " + wrapType->meta);
          auto *varExpr = new ast::Var();
          varExpr->Ident = obj.meta;
          varExpr->modList = modList;
          varExpr->logicalLine = asObject.lineCount;
          auto *cast = new ast::ExplicitCast();
          cast->logicalLine = asObject.lineCount;
          cast->expr = varExpr;
          cast->targetType = wrapType->meta;
          cast->wrap = true;
          output = cast;
        } else if (dynamic_cast<lex::LObj *>(tokens.peek()) != nullptr) {
          auto deRef = new ast::DeReference();
          deRef->logicalLine = asObject.lineCount;
          auto view = *dynamic_cast<lex::LObj *>(tokens.pop());
          deRef->Ident = obj.meta;
          deRef->modList = modList;
          if (this->typeList[view.meta] == nullptr)
            throw err::Exception(
                "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
                " Unknown Type " + view.meta);
          deRef->type = *this->typeList[view.meta];
          output = deRef;
        } else
          throw err::Exception(
              "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
              " No dereference type given with as");
      }
    } else if (tokens.count > 0 &&
               dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr) {
      auto sym = *dynamic_cast<lex::OpSym *>(tokens.peek());
      if (sym.Sym == '(') {
        tokens.pop();
        auto call = new ast::Call();
        call->ident = obj.meta;
        call->modList = modList;
        call->logicalLine = obj.lineCount;

        auto testSym = dynamic_cast<lex::OpSym *>(tokens.peek());
        if (testSym != nullptr && testSym->Sym == ')') {
          // Empty argument list. Any other token — including the `(`
          // of a parenthesized argument — starts an argument and
          // goes through the loop below; demanding `)` here made
          // `take((5))` fail with "Expected closed parenthesis got (".
          tokens.pop();
        } else {
          bool pop = false;
          do {
            if (pop)
              tokens.pop();
            call->Args.push(this->parseExpr(tokens));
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

        ast::CallExpr *callExpr = new ast::CallExpr;
        callExpr->templateTypes = genericTypeList;
        callExpr->call = call;
        callExpr->logicalLine = obj.lineCount;

        output = callExpr;
      } else {
        var->Ident = obj.meta;
        var->indices = indices;
        var->modList = modList;
        var->logicalLine = obj.lineCount;
        output = var;
      }
    } else {
      var->Ident = obj.meta;
      var->modList = modList;
      var->logicalLine = obj.lineCount;
      output = var;
    }
  } else if (dynamic_cast<lex::CharObj *>(tokens.peek()) != nullptr) {
    auto obj = *dynamic_cast<lex::CharObj *>(tokens.pop());
    auto charLiteral = new ast::CharLiteral();
    charLiteral->value = obj.value;
    charLiteral->logicalLine = obj.lineCount;
    output = charLiteral;
  } else if (dynamic_cast<lex::Ref *>(tokens.peek()) != nullptr) {
    tokens.pop();
    auto ref = new ast::Reference();
    ref->addressOf = true;
    if (dynamic_cast<lex::LObj *>(tokens.peek()) != nullptr) {
      auto identObject = *dynamic_cast<lex::LObj *>(tokens.pop());
      ref->Ident = identObject.meta;
      ref->logicalLine = identObject.lineCount;

      if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr) {
        auto sym = dynamic_cast<lex::OpSym *>(tokens.peek());
        while (sym->Sym == '.') {
          tokens.pop();
          if (dynamic_cast<lex::LObj *>(tokens.peek()) != nullptr) {
            auto modifierObject = *dynamic_cast<lex::LObj *>(tokens.pop());
            ref->modList.push(modifierObject.meta);
          } else
            throw err::Exception(
                "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
                " Expected identifier after dot");
          if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr) {
            sym = dynamic_cast<lex::OpSym *>(tokens.peek());
          } else
            throw err::Exception(
                "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
                " Expected identifier after dot");
        }
      }

      output = ref;
    } else
      throw err::Exception(
          "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
          " No object given to reference");
  } else if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr) {
    auto eq = *dynamic_cast<lex::OpSym *>(tokens.peek());
    if (eq.Sym == '[') {
      output = new ast::List(tokens, parser);
    } else if (eq.Sym == '(') {
      tokens.pop();
      auto paren = new ast::ParenExpr();
      paren->expr = this->parseExpr(tokens);
      paren->logicalLine = eq.lineCount;
      if (dynamic_cast<lex::OpSym *>(tokens.peek()) == nullptr)
        throw err::Exception("Line: " + std::to_string(eq.lineCount) +
                             " Need an ) to end parenthesis not a symbol");
      auto *closeParen = dynamic_cast<lex::OpSym *>(tokens.pop());
      if (closeParen->Sym != ')')
        throw err::Exception("Line: " + std::to_string(eq.lineCount) +
                             " GOT: " + closeParen->Sym +
                             " Need an ) to end parenthesis");
      output = paren;
    } else if (eq.Sym == '!') {
      tokens.pop();
      auto notExpr = new ast::Not();
      notExpr->expr = this->parseExpr(tokens);
      notExpr->logicalLine = eq.lineCount;
      output = notExpr;
    } else if (eq.Sym == '{') {
      auto save_token = tokens.pop();
      auto sym = dynamic_cast<lex::OpSym *>(tokens.peek());
      if (sym != nullptr && sym->Sym == '}') {
        tokens.pop();
        auto newExpr = new ast::NewExpr();
        newExpr->logicalLine = eq.lineCount;
        newExpr->type.typeName = "Map";
        newExpr->castableMap = true;
        output = newExpr;
      } else {
        auto first_arg = this->parseExpr(tokens);
        sym = dynamic_cast<lex::OpSym *>(tokens.peek());
        if (sym != nullptr && (sym->Sym == ',' || sym->Sym == '}')) {
          auto structList = new ast::StructList();
          structList->args.push(first_arg);
          lex::OpSym *symp;

          if (sym->Sym == ',') {
            do {
              tokens.pop();
              auto checkEnd = dynamic_cast<lex::OpSym *>(tokens.peek());
              if (checkEnd != nullptr && checkEnd->Sym == '}') {
                symp = checkEnd;
                break;
              }
              structList->args.push(this->parseExpr(tokens));
              symp = dynamic_cast<lex::OpSym *>(tokens.peek());
            } while (symp != nullptr && symp->Sym == ',');

            if (symp == nullptr || symp->Sym != '}')
              throw err::Exception(
                  "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
                  " Need an } to end struct not a symbol");
          }

          tokens.pop();
          structList->logicalLine = eq.lineCount;
          output = structList;
        } else {
          if (sym == nullptr || sym->Sym != ':')
            throw err::Exception(
                "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
                " Need an : to start map, got " +
                lex::tokenText(tokens.peek()));

          auto newExpr = new ast::NewExpr();
          newExpr->logicalLine = eq.lineCount;
          newExpr->type.typeName = "Map";
          newExpr->castableMap = true;

          ast::CallExpr *lastSet = new ast::CallExpr();
          lastSet->logicalLine = eq.lineCount;
          lastSet->call = new ast::Call();
          lastSet->call->ident = "set";
          lastSet->call->modList = links::LinkedList<std::string>();
          lastSet->call->Args = links::LinkedList<ast::Expr *>();
          lastSet->call->Args.push(first_arg);
          tokens.pop();
          lastSet->call->Args.push(this->parseExpr(tokens));
          sym = dynamic_cast<lex::OpSym *>(tokens.peek());
          newExpr->extention = lastSet;

          while (sym != nullptr && sym->Sym == ',') {
            tokens.pop();

            auto checkEnd = dynamic_cast<lex::OpSym *>(tokens.peek());
            if (checkEnd != nullptr && checkEnd->Sym == '}') {
              sym = checkEnd;
              break;
            }

            auto nextSet = new ast::CallExpr();
            nextSet->logicalLine = eq.lineCount;
            nextSet->call = new ast::Call();
            nextSet->call->ident = "set";
            nextSet->call->modList = links::LinkedList<std::string>();
            nextSet->call->Args = links::LinkedList<ast::Expr *>();
            nextSet->call->Args.push(this->parseExpr(tokens));
            sym = dynamic_cast<lex::OpSym *>(tokens.peek());
            if (sym == nullptr || sym->Sym != ':')
              throw err::Exception(
                  "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
                  " Map key not followed by :");
            tokens.pop();
            nextSet->call->Args.push(this->parseExpr(tokens));
            lastSet->extention = nextSet;
            lastSet = nextSet;
            sym = dynamic_cast<lex::OpSym *>(tokens.peek());
          }

          if (sym == nullptr || sym->Sym != '}')
            throw err::Exception(
                "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
                " Need an } to end map not a symbol");
          tokens.pop();
          output = newExpr;
        }
      }
    } else if (eq.Sym == '$') {
      // This is the buy operator it will cast an lvalue to an rvalue by
      // invalidating the lvalue and calling any possible move constructor
      tokens.pop();
      auto buy = new ast::Buy();
      buy->expr = this->parseExpr(tokens);
      buy->expr->selling = true;
      buy->logicalLine = eq.lineCount;
      output = buy;
    } else if (eq.Sym == ';') {
      throw err::Exception("Line: " + std::to_string(eq.lineCount) +
                           " Expected expression before '" + eq.Sym + "'");
    }
  } else
    throw err::Exception(
        "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
        " Unknown Expr");

  // Explicit conversion postfix, binding tighter than the compound
  // operators below: `expr as Type` / `expr as wrap Type`. (A bare
  // identifier primary has already consumed its `as` above, as a
  // DeReference; code generation diverts integer-typed variables
  // from there to the same cast.)
  if (tokens.count > 0 && dynamic_cast<lex::LObj *>(tokens.peek()) != nullptr) {
    auto asObject = *dynamic_cast<lex::LObj *>(tokens.peek());
    if (asObject.meta == "as") {
      tokens.pop();
      bool wrap = false;
      if (tokens.count > 0 &&
          dynamic_cast<lex::LObj *>(tokens.peek()) != nullptr &&
          dynamic_cast<lex::LObj *>(tokens.peek())->meta == "wrap") {
        tokens.pop();
        wrap = true;
      }
      auto typeName = dynamic_cast<lex::LObj *>(tokens.pop());
      if (typeName == nullptr)
        throw err::Exception("Line: " + std::to_string(asObject.lineCount) +
                             " Expected typename after 'as'");
      const std::string castTypeName =
          this->extendDottedName(tokens, typeName->meta);
      this->checkBareTypeUse(castTypeName, asObject.lineCount);
      if (this->typeList[castTypeName] == nullptr)
        throw err::Exception("Line: " + std::to_string(asObject.lineCount) +
                             " Unknown Type " + castTypeName);
      auto cast = new ast::ExplicitCast();
      cast->logicalLine = asObject.lineCount;
      cast->expr = output;
      cast->targetType = castTypeName;
      cast->wrap = wrap;
      output = cast;
    }
  }

  if (tokens.count > 0)
    if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr) {
      auto sym = *dynamic_cast<lex::OpSym *>(tokens.peek());
      auto compound = new ast::Compound();
      compound->logicalLine = sym.lineCount;
      if (sym.Sym == '+') {
        tokens.pop();
        compound->op = ast::Plus;
        compound->expr1 = output;
        compound->expr2 = this->parseExpr(tokens);
        return prioritizeExpr(compound);
      } else if (sym.Sym == '-') {
        tokens.pop();
        compound->op = ast::Minus;
        compound->expr1 = output;
        compound->expr2 = this->parseExpr(tokens);
        return prioritizeExpr(compound);
      } else if (sym.Sym == '*') {
        tokens.pop();
        compound->op = ast::Mul;
        compound->expr1 = output;
        compound->expr2 = this->parseExpr(tokens);
        return prioritizeExpr(compound);
      } else if (sym.Sym == '^') {
        tokens.pop();
        compound->op = ast::Carrot;
        compound->expr1 = output;
        compound->expr2 = this->parseExpr(tokens);
        return prioritizeExpr(compound);
      } else if (sym.Sym == '/') {
        tokens.pop();
        compound->op = ast::Div;
        compound->expr1 = output;
        compound->expr2 = this->parseExpr(tokens);
        return prioritizeExpr(compound);
      } else if (sym.Sym == '%') {
        tokens.pop();
        compound->op = ast::Mod;
        compound->expr1 = output;
        compound->expr2 = this->parseExpr(tokens);
        return prioritizeExpr(compound);
      } else if (sym.Sym == '&') {
        tokens.pop();
        compound->op = ast::AndBit;
        compound->expr1 = output;
        compound->expr2 = this->parseExpr(tokens);
        return prioritizeExpr(compound);
      } else if (sym.Sym == '>') {
        tokens.pop();
        compound->op = ast::Great;
        compound->expr1 = output;
        compound->expr2 = this->parseExpr(tokens);
        return prioritizeExpr(compound);
      } else if (sym.Sym == '<') {
        tokens.pop();
        compound->op = ast::Less;
        compound->expr1 = output;
        compound->expr2 = this->parseExpr(tokens);
        return prioritizeExpr(compound);
      } else if (sym.Sym == '|') {
        tokens.pop();
        compound->op = ast::OrBit;
        compound->expr1 = output;
        compound->expr2 = this->parseExpr(tokens);
        return prioritizeExpr(compound);
      }
    } else if (dynamic_cast<lex::Symbol *>(tokens.peek()) != nullptr) {
      auto compound = new ast::Compound();
      auto sym = *dynamic_cast<lex::Symbol *>(tokens.peek());
      compound->logicalLine = sym.lineCount;
      if (sym.meta == "==") {
        tokens.pop();
        compound->op = ast::CompEqu;
        compound->expr1 = output;
        compound->expr2 = this->parseExpr(tokens);
        return prioritizeExpr(compound);
      } else if (sym.meta == "!=") {
        tokens.pop();
        compound->op = ast::NotEqu;
        compound->expr1 = output;
        compound->expr2 = this->parseExpr(tokens);
        return prioritizeExpr(compound);
      } else if (sym.meta == ">") {
        tokens.pop();
        compound->op = ast::GreatCmp;
        compound->expr1 = output;
        compound->expr2 = this->parseExpr(tokens);
        return prioritizeExpr(compound);
      } else if (sym.meta == "<") {
        tokens.pop();
        compound->op = ast::LessCmp;
        compound->expr1 = output;
        compound->expr2 = this->parseExpr(tokens);
        return prioritizeExpr(compound);
      } else if (sym.meta == ">=") {
        tokens.pop();
        compound->op = ast::Geq;
        compound->expr1 = output;
        compound->expr2 = this->parseExpr(tokens);
        return prioritizeExpr(compound);
      } else if (sym.meta == "<=") {
        tokens.pop();
        compound->op = ast::Leq;
        compound->expr1 = output;
        compound->expr2 = this->parseExpr(tokens);
        return prioritizeExpr(compound);
      }
    }

  if (tokens.count > 0 &&
      dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr) {
    auto sym = *dynamic_cast<lex::OpSym *>(tokens.peek());
    if (sym.Sym == '!') {
      tokens.pop();
      auto bubble = new ast::Bubble(output);
      bubble->logicalLine = sym.lineCount;
      output = bubble;
    }
  }

  if (tokens.count > 0)
    if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr) {
      auto sym = *dynamic_cast<lex::OpSym *>(tokens.peek());
      if (sym.Sym == '$') {
        tokens.pop();
        auto typeName = dynamic_cast<lex::LObj *>(tokens.pop());
        if (typeName == nullptr)
          throw err::Exception("Line: " + std::to_string(sym.lineCount) +
                               " Expected typename after in cast");
        output->typeCast = typeName->meta;
      }
    }
  // check if the next token is a dot go to extend the expression
  if (tokens.count > 0)
    if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr) {
      auto sym = *dynamic_cast<lex::OpSym *>(tokens.peek());
      if (sym.Sym == '.') {
        tokens.pop();
        auto next = this->parseExpr(tokens);
        if (auto compound = dynamic_cast<ast::Compound *>(next)) {
          output->extention = compound->expr1;
          compound->expr1 = output;
          return prioritizeExpr(compound);
        }
        output->extention = next;
      }
    }

  return output;
}

ast::Expr *prioritizeExpr(ast::Expr *expr) {
  auto compound = dynamic_cast<ast::Compound *>(expr);

  ast::Compound *root = compound;

  if (compound != nullptr) {
    ast::Compound *right = dynamic_cast<ast::Compound *>(compound->expr2);
    int i = 0;
    while (right != nullptr) {
      if (getOpPriority(compound->op) >= getOpPriority(right->op)) {
        compound->expr2 = right->expr1;
        right->expr1 = compound;
        if (i == 0)
          root = right;
        compound = right;
        right = dynamic_cast<ast::Compound *>(compound->expr2);
      } else
        break;
      i++;
    }
  }
  return root;
};

parse::Parser::Parser(int mutability)
    : impl(std::make_unique<Impl>(*this, mutability)) {}

parse::Parser::~Parser() = default;

parse::Parser::Parser(Parser &&) noexcept = default;

parse::Parser &parse::Parser::operator=(Parser &&) noexcept = default;

namespace {

bool isExecutableCoverageStatement(ast::Statement *statement) {
  return statement != nullptr && typeid(*statement) != typeid(ast::Statement) &&
         dynamic_cast<ast::Sequence *>(statement) == nullptr &&
         dynamic_cast<ast::Function *>(statement) == nullptr &&
         dynamic_cast<ast::Class *>(statement) == nullptr &&
         dynamic_cast<ast::Struct *>(statement) == nullptr &&
         dynamic_cast<ast::Enum *>(statement) == nullptr &&
         dynamic_cast<ast::Import *>(statement) == nullptr &&
         dynamic_cast<ast::Transform *>(statement) == nullptr &&
         dynamic_cast<ast::Declare *>(statement) == nullptr &&
         dynamic_cast<ast::DecArr *>(statement) == nullptr &&
         dynamic_cast<ast::Ellipsis *>(statement) == nullptr &&
         dynamic_cast<ast::Note *>(statement) == nullptr;
}

void markParsedCoverageStatement(ast::Statement *statement, int line,
                                 bool generated) {
  if (statement == nullptr)
    return;
  if (auto *sequence = dynamic_cast<ast::Sequence *>(statement)) {
    // The parser builds the first statement before wrapping it in a sequence.
    // The recursive parse of Statement2 has its own captured start line.
    markParsedCoverageStatement(sequence->Statement1, line, generated);
    return;
  }
  statement->coveragePoint =
      !generated && isExecutableCoverageStatement(statement);
  statement->coverageLine =
      statement->coveragePoint
          ? (statement->logicalLine > 0
                 ? statement->logicalLine
                 : (statement->coverageLine > 0 ? statement->coverageLine
                                                : line))
          : 0;
}

} // namespace

ast::Statement *
parse::Parser::parseStmt(links::LinkedList<lex::Token *> &tokens,
                         bool singleStmt) {
  const int line = tokens.peek() != nullptr ? lex::tokenLine(tokens.peek()) : 0;
  const bool generated =
      tokens.peek() != nullptr ? tokens.peek()->generated : false;
  auto *statement = impl->parseStmt(tokens, singleStmt);
  markParsedCoverageStatement(statement, line, generated);
  return statement;
}

ast::Expr *parse::Parser::parseExpr(links::LinkedList<lex::Token *> &tokens) {
  return impl->parseExpr(tokens);
}

bool parse::Parser::consumeDoubleAmpersandIfPresent(
    links::LinkedList<lex::Token *> &tokens, const std::string &context) {
  auto *firstToken = tokens.peek();
  auto *first = dynamic_cast<lex::OpSym *>(firstToken);
  const bool hasFirst = first != nullptr && first->Sym == '&';
  if (!hasFirst)
    return false;

  lex::Token *secondToken = nullptr;
  if (tokens.head != nullptr && tokens.head->next != nullptr)
    secondToken = tokens.head->next->data;
  auto *second = dynamic_cast<lex::OpSym *>(secondToken);
  const bool hasSecond = second != nullptr && second->Sym == '&';

  if (!hasSecond) {
    auto *unexpected = secondToken;
    const int fallbackLine = lex::tokenLine(firstToken);
    const int line = lex::tokenLine(unexpected, fallbackLine);
    const std::string suffix = context.empty() ? "" : " " + context;
    const std::string found = unexpected == nullptr
                                  ? "end of input"
                                  : "`" + tokenToSource(unexpected) + "`";
    throw err::Exception("Line: " + std::to_string(line) +
                         " Expected a second `&` to complete `&&`" + suffix +
                         "; got " + found);
  }

  tokens.pop();
  tokens.pop();
  return true;
}

void parse::Parser::requireDoubleAmpersand(
    links::LinkedList<lex::Token *> &tokens, const std::string &context) {
  auto *firstToken = tokens.peek();
  if (consumeDoubleAmpersandIfPresent(tokens, context))
    return;

  const int line = lex::tokenLine(firstToken);
  const std::string suffix = context.empty() ? "" : " " + context;
  const std::string found = firstToken == nullptr
                                ? "end of input"
                                : "`" + tokenToSource(firstToken) + "`";
  throw err::Exception("Line: " + std::to_string(line) + " Expected `&&`" +
                       suffix + "; got " + found);
}

void parse::Parser::pushAsyncContext(bool isAsync) {
  impl->asyncContexts.push_back(isAsync);
}

void parse::Parser::popAsyncContext() {
  if (!impl->asyncContexts.empty())
    impl->asyncContexts.pop_back();
}

bool parse::Parser::inAsyncContext() const {
  return !impl->asyncContexts.empty() && impl->asyncContexts.back();
}

links::LinkedList<ast::Expr *>
parse::Parser::parseCallArgsList(links::LinkedList<lex::Token *> &tokens) {
  return impl->parseCallArgsList(tokens);
}

ast::Statement *
parse::Parser::parseArgs(links::LinkedList<lex::Token *> &tokens, char delimn,
                         char close, std::vector<ast::Type> &types,
                         int &requiered, std::vector<bool> &mutability,
                         std::vector<int> &optConvertionIndices,
                         std::vector<bool> &readOnly, bool forEach) {
  return impl->parseArgs(tokens, delimn, close, types, requiered, mutability,
                         optConvertionIndices, readOnly, forEach);
}

ast::Statement *
parse::Parser::parseArgs(links::LinkedList<lex::Token *> &tokens, char delimn,
                         char close, std::vector<ast::Type> &types,
                         int &requiered, std::vector<bool> &mutability,
                         std::vector<int> &optConvertionIndices,
                         std::vector<bool> &readOnly) {
  return impl->parseArgs(tokens, delimn, close, types, requiered, mutability,
                         optConvertionIndices, readOnly);
}

void parse::Parser::addType(std::string name, asmc::OpType opType,
                            asmc::Size size, bool unique) {
  impl->addType(std::move(name), opType, size, false, unique);
}

void parse::Parser::addType(std::string name, asmc::OpType opType,
                            asmc::Size size, bool isGeneric, bool unique) {
  impl->addType(std::move(name), opType, size, isGeneric, unique);
}

ast::Type
parse::Parser::parseFPointerType(links::LinkedList<lex::Token *> &tokens,
                                 const std::string typeName) {
  return impl->parseFPointerType(tokens, typeName);
}

ast::ConditionalExpr *
parse::Parser::parseCondition(links::LinkedList<lex::Token *> &tokens) {
  return impl->parseCondition(tokens);
}

std::vector<std::string>
parse::Parser::parseTemplateTypeList(links::LinkedList<lex::Token *> &tokens,
                                     int lineCount) {
  return impl->parseTemplateTypeList(tokens, lineCount);
}

ast::When
parse::Parser::parseWhenClause(links::LinkedList<lex::Token *> &tokens,
                               int lineCount) {
  return impl->parseWhenClause(tokens, lineCount);
}

links::SLinkedList<ast::Type, std::string> &parse::Parser::getTypeList() {
  return impl->typeList;
}

const links::SLinkedList<ast::Type, std::string> &
parse::Parser::getTypeList() const {
  return impl->typeList;
}

ast::Statement &parse::Parser::getOutput() { return impl->Output; }

const ast::Statement &parse::Parser::getOutput() const { return impl->Output; }

int parse::Parser::getMutability() const { return impl->mutability; }

void parse::Parser::setMutability(int value) { impl->mutability = value; }

void parse::Parser::setModuleInfo(const std::string &moduleId,
                                  const std::string &fileDir) {
  impl->moduleId = moduleId;
  impl->fileDir = fileDir;
}

const std::string &parse::Parser::moduleId() const { return impl->moduleId; }

std::string parse::Parser::declarationModuleId() const {
  // Declarations spliced in from a stdlib head file belong to the
  // shared prelude, not to whichever file included them.
  if (currentDeclGenerated)
    return "prelude";
  return impl->moduleId;
}

const std::string &parse::Parser::fileDir() const { return impl->fileDir; }

void parse::Parser::addClassBinding(const std::string &writtenKey,
                                    const std::string &bareName,
                                    const std::string &qualified,
                                    const std::string &readableModule) {
  Impl::ClassBinding binding{qualified, readableModule};
  const auto dot = writtenKey.find('.');
  if (dot != std::string::npos) {
    impl->aliasBindings[writtenKey] = binding;
    impl->importAliases.insert(writtenKey.substr(0, dot));
  } else {
    auto &list = impl->bareBindings[bareName];
    for (const auto &existing : list)
      if (existing.qualified == qualified)
        return;
    list.push_back(binding);
  }
}

bool parse::Parser::isImportAlias(const std::string &name) const {
  return impl->importAliases.count(name) != 0;
}

std::string
parse::Parser::extendDottedTypeName(links::LinkedList<lex::Token *> &tokens,
                                    const std::string &first) {
  return impl->extendDottedName(tokens, first);
}

namespace parse {
// Implemented in TypeResolve.cpp: rewrites every written type name in a
// parsed file to its qualified class identity via this parser's
// bindings.
void resolveFileTypesWalk(Parser &parser, ast::Statement *root);
} // namespace parse

void parse::Parser::resolveFileTypes(ast::Statement *root) {
  parse::resolveFileTypesWalk(*this, root);
}

std::string parse::Parser::resolveWrittenType(const std::string &written,
                                              int line) {
  return impl->resolveWrittenType(written, line);
}

void parse::Parser::checkBareTypeUse(const std::string &name, int line) {
  impl->checkBareTypeUse(name, line);
}
