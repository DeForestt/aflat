#include "Parser/AST/Statements/Enum.hpp"

#include "CodeGenerator/CodeGenerator.hpp"
#include "ModuleId.hpp"
#include "Parser/Parser.hpp"

namespace ast {
/**
 * @brief Construct a new Enum object
 *
 * @param tokens
 * @param parser
 */
Enum::Enum(links::LinkedList<lex::Token *> &tokens, parse::Parser &parser) {
  this->logicalLine = lex::tokenLine(tokens.peek());
  if (dynamic_cast<lex::LObj *>(tokens.peek()) != nullptr) {
    auto ident = *dynamic_cast<lex::LObj *>(tokens.pop());
    this->Ident = ident.meta;
  } else
    throw err::Exception(
        "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
        " enum needs Ident");

  lex::OpSym *op = dynamic_cast<lex::OpSym *>(tokens.peek());
  if (!op || op->Sym != '{')
    throw err::Exception(
        "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
        " Unopened Enum");

  tokens.pop();

  while (dynamic_cast<lex::LObj *>(tokens.peek()) != nullptr) {
    auto ident = *dynamic_cast<lex::LObj *>(tokens.pop());
    this->values.push_back(ident.meta);
    op = dynamic_cast<lex::OpSym *>(tokens.peek());
    if (op && op->Sym == ',')
      tokens.pop();
  };

  op = dynamic_cast<lex::OpSym *>(tokens.peek());
  if (!op || op->Sym != '}')
    throw err::Exception(
        "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
        " Unclosed Enum");
  tokens.pop();
  this->moduleId = parser.declarationModuleId();
  const std::string qualified =
      moduleid::qualifiedClassName(this->moduleId, this->Ident);
  ast::Type entry(qualified, asmc::DWord);
  entry.keyName = this->Ident;
  parser.getTypeList() << entry;
  parser.addClassBinding(this->Ident, this->Ident, qualified, this->moduleId);
}

gen::GenerationResult const Enum::generate(gen::CodeGenerator &generator) {
  gen::Enum *type = new gen::Enum();
  type->Ident = moduleid::qualifiedClassName(this->moduleId, this->Ident);
  int i = 0;
  for (std::string s : this->values)
    type->values << gen::Enum::EnumValue(s, i++);

  generator.typeList().push(type);
  return {asmc::File(), std::nullopt};
}
} // namespace ast
