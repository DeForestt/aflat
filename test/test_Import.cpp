#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <unordered_map>

#include "CodeGenerator/MockCodeGenerator.hpp"
#include "CodeGenerator/Utils.hpp"
#include "Configs.hpp"
#include "Parser/Lower.hpp"
#include "Parser/Parser.hpp"
#include "PreProcessor.hpp"
#include "Scanner.hpp"
#include "catch.hpp"

bool build(std::string path, std::string output, cfg::Mutability mutability,
           bool debug);

TEST_CASE("global definitions refine ABI-only forward declarations",
          "[imports][overloads]") {
  ast::StatementAllocationScope allocations;
  lex::Lexer lexer;
  auto tokens = lexer.Scan("adr refine(adr value);\n"
                           "int refine(int value) { return value; };\n");
  tokens.invert();
  parse::Parser parser;
  auto *root = parser.parseStmt(tokens);
  test::mockGen::CodeGenerator generator("mod", parser, "");
  REQUIRE_NOTHROW(generator.GenSTMT(root));
  REQUIRE(generator.nameTable()["refine"] != nullptr);
  CHECK(generator.nameTable()["refine"]->type.typeName == "int");
  CHECK(generator.nameTable()["refine_ovl1"] == nullptr);
}

TEST_CASE("class sizes remain available beside matching namespace aliases",
          "[imports][generics]") {
  ast::StatementAllocationScope allocations;
  std::ofstream module("SizeAlias.af");
  module << "class SizeAlias { int value = 1; fn init() -> Self { return my; "
            "}; };\n"
            "export fn value() -> int { return 1; };\n";
  module.close();
  lex::Lexer lexer;
  auto tokens = lexer.Scan(
      "import SizeAlias, {value} from \"./SizeAlias\" under SizeAlias;\n"
      "fn size() -> int { return SizeAlias; };\n");
  tokens.invert();
  parse::Parser parser;
  auto *root = parser.parseStmt(tokens);
  test::mockGen::CodeGenerator generator(
      "mod", parser, "", std::filesystem::current_path().string());
  REQUIRE_NOTHROW(generator.GenSTMT(root));
  REQUIRE_FALSE(generator.hasError());
  std::remove("SizeAlias.af");
}

TEST_CASE("imported constructor overloads preserve ownership and arity",
          "[imports][overloads]") {
  ast::StatementAllocationScope allocations;
  std::ofstream module("OverloadedConstructors.af");
  module << "unique class Payload {};\n"
            "unique class Choices {\n"
            "fn init(const adr value) -> Self { return my; };\n"
            "fn init(const Payload &&value) -> Self { return my; };\n"
            "fn init(const Payload value) -> Self { return my; };\n"
            "fn init(const Payload value, const Payload &&second) -> Self { "
            "return my; };\n"
            "};\n";
  module.close();
  lex::Lexer lexer;
  auto tokens = lexer.Scan("import Choices from \"./OverloadedConstructors\";");
  tokens.invert();
  parse::Parser parser;
  auto *root = parser.parseStmt(tokens);
  test::mockGen::CodeGenerator generator(
      "mod", parser, "", std::filesystem::current_path().string());
  REQUIRE_NOTHROW(generator.GenSTMT(root));
  auto entry = generator.findTypeByBareName("Choices");
  REQUIRE(entry != nullptr);
  auto *type = dynamic_cast<gen::Class *>(*entry);
  REQUIRE(type != nullptr);
  for (const auto &name : {"init", "init_ovl1", "init_ovl2", "init_ovl3"})
    REQUIRE(type->publicNameTable[name] != nullptr);
  CHECK(type->publicNameTable["init"]->argTypes[0].typeName == "adr");
  CHECK(type->publicNameTable["init_ovl1"]->argTypes[0].isRvalue);
  CHECK_FALSE(type->publicNameTable["init_ovl2"]->argTypes[0].isRvalue);
  CHECK(type->publicNameTable["init_ovl3"]->argTypes.size() == 2);
  std::remove("OverloadedConstructors.af");
}

