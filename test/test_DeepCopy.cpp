#include "Parser/AST.hpp"
#include "Parser/AST/Expressions/Bubble.hpp"
#include "Parser/AST/Expressions/List.hpp"
#include "Parser/AST/Statements/Match.hpp"
#include "Parser/Parser.hpp"
#include "Scanner.hpp"
#include "catch.hpp"

TEST_CASE("deepCopy clones statements", "[deepcopy]") {
  lex::Lexer l;
  parse::Parser p;
  auto tokens = l.Scan("return 1;");
  tokens.invert();
  ast::Statement *stmt = p.parseStmt(tokens, true);
  auto *ret = dynamic_cast<ast::Return *>(stmt);
  REQUIRE(ret != nullptr);

  ast::Statement *copyStmt = ast::deepCopy(stmt);
  auto *retCopy = dynamic_cast<ast::Return *>(copyStmt);
  REQUIRE(retCopy != nullptr);
  REQUIRE(retCopy != ret);
  auto *origInt = dynamic_cast<ast::IntLiteral *>(ret->expr);
  auto *copyInt = dynamic_cast<ast::IntLiteral *>(retCopy->expr);
  REQUIRE(origInt != nullptr);
  REQUIRE(copyInt != nullptr);
  REQUIRE(copyInt->val == origInt->val);
  copyInt->val = 2;
  CHECK(origInt->val == 1);
}

TEST_CASE("deepCopy preserves implicit match resolver returns", "[deepcopy]") {
  ast::Return original;
  auto *value = new ast::IntLiteral();
  value->val = 1;
  original.expr = value;
  original.implicit = true;
  original.resolver = true;

  auto *copy = dynamic_cast<ast::Return *>(ast::deepCopy(&original));

  REQUIRE(copy != nullptr);
  CHECK(copy->implicit);
  CHECK(copy->resolver);
}

TEST_CASE("deepCopy clones foreach statements", "[deepcopy]") {
  lex::Lexer l;
  parse::Parser p;
  auto tokens = l.Scan("foreach v in items { print(v); };");
  tokens.invert();
  ast::Statement *stmt = p.parseStmt(tokens, true);
  auto *foreachStmt = dynamic_cast<ast::ForEach *>(stmt);
  REQUIRE(foreachStmt != nullptr);

  ast::Statement *copyStmt = ast::deepCopy(stmt);
  auto *foreachCopy = dynamic_cast<ast::ForEach *>(copyStmt);
  REQUIRE(foreachCopy != nullptr);
  REQUIRE(foreachCopy != foreachStmt);
  REQUIRE(foreachCopy->binding_identifier == foreachStmt->binding_identifier);
  REQUIRE(foreachCopy->implementation != nullptr);
  REQUIRE(foreachCopy->implementation != foreachStmt->implementation);
  REQUIRE(foreachCopy->iterator != nullptr);
  REQUIRE(foreachCopy->iterator != foreachStmt->iterator);
  REQUIRE(foreachCopy->cooperative == foreachStmt->cooperative);
}

TEST_CASE("parser marks async foreach as cooperative", "[parser][foreach]") {
  lex::Lexer lexer;
  parse::Parser parser;
  auto tokens = lexer.Scan("async foreach value in items { use(value); };");
  tokens.invert();

  auto *statement = parser.parseStmt(tokens, true);
  auto *foreachStmt = dynamic_cast<ast::ForEach *>(statement);

  REQUIRE(foreachStmt != nullptr);
  REQUIRE(foreachStmt->cooperative);
}

TEST_CASE("deepCopy clones list literals in call extensions", "[deepcopy]") {
  lex::Lexer l;
  parse::Parser p;
  auto tokens = l.Scan("new Builder().with_items([1, 2]);");
  tokens.invert();
  ast::Expr *expr = p.parseExpr(tokens);
  auto *newExpr = dynamic_cast<ast::NewExpr *>(expr);
  REQUIRE(newExpr != nullptr);
  auto *extension = dynamic_cast<ast::CallExpr *>(newExpr->extention);
  REQUIRE(extension != nullptr);
  REQUIRE(extension->call->Args.count == 1);

  ast::Statement *copyStmt = ast::deepCopy(extension);
  auto *copy = dynamic_cast<ast::CallExpr *>(copyStmt);
  REQUIRE(copy != nullptr);
  REQUIRE(copy != extension);
  REQUIRE(copy->call != nullptr);
  REQUIRE(copy->call != extension->call);
  REQUIRE(copy->call->Args.count == 1);
  auto *copiedList = dynamic_cast<ast::List *>(copy->call->Args.get(0));
  REQUIRE(copiedList != nullptr);
  REQUIRE(copiedList != extension->call->Args.get(0));
  REQUIRE(copiedList->items.size() == 2);
}

