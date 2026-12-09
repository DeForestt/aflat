#include <filesystem>
#include <unordered_map>

#include "CodeGenerator/CodeGenerator.hpp"
#include "CodeGenerator/MockCodeGenerator.hpp"
#include "Parser/Parser.hpp"
#include "Scanner.hpp"
#include "catch.hpp"

TEST_CASE("Parser parses when clauses", "[parser][when]") {
  lex::Lexer l;
  auto tokens =
      l.Scan("when (T is dynamic and T has toString) fn foo() -> int {};", 1);
  tokens.invert();
  parse::Parser p;
  ast::Statement *stmt = p.parseStmt(tokens);
  auto *seq = dynamic_cast<ast::Sequence *>(stmt);
  REQUIRE(seq != nullptr);
  auto *func = dynamic_cast<ast::Function *>(seq->Statement1);
  REQUIRE(func != nullptr);
  REQUIRE(func->when.has_value());
  REQUIRE(func->when->predicates.size() == 2);
  CHECK(func->when->predicates[0].typeName == "T");
  CHECK(func->when->predicates[0].op == ast::WhenOperator::IS);
  CHECK(func->when->predicates[0].ident == "dynamic");
  CHECK(func->when->predicates[0].negated == false);
  CHECK(func->when->predicates[0].join == ast::WhenJoiner::AND);
  CHECK(func->when->predicates[1].typeName == "T");
  CHECK(func->when->predicates[1].op == ast::WhenOperator::HAS);
  CHECK(func->when->predicates[1].ident == "toString");
  CHECK(func->when->predicates[1].negated == false);
}

TEST_CASE("Parser parses when clauses with or", "[parser][when]") {
  lex::Lexer l;
  auto tokens =
      l.Scan("when (T is dynamic or T has toString) fn foo() -> int {};", 1);
  tokens.invert();
  parse::Parser p;
  ast::Statement *stmt = p.parseStmt(tokens);
  auto *seq = dynamic_cast<ast::Sequence *>(stmt);
  REQUIRE(seq != nullptr);
  auto *func = dynamic_cast<ast::Function *>(seq->Statement1);
  REQUIRE(func != nullptr);
  REQUIRE(func->when.has_value());
  REQUIRE(func->when->predicates.size() == 2);
  CHECK(func->when->predicates[0].join == ast::WhenJoiner::OR);
}

TEST_CASE("when resolution checks primitive", "[when][resolution]") {
  parse::Parser p;
  gen::CodeGenerator gen("mod", p, "",
                         std::filesystem::current_path().string());

  ast::When w;
  ast::WhenPredicat pred;
  pred.op = ast::WhenOperator::IS;
  pred.typeName = "int";
  pred.ident = "primitive";
  pred.negated = false;
  w.predicates.push_back(pred);
  CHECK(gen.whenSatisfied(w));

  w.predicates[0].typeName = "Foo";
  CHECK_FALSE(gen.whenSatisfied(w));

  ast::WhenPredicat pred2;
  pred2.op = ast::WhenOperator::IS;
  pred2.typeName = "int";
  pred2.ident = "primitive";
  pred2.negated = false;
  w.predicates[0].join = ast::WhenJoiner::OR;
  w.predicates.push_back(pred2);
  CHECK(gen.whenSatisfied(w));
}

TEST_CASE("when resolution checks unique", "[when][resolution]") {
  parse::Parser p;
  test::mockGen::CodeGenerator gen("mod", p, "",
                                   std::filesystem::current_path().string());

  auto foo = new gen::Class();
  foo->Ident = "Foo";
  foo->uniqueType = true;
  gen.addType(foo);

  ast::When w;
  ast::WhenPredicat pred;
  pred.op = ast::WhenOperator::IS;
  pred.typeName = "Foo";
  pred.ident = "unique";
  pred.negated = false;
  w.predicates.push_back(pred);
  CHECK(gen.whenSatisfied(w));

  w.predicates[0].typeName = "int";
  CHECK_FALSE(gen.whenSatisfied(w));

  w.predicates[0].negated = true;
  CHECK(gen.whenSatisfied(w));
}