TEST_CASE("repeated complete class imports do not clone module bodies",
          "[imports][memory]") {
  ast::StatementAllocationScope allocations;
  std::ofstream module("RepeatedClassImport.af");
  module << "class Plain { int value = 0; };\n"
            "types(T) class Box { T value; };\n";
  module.close();
  lex::Lexer lexer;
  auto tokens = lexer.Scan("import Plain, Box from \"./RepeatedClassImport\";");
  tokens.invert();
  parse::Parser parser;
  auto *root = parser.parseStmt(tokens);
  auto *sequence = dynamic_cast<ast::Sequence *>(root);
  REQUIRE(sequence != nullptr);
  auto *import = dynamic_cast<ast::Import *>(sequence->Statement1);
  REQUIRE(import != nullptr);
  test::mockGen::CodeGenerator generator(
      "mod", parser, "", std::filesystem::current_path().string());
  REQUIRE_NOTHROW(import->generateClasses(generator));
  auto *plain = *generator.findTypeByBareName("Plain");
  auto genericByBareName = [&generator](const std::string &bare) {
    ast::Class *found = nullptr;
    for (const auto &[key, value] : generator.genericTypes()) {
      if (value != nullptr && key.substr(key.find_last_of('$') + 1) == bare)
        found = value;
    }
    return found;
  };
  auto *box = genericByBareName("Box");
  REQUIRE(box != nullptr);
  const auto before = (new ast::Statement)->allocationIndex;
  for (int i = 0; i < 10; ++i)
    REQUIRE_NOTHROW(import->generateClasses(generator));
  REQUIRE((new ast::Statement)->allocationIndex == before + 1);
  REQUIRE(*generator.findTypeByBareName("Plain") == plain);
  REQUIRE(genericByBareName("Box") == box);
  REQUIRE_FALSE(generator.completedClassImports().empty());
  const auto imports = generator.completedClassImports();
  generator.pushEnv();
  REQUIRE(generator.completedClassImports().empty());
  REQUIRE_NOTHROW(import->generateClasses(generator));
  REQUIRE(generator.completedClassImports() == imports);
  generator.popEnv();
  REQUIRE(generator.completedClassImports() == imports);
  std::remove("RepeatedClassImport.af");
}

TEST_CASE("Parser handles mixed import of classes and functions", "[parser]") {
  lex::Lexer l;
  PreProcessor pp;
  auto code = pp.PreProcess("import Foo, {bar} from \"Mod\" under m;", "", "");
  auto tokens = l.Scan(code);
  tokens.invert();
  parse::Parser p;
  ast::Statement *stmt = p.parseStmt(tokens);
  auto *seq = dynamic_cast<ast::Sequence *>(stmt);
  REQUIRE(seq != nullptr);
  auto *imp = dynamic_cast<ast::Import *>(seq->Statement1);
  REQUIRE(imp != nullptr);
  REQUIRE(imp->hasClasses);
  REQUIRE(imp->hasFunctions);
  REQUIRE(imp->imports.size() == 2);
  REQUIRE(imp->imports[0] == "Foo");
  REQUIRE(imp->imports[1] == "bar");
}

TEST_CASE("ImportsOnly emits functions in mixed import", "[codegen]") {
  std::ofstream mod("Temp.af");
  mod << "class Foo {}\n";
  mod << "export int bar() { return 0; };\n";
  mod.close();

  lex::Lexer l;
  PreProcessor pp;
  auto code =
      pp.PreProcess("import Foo, {bar} from \"./Temp\" under m;", "", "");
  auto tokens = l.Scan(code);
  tokens.invert();
  parse::Parser p;
  ast::Statement *stmt = p.parseStmt(tokens);
  auto *seq = dynamic_cast<ast::Sequence *>(stmt);
  REQUIRE(seq != nullptr);
  auto *imp = dynamic_cast<ast::Import *>(seq->Statement1);
  REQUIRE(imp != nullptr);

  test::mockGen::CodeGenerator gen("mod", p, "",
                                   std::filesystem::current_path().string());
  gen.ImportsOnly(imp);

  REQUIRE(gen.includedClasses().contains("Temp::Foo"));
  REQUIRE(gen.includedClasses().contains("Temp::bar"));
  REQUIRE(gen.nameSpaceTable().contains("m"));

  std::remove("Temp.af");
}