TEST_CASE("deepCopy clones bubble expressions in call extensions",
          "[deepcopy][bubble]") {
  lex::Lexer l;
  parse::Parser p;
  auto tokens = l.Scan("value.get(\"name\").toResult(\"missing\")!");
  tokens.invert();
  auto *expr = p.parseExpr(tokens);
  auto *current = expr;
  while (current != nullptr && dynamic_cast<ast::Bubble *>(current) == nullptr)
    current = current->extention;
  auto *bubble = dynamic_cast<ast::Bubble *>(current);
  REQUIRE(bubble != nullptr);

  auto *copy = dynamic_cast<ast::Bubble *>(ast::deepCopy(bubble));
  REQUIRE(copy != nullptr);
  REQUIRE(copy != bubble);
  REQUIRE(copy->expr != bubble->expr);
  auto *toResult = dynamic_cast<ast::CallExpr *>(copy->expr);
  REQUIRE(toResult != nullptr);
  CHECK(toResult->call->ident == "toResult");
}

TEST_CASE("replaceTypes descends into match case bodies", "[generics][match]") {
  auto *constructor = new ast::UnionConstructor(
      ast::Type("result", asmc::QWord), "Ok", new ast::Var(), true, {"T"});
  auto *returnStmt = new ast::Return();
  returnStmt->expr = constructor;

  ast::Match match;
  match.returns = ast::Type("result<T>", asmc::QWord);
  match.cases.emplace_back(ast::Match::Pattern("Some", "value"), returnStmt);

  match.replaceTypes({{"T", "JSON"}});

  CHECK(match.returns.typeName == "result<JSON>");
  REQUIRE(constructor->templateTypes.size() == 1);
  CHECK(constructor->templateTypes[0] == "JSON");
}

TEST_CASE("replaceTypes descends into bubble expressions",
          "[generics][bubble]") {
  auto *constructor = new ast::UnionConstructor(
      ast::Type("result", asmc::QWord), "Ok", new ast::Var(), true, {"T"});
  ast::Bubble bubble(constructor);

  bubble.replaceTypes({{"T", "JSON"}});

  REQUIRE(constructor->templateTypes.size() == 1);
  CHECK(constructor->templateTypes[0] == "JSON");
}

TEST_CASE("deepCopy preserves statement-level when guards", "[deepcopy]") {
  lex::Lexer l;
  parse::Parser p;
  auto tokens = l.Scan("when (T is adr) af_free(value); other();");
  tokens.invert();
  ast::Statement *stmt = p.parseStmt(tokens);
  REQUIRE(stmt != nullptr);

  ast::Statement *copyStmt = ast::deepCopy(stmt);
  REQUIRE(copyStmt != nullptr);

  ast::Call *guarded = nullptr;
  ast::Call *following = nullptr;
  std::function<void(ast::Statement *)> walk =
      [&](ast::Statement *node) {
        if (node == nullptr)
          return;
        if (auto *seq = dynamic_cast<ast::Sequence *>(node)) {
          walk(seq->Statement1);
          walk(seq->Statement2);
        } else if (auto *call = dynamic_cast<ast::Call *>(node)) {
          if (call->ident == "af_free")
            guarded = call;
          if (call->ident == "other")
            following = call;
        }
      };
  walk(copyStmt);

  REQUIRE(guarded != nullptr);
  REQUIRE(following != nullptr);
  REQUIRE(guarded->when.has_value());
  REQUIRE(guarded->when->predicates.size() == 1);
  CHECK(guarded->when->predicates[0].typeName == "T");
  CHECK(guarded->when->predicates[0].ident == "adr");
  CHECK_FALSE(following->when.has_value());
}

TEST_CASE("deepCopy preserves when on sequences and returns", "[deepcopy]") {
  ast::When when;
  ast::WhenPredicat pred;
  pred.op = ast::WhenOperator::IS;
  pred.typeName = "T";
  pred.ident = "adr";
  pred.negated = false;
  when.predicates.push_back(pred);

  ast::Sequence seq;
  seq.when = when;
  ast::Call left;
  left.ident = "af_free";
  ast::Call right;
  right.ident = "other";
  seq.Statement1 = &left;
  seq.Statement2 = &right;
  auto *seqCopy = dynamic_cast<ast::Sequence *>(ast::deepCopy(&seq));
  REQUIRE(seqCopy != nullptr);
  REQUIRE(seqCopy->when.has_value());
  CHECK(seqCopy->when->predicates[0].ident == "adr");

  ast::Return ret;
  ret.when = when;
  ast::IntLiteral value;
  value.val = 1;
  ret.expr = &value;
  auto *retCopy = dynamic_cast<ast::Return *>(ast::deepCopy(&ret));
  REQUIRE(retCopy != nullptr);
  REQUIRE(retCopy->when.has_value());
  CHECK(retCopy->when->predicates[0].ident == "adr");
}