TEST_CASE("parser registers object type", "[parser][types]") {
  parse::Parser p;

  CHECK(p.getTypeList()["object"] != nullptr);
}

TEST_CASE("statement-level when guards only the prefixed statement",
          "[parser][when]") {
  lex::Lexer l;
  auto tokens = l.Scan("when (T is adr) af_free(value); other();", 1);
  tokens.invert();
  parse::Parser p;
  ast::Statement *stmt = p.parseStmt(tokens);
  REQUIRE(stmt != nullptr);

  // Walk the statement tree collecting calls and sequences. The clause
  // must sit on the af_free call itself; a clause left on a Sequence
  // would gate every following statement on the same predicates.
  ast::Call *guarded = nullptr;
  ast::Call *following = nullptr;
  bool sequenceCarriesWhen = false;
  std::function<void(ast::Statement *)> walk = [&](ast::Statement *node) {
    if (node == nullptr)
      return;
    if (auto *seq = dynamic_cast<ast::Sequence *>(node)) {
      if (seq->when.has_value())
        sequenceCarriesWhen = true;
      walk(seq->Statement1);
      walk(seq->Statement2);
    } else if (auto *call = dynamic_cast<ast::Call *>(node)) {
      if (call->ident == "af_free")
        guarded = call;
      if (call->ident == "other")
        following = call;
    }
  };
  walk(stmt);

  REQUIRE(guarded != nullptr);
  REQUIRE(following != nullptr);
  CHECK_FALSE(sequenceCarriesWhen);
  REQUIRE(guarded->when.has_value());
  REQUIRE(guarded->when->predicates.size() == 1);
  CHECK(guarded->when->predicates[0].typeName == "T");
  CHECK(guarded->when->predicates[0].ident == "adr");
  CHECK_FALSE(following->when.has_value());
}

TEST_CASE("when signs parses and checks the ancestor chain",
          "[when][resolution]") {
  lex::Lexer lexer;
  auto tokens = lexer.Scan("when (T signs Base) fn foo() -> int {};", 1);
  tokens.invert();
  parse::Parser parser;
  auto *seq = dynamic_cast<ast::Sequence *>(parser.parseStmt(tokens));
  REQUIRE(seq != nullptr);
  auto *func = dynamic_cast<ast::Function *>(seq->Statement1);
  REQUIRE(func != nullptr);
  REQUIRE(func->when.has_value());
  auto &pred = func->when->predicates[0];
  CHECK(pred.op == ast::WhenOperator::SIGNS);
  CHECK(pred.ident == "Base");
  func->replaceTypes({{"T", "Child"}, {"Base", "OtherBase"}});
  CHECK(pred.typeName == "Child");
  CHECK(pred.ident == "OtherBase");
  pred.ident = "Base";

  test::mockGen::CodeGenerator gen("mod", parser, "",
                                   std::filesystem::current_path().string());
  auto *base = new gen::Class();
  base->Ident = "Base";
  auto *child = new gen::Class();
  child->Ident = "Child";
  child->parent = base;
  auto *grandchild = new gen::Class();
  grandchild->Ident = "Grandchild";
  grandchild->parent = child;
  auto *unrelated = new gen::Class();
  unrelated->Ident = "Unrelated";
  gen.addType(base);
  gen.addType(child);
  gen.addType(grandchild);
  gen.addType(unrelated);

  pred.typeName = "Child";
  CHECK(gen.whenSatisfied(*func->when));
  pred.typeName = "Grandchild";
  CHECK(gen.whenSatisfied(*func->when));
  pred.typeName = "Base";
  CHECK_FALSE(gen.whenSatisfied(*func->when));
  pred.typeName = "Unrelated";
  CHECK_FALSE(gen.whenSatisfied(*func->when));
  pred.typeName = "int";
  CHECK_FALSE(gen.whenSatisfied(*func->when));
  pred.typeName = "Child";
  pred.ident = "Unknown";
  CHECK_FALSE(gen.whenSatisfied(*func->when));
}