TEST_CASE("Generic class instantiation sees private module imports",
          "[imports][generics]") {
  namespace fs = std::filesystem;
  fs::create_directories("tmp/template_imports");

  std::ofstream mod("tmp/template_imports/TemplateWrapper.af");
  mod << ".needs <std>\n";
  mod << "import vector from \"Collections/Vector\";\n";
  mod << "types(T)\n";
  mod << "class Helper {\n";
  mod << "  T value = value;\n";
  mod << "  fn init(T value) -> Self { return my; };\n";
  mod << "  fn toString() -> string { return `Helper({my.value})`; };\n";
  mod << "};\n";
  mod << "types(T)\n";
  mod << "class Wrapper {\n";
  mod << "  vector::<Helper::<T>> values = new vector::<Helper::<T>>();\n";
  mod << "  fn init() -> Self { return my; };\n";
  mod << "  fn add(T value) -> loan Self {\n";
  mod << "    my.values.push_back(new Helper::<T>(value));\n";
  mod << "    return my;\n";
  mod << "  };\n";
  mod << "};\n";
  mod.close();

  std::ofstream use("tmp/template_imports/UseWrapper.af");
  use << ".needs <std>\n";
  use << "import Wrapper from \"./TemplateWrapper\";\n";
  use << "fn main() -> int {\n";
  use << "  const let wrapper = new Wrapper::<int>();\n";
  use << "  wrapper.add(7);\n";
  use << "  return 0;\n";
  use << "};\n";
  use.close();

  const bool result = build("tmp/template_imports/UseWrapper.af",
                            "tmp/template_imports/UseWrapper.s",
                            cfg::Mutability::Strict, false);

  fs::remove_all("tmp/template_imports");
  REQUIRE(result);
}

TEST_CASE("Imported class materializes module-local layout dependencies",
          "[imports][classes][generics]") {
  namespace fs = std::filesystem;
  fs::create_directories("tmp/import_layout_dependencies");

  std::ofstream mod("tmp/import_layout_dependencies/Serializable.af");
  mod << ".needs <std>\n";
  mod << "import vector from \"Collections/Vector\";\n";
  mod << "class PropertyRef {\n";
  mod << "  int value = value;\n";
  mod << "  fn init(int value) -> Self { return my; };\n";
  mod << "};\n";
  mod << "class Serializable {\n";
  mod << "  contract { vector::<PropertyRef> fields = []; };\n";
  mod << "  fn init() -> Self { return my; };\n";
  mod << "};\n";
  mod.close();

  std::ofstream use("tmp/import_layout_dependencies/Use.af");
  use << ".needs <std>\n";
  use << "import Serializable from \"./Serializable\";\n";
  use << "class Model signs Serializable {\n";
  use << "  fn init() -> Self { return my; };\n";
  use << "};\n";
  use << "fn main() -> int {\n";
  use << "  const let model = new Model();\n";
  use << "  return 0;\n";
  use << "};\n";
  use.close();

  const bool result = build("tmp/import_layout_dependencies/Use.af",
                            "tmp/import_layout_dependencies/Use.s",
                            cfg::Mutability::Strict, false);

  fs::remove_all("tmp/import_layout_dependencies");
  REQUIRE(result);
}

TEST_CASE("JSON field accepts an imported serializable contract signer",
          "[imports][contracts][json]") {
  namespace fs = std::filesystem;
  fs::create_directories("tmp/json_field_contract");
  std::ofstream source("tmp/json_field_contract/Use.af");
  source << R"(
.needs <std>
import JsonSerializable from "JSON/Property";
import json_field, TypedJsonProperty from "JSON/Property/Fields";
class MintKeyResponse signs JsonSerializable {
  @json_field
  adr key = "";
  fn init() -> Self { return my; };
};
fn main() -> int {
  const let response = new MintKeyResponse();
  return 0;
};
)";
  source.close();

  const bool result =
      build("tmp/json_field_contract/Use.af", "tmp/json_field_contract/Use.s",
            cfg::Mutability::Strict, false);
  fs::remove_all("tmp/json_field_contract");
  REQUIRE(result);
}

TEST_CASE("Imported generic class keeps defining module namespace aliases",
          "[imports][generics][namespaces]") {
  namespace fs = std::filesystem;
  fs::create_directories("tmp/template_namespace_imports");

  std::ofstream helpers("tmp/template_namespace_imports/Helpers.af");
  helpers << "export int bump(int value) { return value + 1; };\n";
  helpers.close();

  std::ofstream mod("tmp/template_namespace_imports/TemplateWrapper.af");
  mod << ".needs <std>\n";
  mod << "import {bump} from \"./Helpers\" under helper;\n";
  mod << "types(T)\n";
  mod << "class Wrapper {\n";
  mod << "  T value = value;\n";
  mod << "  fn init(T value) -> Self { return my; };\n";
  mod << "  when (T is int)\n";
  mod << "  fn bumped() -> int {\n";
  mod << "    return helper.bump(my.value);\n";
  mod << "  };\n";
  mod << "};\n";
  mod.close();

  std::ofstream use("tmp/template_namespace_imports/UseWrapper.af");
  use << ".needs <std>\n";
  use << "import Wrapper from \"./TemplateWrapper\";\n";
  use << "fn main() -> int {\n";
  use << "  const let wrapper = new Wrapper::<int>(41);\n";
  use << "  return wrapper.bumped();\n";
  use << "};\n";
  use.close();

  const bool result = build("tmp/template_namespace_imports/UseWrapper.af",
                            "tmp/template_namespace_imports/UseWrapper.s",
                            cfg::Mutability::Strict, false);

  fs::remove_all("tmp/template_namespace_imports");
  REQUIRE(result);
}

TEST_CASE("Mixed imports preload class definitions", "[imports]") {
  std::ofstream base("MixedBase.af");
  base << "class Base {}\n";
  base << "export int helper() { return 0; };\n";
  base.close();

  std::ofstream child("MixedChild.af");
  child << "import Base, {helper} from \"./MixedBase\";\n";
  child << "class Derived signs Base {\n";
  child << "  Derived init() { return my; };\n";
  child << "};\n";
  child.close();

  lex::Lexer l;
  PreProcessor pp;
  auto code = pp.PreProcess("import {Derived} from \"./MixedChild\";", "", "");
  auto tokens = l.Scan(code);
  tokens.invert();
  parse::Parser p;
  ast::Statement *stmt = p.parseStmt(tokens);
  auto *seq = dynamic_cast<ast::Sequence *>(stmt);
  REQUIRE(seq != nullptr);
  auto *imp = dynamic_cast<ast::Import *>(seq->Statement1);
  REQUIRE(imp != nullptr);

  test::mockGen::CodeGenerator gen("mod", p, "",
                                   std::filesystem::current_path().string());
  imp->generate(gen);

  REQUIRE_FALSE(gen.hasError());
  REQUIRE(gen.includedMemo().contains(
      std::filesystem::absolute("MixedBase.af").lexically_normal().string()));

  std::remove("MixedBase.af");
  std::remove("MixedChild.af");
}

TEST_CASE("Function imports are emitted after class preloading", "[imports]") {
  std::ofstream base("Preload.af");
  base << "class Base {}\n";
  base << "export int accept() { return 0; };\n";
  base.close();

  std::ofstream mod("ResultImport.af");
  mod << "import Base, {accept} from \"./Preload\";\n";
  mod << "export int call() { return 0; };\n";
  mod.close();

  lex::Lexer l;
  PreProcessor pp;
  auto code = pp.PreProcess("import {call} from \"./ResultImport\";", "", "");
  auto tokens = l.Scan(code);
  tokens.invert();
  parse::Parser p;
  ast::Statement *stmt = p.parseStmt(tokens);
  auto *seq = dynamic_cast<ast::Sequence *>(stmt);
  REQUIRE(seq != nullptr);
  auto *imp = dynamic_cast<ast::Import *>(seq->Statement1);
  REQUIRE(imp != nullptr);

  test::mockGen::CodeGenerator gen("mod", p, "",
                                   std::filesystem::current_path().string());
  REQUIRE_NOTHROW(imp->generate(gen));
  REQUIRE_FALSE(gen.hasError());

  std::remove("Preload.af");
  std::remove("ResultImport.af");
}

TEST_CASE("Imports can find transforms declared after classes", "[imports]") {
  std::ofstream mod("TransformAfterClass.af");
  mod << "class Wrapped {\n";
  mod << "  int value = value;\n";
  mod << "};\n";
  mod << "transform wrap_field\n";
  mod << "~\n";
  mod << "${scope} fn ${ident}(${type} value) -> ${type} {\n";
  mod << "  return value;\n";
  mod << "};\n";
  mod << "~;\n";
  mod.close();

  lex::Lexer l;
  PreProcessor pp;
  auto code = pp.PreProcess("import wrap_field from \"./TransformAfterClass\";",
                            "", "");
  auto tokens = l.Scan(code);
  tokens.invert();
  parse::Parser p;
  ast::Statement *stmt = p.parseStmt(tokens);
  auto *seq = dynamic_cast<ast::Sequence *>(stmt);
  REQUIRE(seq != nullptr);
  auto *imp = dynamic_cast<ast::Import *>(seq->Statement1);
  REQUIRE(imp != nullptr);

  test::mockGen::CodeGenerator gen("mod", p, "",
                                   std::filesystem::current_path().string());
  REQUIRE_NOTHROW(imp->generate(gen));
  REQUIRE_FALSE(gen.hasError());
  REQUIRE(gen.transforms().find("wrap_field") != gen.transforms().end());

  std::remove("TransformAfterClass.af");
}

TEST_CASE("JSON field transform survives parsing std property fields",
          "[imports][transforms]") {
  const auto fieldsPath = std::filesystem::path(gen::utils::getLibPath("src")) /
                          "JSON/Property/Fields.af";
  std::ifstream file(fieldsPath);
  REQUIRE(file.is_open());
  const std::string text((std::istreambuf_iterator<char>(file)),
                         std::istreambuf_iterator<char>());

  lex::Lexer l;
  PreProcessor pp;
  auto tokens = l.Scan(pp.PreProcess(text, gen::utils::getLibPath("head"),
                                     fieldsPath.parent_path().string()));
  tokens.invert();
  parse::Parser p;
  ast::Statement *stmt = p.parseStmt(tokens);
  auto Lowerer = parse::lower::Lowerer(stmt);

  auto matches =
      gen::utils::extractAll("json_field", Lowerer.result(), "Fields");
  REQUIRE(matches.size() == 1);
  REQUIRE(dynamic_cast<ast::Transform *>(matches[0]) != nullptr);
}

TEST_CASE("Imported error-returning functions keep expect available",
          "[imports]") {
  std::ofstream src("ErrSource.af");
  src << "export fn fail() -> int! { return 0; };\n";
  src.close();

  std::ofstream use("ErrUse.af");
  use << "import {fail} from \"./ErrSource\";\n";
  use << "export int call() { const int value = fail().expect(\"boom\"); "
         "return value; };\n";
  use.close();

  lex::Lexer l;
  PreProcessor pp;
  auto code = pp.PreProcess("import {call} from \"./ErrUse\";", "", "");
  auto tokens = l.Scan(code);
  tokens.invert();
  parse::Parser p;
  ast::Statement *stmt = p.parseStmt(tokens);
  auto *seq = dynamic_cast<ast::Sequence *>(stmt);
  REQUIRE(seq != nullptr);
  auto *imp = dynamic_cast<ast::Import *>(seq->Statement1);
  REQUIRE(imp != nullptr);

  test::mockGen::CodeGenerator gen("mod", p, "",
                                   std::filesystem::current_path().string());
  REQUIRE_NOTHROW(imp->generate(gen));
  REQUIRE_FALSE(gen.hasError());

  std::remove("ErrSource.af");
  std::remove("ErrUse.af");
}

TEST_CASE("extractAll does not poison function names", "[imports]") {
  std::ofstream mod("ExtractAll.af");
  mod << "class Thing {}\n";
  mod << "export int accept() { return 0; };\n";
  mod.close();

  std::ifstream file("ExtractAll.af");
  REQUIRE(file.is_open());
  std::string text((std::istreambuf_iterator<char>(file)),
                   std::istreambuf_iterator<char>());

  lex::Lexer l;
  PreProcessor pp;
  auto tokens = l.Scan(pp.PreProcess(text, "", ""));
  tokens.invert();
  parse::Parser p;
  ast::Statement *root = p.parseStmt(tokens);
  REQUIRE(root != nullptr);

  auto matches = gen::utils::extractAll("accept", root, "Result");
  REQUIRE_FALSE(matches.empty());

  auto again = gen::utils::extractAll("accept", root, "Result");
  REQUIRE_FALSE(again.empty());

  std::remove("ExtractAll.af");
}

TEST_CASE("Import applies nested namespaces", "[namespaces]") {
  std::ofstream inner("Inner.af");
  inner << "export int bar() { return 0; };\n";
  inner.close();

  std::ofstream outer("Outer.af");
  outer << "import { bar } from \"./Inner\" under i;\n";
  outer << "export int call() { return i.bar(); };\n";
  outer.close();

  lex::Lexer l;
  PreProcessor pp;
  auto code = pp.PreProcess("import {call} from \"./Outer\";", "", "");
  auto tokens = l.Scan(code);
  tokens.invert();
  parse::Parser p;
  ast::Statement *stmt = p.parseStmt(tokens);
  auto *seq = dynamic_cast<ast::Sequence *>(stmt);
  REQUIRE(seq != nullptr);
  auto *imp = dynamic_cast<ast::Import *>(seq->Statement1);
  REQUIRE(imp != nullptr);

  test::mockGen::CodeGenerator gen("mod", p, "",
                                   std::filesystem::current_path().string());
  imp->generate(gen);

  std::ifstream outerFile("Outer.af");
  std::string outerCode((std::istreambuf_iterator<char>(outerFile)),
                        std::istreambuf_iterator<char>());
  outerFile.close();
  lex::Lexer l2;
  PreProcessor pp2;
  auto t2 = l2.Scan(pp2.PreProcess(outerCode, "", ""));
  t2.invert();
  parse::Parser p2;
  ast::Statement *root = p2.parseStmt(t2);
  std::unordered_map<std::string, std::string> map;
  ast::collectImportNamespaces(root, map);
  std::function<ast::Statement *(ast::Statement *)> findCall =
      [&](ast::Statement *s) -> ast::Statement * {
    if (!s)
      return nullptr;
    if (auto f = dynamic_cast<ast::Function *>(s)) {
      if (f->ident.ident == "call")
        return s;
    }
    if (auto seq2 = dynamic_cast<ast::Sequence *>(s)) {
      if (auto r = findCall(seq2->Statement1))
        return r;
      return findCall(seq2->Statement2);
    }
    return nullptr;
  };
  ast::Statement *funcStmt = findCall(root);
  REQUIRE(funcStmt != nullptr);
  funcStmt->namespaceSwap(map);

  auto *func = dynamic_cast<ast::Function *>(funcStmt);
  REQUIRE(func != nullptr);
  std::function<ast::Call *(ast::Statement *)> findCallNode =
      [&](ast::Statement *s) -> ast::Call * {
    if (!s)
      return nullptr;
    if (auto cexpr = dynamic_cast<ast::CallExpr *>(s))
      return cexpr->call;
    if (auto call = dynamic_cast<ast::Call *>(s))
      return call;
    if (auto seqn = dynamic_cast<ast::Sequence *>(s)) {
      if (auto r = findCallNode(seqn->Statement1))
        return r;
      return findCallNode(seqn->Statement2);
    }
    if (auto ret = dynamic_cast<ast::Return *>(s))
      return findCallNode(ret->expr);
    if (auto expr = dynamic_cast<ast::Expr *>(s))
      return findCallNode(expr->extention);
    return nullptr;
  };
  auto *call = findCallNode(func->statement);
  REQUIRE(call != nullptr);
  REQUIRE(call->imbeddedNamespace.has_value());
  REQUIRE(call->imbeddedNamespace.value() == "Inner");
  auto *copiedCall = dynamic_cast<ast::Call *>(ast::deepCopy(call));
  REQUIRE(copiedCall != nullptr);
  REQUIRE(copiedCall->imbeddedNamespace == call->imbeddedNamespace);
  const ast::Call retry(*copiedCall);
  REQUIRE(retry.imbeddedNamespace == call->imbeddedNamespace);

  std::remove("Inner.af");
  std::remove("Outer.af");
}

TEST_CASE("Imports handle parent directory paths", "[imports]") {
  std::filesystem::create_directory("sub");
  std::ofstream inner("Inner.af");
  inner << "export int bar() { return 0; };\n";
  inner.close();

  std::ofstream outer("sub/Outer.af");
  outer << "import {bar} from \"../Inner\" under i;\n";
  outer << "export int call() { return i.bar(); };\n";
  outer.close();

  lex::Lexer l;
  PreProcessor pp;
  auto code = pp.PreProcess("import {call} from \"./sub/Outer\";", "", "");
  auto tokens = l.Scan(code);
  tokens.invert();
  parse::Parser p;
  ast::Statement *stmt = p.parseStmt(tokens);
  auto *seq = dynamic_cast<ast::Sequence *>(stmt);
  REQUIRE(seq != nullptr);
  auto *imp = dynamic_cast<ast::Import *>(seq->Statement1);
  REQUIRE(imp != nullptr);

  test::mockGen::CodeGenerator gen("mod", p, "",
                                   std::filesystem::current_path().string());
  imp->generate(gen);
  REQUIRE_FALSE(gen.hasError());

  std::filesystem::remove_all("sub");
  std::filesystem::remove("Inner.af");
}

TEST_CASE("ImportsOnly uses import working directory", "[imports]") {
  std::filesystem::create_directories("FlatLog/Logger");
  std::ofstream logger("FlatLog/Logger/mod.af");
  logger << "export class Logger {}\n";
  logger.close();

  std::ofstream mod("FlatLog/mod.af");
  mod << "import Logger from \"./Logger\";\n";
  mod << "export int info() { return 0; };\n";
  mod.close();

  std::ofstream main("main.af");
  main << "import {info} from \"./FlatLog\" under log;\n";
  main.close();

  lex::Lexer l;
  PreProcessor pp;
  auto code =
      pp.PreProcess("import {info} from \"./FlatLog\" under log;", "", "");
  auto tokens = l.Scan(code);
  tokens.invert();
  parse::Parser p;
  ast::Statement *stmt = p.parseStmt(tokens);
  auto *seq = dynamic_cast<ast::Sequence *>(stmt);
  REQUIRE(seq != nullptr);
  auto *imp = dynamic_cast<ast::Import *>(seq->Statement1);
  REQUIRE(imp != nullptr);

  test::mockGen::CodeGenerator gen("mod", p, "",
                                   std::filesystem::current_path().string());
  imp->generate(gen);

  auto path =
      std::filesystem::absolute("FlatLog/mod.af").lexically_normal().string();
  auto *added = gen.includedMemo().get(path);
  REQUIRE(added != nullptr);

  gen.cwd() = std::filesystem::current_path();
  REQUIRE_NOTHROW(gen.ImportsOnly(added));

  std::filesystem::remove_all("FlatLog");
  std::filesystem::remove("main.af");
}

TEST_CASE("Class imports preload nested imports from memoized modules",
          "[imports]") {
  std::filesystem::create_directories("MemoImport/Base");

  std::ofstream base("MemoImport/Base/mod.af");
  base << "export class Base {}\n";
  base.close();

  std::ofstream mod("MemoImport/mod.af");
  mod << "import Base from \"./Base\";\n";
  mod << "export class Child signs Base {}\n";
  mod.close();

  std::ifstream file("MemoImport/mod.af");
  REQUIRE(file.is_open());
  std::string text((std::istreambuf_iterator<char>(file)),
                   std::istreambuf_iterator<char>());
  file.close();

  lex::Lexer moduleLexer;
  PreProcessor modulePreProcessor;
  auto moduleTokens = moduleLexer.Scan(modulePreProcessor.PreProcess(
      text, "", std::filesystem::absolute("MemoImport").string()));
  moduleTokens.invert();
  parse::Parser moduleParser;
  ast::Statement *moduleRoot = moduleParser.parseStmt(moduleTokens);
  auto moduleLowerer = parse::lower::Lowerer(moduleRoot);
  moduleRoot = moduleLowerer.result();

  lex::Lexer l;
  PreProcessor pp;
  auto code = pp.PreProcess("import Child from \"./MemoImport\";", "", "");
  auto tokens = l.Scan(code);
  tokens.invert();
  parse::Parser p;
  ast::Statement *stmt = p.parseStmt(tokens);
  auto *seq = dynamic_cast<ast::Sequence *>(stmt);
  REQUIRE(seq != nullptr);
  auto *imp = dynamic_cast<ast::Import *>(seq->Statement1);
  REQUIRE(imp != nullptr);

  test::mockGen::CodeGenerator gen("mod", p, "",
                                   std::filesystem::current_path().string());
  auto modulePath = std::filesystem::absolute("MemoImport/mod.af")
                        .lexically_normal()
                        .string();
  gen.includedMemo().insert(modulePath, moduleRoot);

  imp->generateClasses(gen);

  REQUIRE_FALSE(gen.hasError());
  REQUIRE(gen.includedMemo().contains(
      std::filesystem::absolute("MemoImport/Base/mod.af")
          .lexically_normal()
          .string()));

  std::filesystem::remove_all("MemoImport");
}

TEST_CASE("Function imports preload source module type shells", "[imports]") {
  std::ofstream mod("FunctionTypeShells.af");
  mod << "class Base {}\n";
  mod << "export class Child signs Base {}\n";
  mod << "export int helper() { return 0; };\n";
  mod.close();

  lex::Lexer l;
  PreProcessor pp;
  auto code = pp.PreProcess("import {helper} from \"./FunctionTypeShells\";\n"
                            "import Child from \"./FunctionTypeShells\";",
                            "", "");
  auto tokens = l.Scan(code);
  tokens.invert();
  parse::Parser p;
  ast::Statement *stmt = p.parseStmt(tokens);
  auto *seq = dynamic_cast<ast::Sequence *>(stmt);
  REQUIRE(seq != nullptr);

  test::mockGen::CodeGenerator gen("mod", p, "",
                                   std::filesystem::current_path().string());
  gen.GenSTMT(stmt);

  REQUIRE_FALSE(gen.hasError());
  REQUIRE(gen.includedClasses().contains("FunctionTypeShells::Base"));
  REQUIRE(gen.includedClasses().contains("FunctionTypeShells::Child"));

  std::remove("FunctionTypeShells.af");
}

TEST_CASE("Cyclic imports do not recurse forever", "[imports]") {
  std::filesystem::create_directories("cycle");

  std::ofstream a("cycle/A.af");
  a << "import {bar} from \"./B\";\n";
  a << "export int foo() { return bar(); };\n";
  a.close();

  std::ofstream b("cycle/B.af");
  b << "import {foo} from \"./A\";\n";
  b << "export int bar() { return 0; };\n";
  b.close();

  lex::Lexer l;
  PreProcessor pp;
  auto code = pp.PreProcess("import {foo} from \"./cycle/A\";", "", "");
  auto tokens = l.Scan(code);
  tokens.invert();
  parse::Parser p;
  ast::Statement *stmt = p.parseStmt(tokens);
  auto *seq = dynamic_cast<ast::Sequence *>(stmt);
  REQUIRE(seq != nullptr);
  auto *imp = dynamic_cast<ast::Import *>(seq->Statement1);
  REQUIRE(imp != nullptr);

  test::mockGen::CodeGenerator gen("mod", p, "",
                                   std::filesystem::current_path().string());
  REQUIRE_NOTHROW(imp->generate(gen));
  REQUIRE_FALSE(gen.hasError());
  REQUIRE(gen.includedMemo().contains(
      std::filesystem::absolute("cycle/A.af").lexically_normal().string()));
  REQUIRE(gen.includedMemo().contains(
      std::filesystem::absolute("cycle/B.af").lexically_normal().string()));

  std::filesystem::remove_all("cycle");
}

TEST_CASE("Imported namespaces do not leak into parent imports", "[imports]") {
  std::ofstream inner("LeakInner.af");
  inner << "import {print} from \"String\" under str;\n";
  inner << "export int child() { return 0; };\n";
  inner.close();

  lex::Lexer l;
  PreProcessor pp;
  auto code =
      pp.PreProcess("import {child} from \"./LeakInner\" under inner;", "", "");
  auto tokens = l.Scan(code);
  tokens.invert();
  parse::Parser p;
  ast::Statement *stmt = p.parseStmt(tokens);
  auto *seq = dynamic_cast<ast::Sequence *>(stmt);
  REQUIRE(seq != nullptr);
  auto *imp = dynamic_cast<ast::Import *>(seq->Statement1);
  REQUIRE(imp != nullptr);

  test::mockGen::CodeGenerator gen("mod", p, "",
                                   std::filesystem::current_path().string());
  imp->generate(gen);

  REQUIRE(gen.nameSpaceTable().contains("inner"));
  REQUIRE_FALSE(gen.nameSpaceTable().contains("str"));

  std::remove("LeakInner.af");
}
