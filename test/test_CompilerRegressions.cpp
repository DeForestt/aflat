#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "Configs.hpp"
#include "Exceptions.hpp"
#include "Parser/AST.hpp"
#include "Parser/Parser.hpp"
#include "Scanner.hpp"
#include "catch.hpp"

bool build(std::string path, std::string output, cfg::Mutability mutability,
           bool debug);
bool runConfig(cfg::Config &config, const std::string &libPath, char pmode);
std::string getExePath();

namespace {
std::string readFile(const std::filesystem::path &path) {
  std::ifstream input(path);
  return {std::istreambuf_iterator<char>(input),
          std::istreambuf_iterator<char>()};
}

std::int64_t parseLongLiteral(const std::string &source) {
  lex::Lexer lexer;
  auto tokens = lexer.Scan(source, 1);
  tokens.invert();
  parse::Parser parser;
  auto *expr = parser.parseExpr(tokens);
  auto *literal = dynamic_cast<ast::LongLiteral *>(expr);
  REQUIRE(literal != nullptr);
  return literal->val;
}

std::string fstringAsmFor(const std::string &programBody,
                          const std::string &tag) {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_fstring_probe_" + tag);
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";
  std::ofstream(source) << ".needs <std>\nimport uni_string from "
                           "\"uni_string\";\nfn main() -> int {\n" +
                               programBody + "\n  return 0;\n};\n";
  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  const auto text = built ? readFile(assembly) : std::string();
  fs::remove_all(dir);
  REQUIRE(built);
  return text;
}
} // namespace

TEST_CASE("rebuilt string libraries preserve addresses and inline receivers",
          "[codegen][runtime][reference][local]") {
  namespace fs = std::filesystem;
  // CI starts a.test from bin/. Match the compiler's executable-relative
  // library lookup, and restore the caller's working directory on any exit.
  struct RestoreWorkingDirectory {
    fs::path previous = fs::current_path();
    ~RestoreWorkingDirectory() { fs::current_path(previous); }
  } restoreWorkingDirectory;
  fs::current_path(fs::path(getExePath()).parent_path().parent_path());
  const auto dir = fs::path("tmp/compiler_rebuilt_strings_regression");
  fs::remove_all(dir);
  fs::create_directories(dir / "std");
  // Use freshly compiled implementations of the complete formatting path.
  // Existing library assembly alone can hide address-generation regressions.
  for (const auto &entry : fs::directory_iterator("libraries/std")) {
    if (entry.is_regular_file() && entry.path().extension() == ".s")
      fs::copy_file(entry.path(), dir / "std" / entry.path().filename());
  }
  for (const std::string module : {"strings", "String", "std"}) {
    INFO("rebuilding " << module);
    REQUIRE(build("libraries/std/src/" + module + ".af",
                  (dir / "std" / (module + ".s")).string(),
                  cfg::Mutability::Promiscuous, false));
  }
  std::ofstream(dir / "main.af") << R"(.needs <std>
import {print} from "String" under uni;
import {ascii, int_toString, str_comp} from "strings" under str;
unique class Point {
  mutable int x = 0;
  mutable int y = 0;
  fn init() -> Self { return my; };
  fn sum() -> int { return my.x + my.y; };
};
unique class Rectangle {
  local Point topLeft;
  local Point bottomRight;
  fn init() -> Self {
    my.topLeft.x = 10;
    my.topLeft.y = 20;
    my.bottomRight.x = 110;
    my.bottomRight.y = 220;
    return my;
  };
  fn width() -> int { return my.bottomRight.x - my.topLeft.x; };
  fn height() -> int { return my.bottomRight.y - my.topLeft.y; };
};
fn readReference(const int& value) -> int { return value; };
fn main() -> int {
  const int value = 65;
  const adr address = ?value;
  if (address as int) != 65 { return 1; };
  const int& alias = value;
  if alias != 65 { return 6; };
  if readReference(value) != 65 { return 7; };
  if str.ascii(65) != 'A' { return 2; };
  const char[32] buffer;
  str.int_toString(123, buffer);
  if str.str_comp(buffer, "123") != 1 { return 3; };
  let rectangle = new Rectangle();
  if rectangle.width() != 100 { return 4; };
  if rectangle.height() != 200 { return 5; };
  if rectangle.bottomRight.sum() != 330 { return 8; };
  const adr embedded = ?rectangle.bottomRight;
  if (embedded as int) != 110 { return 9; };
  uni.print(`plain template\n`);
  uni.print(`dimensions {rectangle.width()} : {rectangle.height()}\n`);
  return 0;
};
)";
  cfg::Config config;
  config.entryPoint = "../" + (dir / "main").string();
  config.outPutFile = (dir / "main").string();
  REQUIRE(runConfig(config, (dir / "std").string() + "/", 'e'));
  const int ran = std::system(
      (config.outPutFile + " > " + (dir / "stdout.txt").string()).c_str());
  const auto output = readFile(dir / "stdout.txt");
  CHECK(ran == 0);
  CHECK(output == "plain template\ndimensions 100 : 200\n");
  fs::remove_all(dir);
}

TEST_CASE("long literals cover the signed 64-bit range", "[parser][long]") {
  CHECK(parseLongLiteral("#9000000000") == INT64_C(9000000000));
  CHECK(parseLongLiteral("#9223372036854775807") == INT64_MAX);
  CHECK(parseLongLiteral("#0x7fffffffffffffff") == INT64_MAX);
  CHECK(parseLongLiteral("#-9223372036854775808") == INT64_MIN);

  try {
    (void)parseLongLiteral("#9223372036854775808");
    FAIL("one-above-maximum long literal was accepted");
  } catch (const err::Exception &error) {
    CHECK(error.errorMsg.find("#9223372036854775808") != std::string::npos);
    CHECK(error.errorMsg.find("signed 64-bit range") != std::string::npos);
  }
}

TEST_CASE("indexed assignments preserve values while evaluating their targets",
          "[codegen][runtime][assignment][regression]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_indexed_assignment");
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";
  const auto executable = dir / "main";
  std::ofstream(source) << R"(mutable int calls = 0;
fn index(const float value) -> int {
  calls = calls + 1;
  if value != 9.5 { return 0; };
  return 2;
};
fn fraction() -> float { return 1.25; };
fn main() -> int {
  mutable char[4] bytes;
  mutable int[4] integers;
  mutable long[4] longs;
  mutable float[4] fractions;
  const int i = 2;
  const char replacement = '_';
  const int integer = 12345;
  const long large = #4294967297;
  bytes[i] = replacement;
  if bytes[i] != '_' { return 1; };
  integers[i] = integer;
  if integers[i] != 12345 { return 2; };
  longs[i] = large;
  if longs[i] != #4294967297 { return 3; };
  fractions[index(9.5)] = fraction();
  if fractions[i] != 1.25 { return 4; };
  if calls != 1 { return 5; };
  return 0;
};
)";
  REQUIRE(build(source.string(), assembly.string(), cfg::Mutability::Strict,
                false));
  REQUIRE(std::system(("gcc -no-pie " + assembly.string() + " -o " +
                       executable.string())
                          .c_str()) == 0);
  CHECK(std::system(executable.c_str()) == 0);
  fs::remove_all(dir);
}

TEST_CASE("class decorators initialize local fields without allocating",
          "[codegen][runtime][decorator][local]") {
  namespace fs = std::filesystem;
  struct RestoreWorkingDirectory {
    fs::path previous = fs::current_path();
    ~RestoreWorkingDirectory() { fs::current_path(previous); }
  } restoreWorkingDirectory;
  fs::current_path(fs::path(getExePath()).parent_path().parent_path());
  const auto dir = fs::path("tmp/compiler_local_decorator_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  std::ofstream(dir / "main.af") << R"(.needs <std>
long af_total_allocations();
mutable int drops = 0;
class Wrapper {
  adr getter = getter;
  any context = context;
  int bias = bias;
  fn init(const adr getter, const any context, const int bias) -> Self {
    return my;
  };
  fn get() -> int {
    const adr getter = my.getter;
    return getter(my.context) + my.bias;
  };
  fn del() -> void { drops = drops + 1; return; };
};
types(T)
shared class GenericWrapper {
  adr getter = getter;
  any context = context;
  fn init(const adr getter, const any context) -> Self { return my; };
  fn get() -> T {
    const adr getter = my.getter;
    return getter(my.context);
  };
};
class Parent {
  int value = value;
  fn plain() -> int : Wrapper(3) { return my.value; };
  fn generic() -> int : GenericWrapper::<int> { return my.value + 1; };
  fn init(const int value) -> Self { return my; };
};
fn checkLocal() -> int {
  const long before = af_total_allocations();
  local Parent parent = Parent(40);
  if parent.plain.get() != 43 { return 1; };
  if parent.generic.get() != 41 { return 2; };
  if af_total_allocations() != before { return 3; };
  return 0;
};
fn checkHeap() -> int {
  const long before = af_total_allocations();
  const let parent = new Parent(50);
  if parent.plain.get() != 53 { return 5; };
  if parent.generic.get() != 51 { return 6; };
  if af_total_allocations() != before + #1 { return 7; };
  return 0;
};
fn main() -> int {
  const int localResult = checkLocal();
  if localResult != 0 { return localResult; };
  if drops != 1 { return 4; };
  const int heapResult = checkHeap();
  if heapResult != 0 { return heapResult; };
  if drops != 2 { return 8; };
  return 0;
};
)";
  const auto assembly = dir / "main.s";
  const auto executable = dir / "main";
  const auto runtime = dir / "runtime.c";
  std::ofstream(runtime) << R"(#include <string.h>
int af_memcpy(void *destination, const void *source, int size) {
  memcpy(destination, source, size);
  return 0;
}
)";
  REQUIRE(build((dir / "main.af").string(), assembly.string(),
                cfg::Mutability::Strict, false));
  REQUIRE(std::system(("gcc -no-pie -z noexecstack -mstackrealign "
                       "-mincoming-stack-boundary=3 " +
                       assembly.string() + " " + runtime.string() +
                       " libraries/std/src/allocator_runtime.c -pthread -o " +
                       executable.string())
                          .c_str()) == 0);
  REQUIRE(std::system(executable.c_str()) == 0);
  fs::remove_all(dir);
}

TEST_CASE("class accessors prefer the explicit hook and preserve result types",
          "[codegen][runtime][accessor]") {
  namespace fs = std::filesystem;
  struct RestoreWorkingDirectory {
    fs::path previous = fs::current_path();
    ~RestoreWorkingDirectory() { fs::current_path(previous); }
  } restoreWorkingDirectory;
  fs::current_path(fs::path(getExePath()).parent_path().parent_path());
  const auto dir = fs::path("tmp/compiler_class_accessor_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";
  const auto runtime = dir / "runtime.c";
  const auto executable = dir / "main";
  std::ofstream(source) << R"(.needs <std>
shared class Plain {
  int value = value;
  fn init(const int value) -> Self { return my; };
  fn __class_accessor__() { return my.value; };
  fn get() -> int { return -1; };
};
shared safe class Preferred {
  int value = value;
  fn init(const int value) -> Self { return my; };
  fn __class_accessor__() -> int { return my.value; };
  fn get() -> int { return -2; };
};
shared safe class Legacy {
  fn init() -> Self { return my; };
  fn get() -> float { return 1.5; };
};
shared class Ordinary {
  fn init() -> Self { return my; };
  fn get() -> int { return 7; };
};
shared class Text {
  fn init() -> Self { return my; };
  fn __class_accessor__() -> adr { return "hello"; };
};
shared class Truth {
  fn init() -> Self { return my; };
  fn __class_accessor__() -> bool { return true; };
};
shared class Fraction {
  fn init() -> Self { return my; };
  fn __class_accessor__() { return 2.5; };
};
shared class Payload {
  int value = value;
  fn init(const int value) -> Self { return my; };
};
shared class Proxy {
  loan Payload payload = payload;
  fn init(const Payload payload) -> Self { return my; };
  fn __class_accessor__() -> loan Payload { return my.payload; };
};
shared class Factory {
  fn init() -> Self { return my; };
  fn __class_accessor__() -> local Payload { return Payload(80); };
};
types(T)
shared class Generic {
  T value = value;
  fn init(const T value) -> Self { return my; };
  fn __class_accessor__() -> T { return my.value; };
};
shared class Holder {
  local Plain item = new Plain(42);
  fn init() -> Self { return my; };
  fn del() -> void { delete my.item; };
};
union Wrapped { Modern(Preferred), Old(Legacy), Normal(Plain) };
fn consume(const int value) -> int { return value; };
fn consumeObject(const Plain &&object) -> int { return object; };
fn main() -> int {
  local Plain plain = Plain(10);
  local Preferred preferred = Preferred(20);
  local Legacy legacy = Legacy();
  local Ordinary ordinary = Ordinary();
  local Text text = Text();
  local Truth truth = Truth();
  local Fraction fraction = Fraction();
  local Payload payload = Payload(30);
  local Proxy proxy = Proxy(payload);
  local Generic::<int> generic = Generic::<int>(40);
  local Holder holder = Holder();
  local Factory factory = Factory();
  local Payload created = factory;
  if consume(plain) != 10 { return 1; };
  if preferred != 20 { return 2; };
  if plain.get() != -1 { return 3; };
  if preferred.get() != -2 { return 4; };
  if legacy != 1.5 { return 5; };
  const let alias = ordinary;
  if alias.get() != 7 { return 6; };
  const adr greeting = text;
  if (greeting as char) != 'h' { return 7; };
  if !truth { return 8; };
  const Payload unwrapped = proxy;
  if unwrapped.value != 30 { return 9; };
  if generic != 40 { return 10; };
  if holder.item != 42 { return 11; };
  let modern = new Wrapped->Modern(Preferred(50));
  match modern { Modern(value) => { if value != 50 { return 12; }; }, _ => return 15 };
  let old = new Wrapped->Old(Legacy());
  match old { Old(value) => { if value != 1.5 { return 13; }; }, _ => return 16 };
  let normal = new Wrapped->Normal(Plain(60));
  match normal { Normal(value) => { if value != 60 { return 14; }; }, _ => return 17 };
  if fraction != 2.5 { return 18; };
  const Plain owned = new Plain(70);
  if consumeObject($owned) != 70 { return 19; };
  if created.value != 80 { return 20; };
  return 0;
};
)";
  std::ofstream(runtime) << R"(#include <string.h>
int af_memcpy(void *destination, const void *source, int size) {
  memcpy(destination, source, size);
  return 0;
}
)";
  REQUIRE(build(source.string(), assembly.string(), cfg::Mutability::Strict,
                false));
  REQUIRE(std::system(("gcc -no-pie -z noexecstack -mstackrealign "
                       "-mincoming-stack-boundary=3 " +
                       assembly.string() + " " + runtime.string() +
                       " libraries/std/src/allocator_runtime.c -pthread -o " +
                       executable.string())
                          .c_str()) == 0);
  REQUIRE(std::system(executable.c_str()) == 0);
  fs::remove_all(dir);
}

TEST_CASE("class setters handle safe and non-safe local decorators",
          "[codegen][runtime][setter][decorator]") {
  namespace fs = std::filesystem;
  struct RestoreWorkingDirectory {
    fs::path previous = fs::current_path();
    ~RestoreWorkingDirectory() { fs::current_path(previous); }
  } restore;
  fs::current_path(fs::path(getExePath()).parent_path().parent_path());
  const auto dir = fs::path("tmp/compiler_class_setter_regression");
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";
  const auto runtime = dir / "runtime.c";
  const auto executable = dir / "main";
  const bool safe = GENERATE(false, true);
  const bool unique = GENERATE(false, true);
  INFO("safe property: " << safe);
  INFO("unique property: " << unique);
  std::ofstream(source) << R"(.needs <std>
mutable int writes = 0;
mutable int evaluations = 0;
fn initial(const any context) -> int { return 7; };
fn next() -> int { evaluations = evaluations + 1; return 43; };
types(T)
)" << (unique ? "" : "shared ")
                        << (safe ? "safe " : "") << R"(class Property {
  private mutable T value;
  fn init(const adr read, const any context) -> Self {
    my.value = read(context);
    return my;
  };
  fn __class_accessor__() -> T { return my.value; };
  fn _set(const T value) -> void {
    writes = writes + 1;
    my.value = value;
  };
};
shared safe class Legacy {
  private mutable int value = 2;
  fn init() -> Self { return my; };
  fn get() -> int { return my.value; };
  fn _set(const int value) -> void { my.value = value; };
};
shared class SetterOnly {
  mutable int value = 0;
  fn init() -> Self { return my; };
  fn _set(const int value) -> void { my.value = value; };
};
class Model {
  fn id() : Property::<int> { return 1; };
  local Legacy legacy = new Legacy();
  fn init() -> Self { return my; };
};
fn main() -> int {
  const local Model model = Model();
  const local Property::<int> direct = Property::<int>(initial, NULL);
  const Property::<int> heap = new Property::<int>(initial, NULL);
  mutable SetterOnly setterOnly = new SetterOnly();
  if writes != 0 { return 1; };
  if model.id != 1 { return 2; };
  model.id = 42;
  if model.id != 42 { return 3; };
  model.id = next();
  if model.id != 43 { return 4; };
  if evaluations != 1 { return 5; };
  direct = 12;
  if direct != 12 { return 6; };
  heap = 13;
  if heap != 13 { return 7; };
  if writes != 4 { return 8; };
  model.legacy = 14;
  if model.legacy != 14 { return 9; };
  setterOnly = 15;
  if setterOnly.value != 15 { return 10; };
  return 0;
};
)";
  std::ofstream(runtime) << R"(#include <string.h>
int af_memcpy(void *destination, const void *source, int size) {
  memcpy(destination, source, size);
  return 0;
}
)";
  REQUIRE(build(source.string(), assembly.string(), cfg::Mutability::Strict,
                false));
  REQUIRE(std::system(("gcc -no-pie -z noexecstack -mstackrealign "
                       "-mincoming-stack-boundary=3 " +
                       assembly.string() + " " + runtime.string() +
                       " libraries/std/src/allocator_runtime.c -pthread -o " +
                       executable.string())
                          .c_str()) == 0);
  CHECK(std::system(executable.c_str()) == 0);
  fs::remove_all(dir);
}

TEST_CASE(
    "class accessor arguments produce a warning without rejecting methods",
    "[codegen][accessor][warning]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_class_accessor_warning");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";
  const auto modifier = GENERATE(std::string(""), std::string("safe "));
  const auto argument =
      GENERATE(std::string(""), std::string("const int value"),
               std::string("* const int value"));
  std::ofstream(source) << ".needs <std>\nshared " << modifier
                        << R"(class Probe {
  fn init() -> Self { return my; };
  fn __class_accessor__()"
                        << argument << ") -> int { return "
                        << (argument.empty() ? "7" : "value") << R"(; };
};
fn main() -> int {
  local Probe probe = Probe();
  return probe.__class_accessor__()"
                        << (argument.empty() ? "" : "7") << R"();
};
)";
  std::ostringstream diagnostics;
  struct RestoreOutput {
    std::streambuf *previous;
    ~RestoreOutput() { std::cout.rdbuf(previous); }
  } restoreOutput{std::cout.rdbuf(diagnostics.rdbuf())};
  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  std::cout.rdbuf(restoreOutput.previous);
  INFO(diagnostics.str());
  REQUIRE(built);
  const auto warning = diagnostics.str().find(
      "__class_accessor__ should declare zero explicit arguments");
  CHECK((warning != std::string::npos) == !argument.empty());
  if (!argument.empty()) {
    CHECK(diagnostics.str().find("warning") != std::string::npos);
    CHECK(diagnostics.str().find(
              "__class_accessor__ should declare zero explicit arguments",
              warning + 1) == std::string::npos);
  }
  fs::remove_all(dir);
}

TEST_CASE("map literals infer unordered maps and preserve entry evaluation",
          "[codegen][runtime][map-literal]") {
  namespace fs = std::filesystem;
  struct RestoreWorkingDirectory {
    fs::path previous = fs::current_path();
    ~RestoreWorkingDirectory() { fs::current_path(previous); }
  } restoreWorkingDirectory;
  fs::current_path(fs::path(getExePath()).parent_path().parent_path());
  const auto dir = fs::path("tmp/compiler_default_map_literal");
  fs::remove_all(dir);
  fs::create_directories(dir);
  std::ofstream(dir / "main.af") << R"(.needs <std>
import unordered_map from "Collections/unordered_map";
import Map from "Utils/Map";
mutable int evaluations = 0;
fn next() -> int {
  evaluations = evaluations + 1;
  return evaluations;
};
fn numbers() { return {"first": next(), "second": next()}; };
fn readNumbers(const unordered_map::<adr, int> values) -> int {
  return values.get("first").or(0) + values.get("second").or(0);
};
fn callbacks() {
  return {
    "get": fn(const int value) { return value; },
    "set": fn(const int a, const int b) { return a + b; }
  };
};
class Item {
  int value = value;
  fn init(const int value) -> Self { return my; };
};
types(T)
class Property {
  mutable adr getter;
  any context = context;
  fn init(const adr factory, const any context) -> Self {
    const unordered_map::<adr, adr> access = factory();
    my.getter = access.get("get").or(NULL);
    return my;
  };
  fn __class_accessor__() -> T {
    const adr getter = my.getter;
    return getter(my.context);
  };
};
class Model {
  int value = 42;
  fn property() : Property::<int> {
    return {
      "get": fn(const Model owner) { return owner.value; },
      "set": fn(const Model owner, const int value) { return value; }
    };
  };
  fn init() -> Self { return my; };
};
fn main() -> int {
  const let values = numbers();
  if readNumbers(values) != 3 { return 1; };
  if evaluations != 2 { return 2; };
  const unordered_map::<adr, adr> access = callbacks();
  const adr getter = access.get("get").or(NULL);
  const adr setter = access.get("set").or(NULL);
  if getter(7) != 7 { return 3; };
  if setter(2, 3) != 5 { return 4; };
  const let nested = {"child": {"value": 10}};
  if nested.get("child").expect("child").get("value").or(0) != 10 { return 5; };
  let first = new Item(11);
  let second = new Item(12);
  const let ownedValues = {"first": $first, "second": $second};
  if ownedValues.get("first").expect("first").value != 11 { return 6; };
  if ownedValues.get("second").expect("second").value != 12 { return 7; };
  const unordered_map::<adr, int> empty = {};
  if empty.count() != 0 { return 8; };
  const unordered_map::<adr, long> hinted = {"value": #13};
  if hinted.get("value").or(#0) != #13 { return 9; };
  const Map legacy = {"legacy": 1};
  if !legacy.has("legacy") { return 10; };
  const Map explicitLegacy = new Map();
  if explicitLegacy.has("missing") { return 11; };
  local Model model = Model();
  if model.property != 42 { return 12; };
  delete legacy;
  delete explicitLegacy;
  return 0;
};
)";
  cfg::Config config;
  config.entryPoint = "../" + (dir / "main").string();
  config.outPutFile = (dir / "main").string();
  REQUIRE(runConfig(config, "libraries/std/", 'e'));
  REQUIRE(std::system(config.outPutFile.c_str()) == 0);
  fs::remove_all(dir);
}

TEST_CASE("empty untyped map literals require key and value types",
          "[codegen][map-literal][diagnostic]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_empty_map_literal");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  std::ofstream(source) << R"(.needs <std>
import unordered_map from "Collections/unordered_map";
fn main() -> int { const let empty = {}; return 0; };
)";
  std::ostringstream diagnostics;
  struct RestoreOutput {
    std::streambuf *previous;
    ~RestoreOutput() { std::cout.rdbuf(previous); }
  } restoreOutput{std::cout.rdbuf(diagnostics.rdbuf())};
  const bool built = build(source.string(), (dir / "main.s").string(),
                           cfg::Mutability::Strict, false);
  std::cout.rdbuf(restoreOutput.previous);
  INFO(diagnostics.str());
  CHECK_FALSE(built);
  CHECK(diagnostics.str().find(
            "provide an explicit unordered_map::<K, V> type") !=
        std::string::npos);
  fs::remove_all(dir);
}

TEST_CASE("stack-constructed unique classes run del without freeing the stack",
          "[codegen][ownership][stack]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_stack_drop_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";

  std::ofstream(source) << R"(.needs <std>
class StackBuffer {
  int size = size;
  fn init(const int size) -> Self { return my; };
  fn del() -> void { return; };
};
fn main() -> int {
  let buffer = StackBuffer(256);
  let alias = buffer;
  return 0;
};
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  const auto text = built ? readFile(assembly) : std::string();
  fs::remove_all(dir);

  REQUIRE(built);
  REQUIRE(text.find("lea\tpub_main$StackBuffer_del(%rip)") != std::string::npos);
  REQUIRE(text.find("call\t*16(%rax)") != std::string::npos);
  CHECK(text.find("call\taf_free") == std::string::npos);
}

TEST_CASE("local fields consume stack-constructed values without a second "
          "destruction",
          "[codegen][ownership][stack][local-field]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_local_field_transfer_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";

  std::ofstream(source) << R"(.needs <std>
unique class Inner {
  int value = value;
  fn init(const int value) -> Self { return my; };
  fn del() -> void { return; };
};
class Outer {
  private int capacity = capacity;
  local private Inner storage = Inner(capacity);
  fn init(const int capacity) -> Self { return my; };
};
fn main() -> int {
  let outer = new Outer(10);
  return 0;
};
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  const auto text = built ? readFile(assembly) : std::string();
  fs::remove_all(dir);

  REQUIRE(built);
  const auto initStart = text.find("pub_main$Outer_init:");
  REQUIRE(initStart != std::string::npos);
  const auto initEnd = text.find("\npub_", initStart + 1);
  const auto body = text.substr(
      initStart, (initEnd == std::string::npos ? text.size() : initEnd) -
                     initStart);

  // The bare constructor value is a registered stack temporary whose state
  // is transferred into the inline field.
  const auto registered = body.find("lea\tpub_main$Inner_del(%rip)");
  const auto transfer = body.find("call\tpub_main$Inner___transfer_to__");
  REQUIRE(registered != std::string::npos);
  REQUIRE(transfer != std::string::npos);
  REQUIRE(registered < transfer);

  // After the transfer the temporary's cleanup registration is disarmed and
  // its stack storage is never freed: the field owns the state now, so the
  // temporary must not be destroyed again at frame exit.
  const auto afterTransfer = body.substr(transfer);
  CHECK(afterTransfer.find("movq\t$0,-") != std::string::npos);
  CHECK(afterTransfer.find("call\taf_free") == std::string::npos);
}

TEST_CASE("local class returns use a caller-owned stack destination",
          "[codegen][return][stack]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_local_return_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";

  std::ofstream(source) << R"(.needs <std>
class Thing {
  mutable int value = value;
  fn init(const int value) -> Self { my.value = value; return my; };
  safe fn add(immutable Thing other) -> local Thing {
    let result = Thing(my.value + other.value);
    return result;
  };
  fn del() -> void { return; };
};
class Factory {
  fn init() -> Self { return my; };
  fn give() -> local Thing {
    let value = Thing(77);
    return value;
  };
};
fn give() -> local Thing {
  let value = Thing(42);
  return value;
};
fn main() -> int {
  if give().value != 42 { return 1; };
  let factory = Factory();
  if factory.give().value != 77 { return 2; };
  let left = Thing(1);
  let right = Thing(2);
  left.add(right);
  return 0;
};
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  const auto text = built ? readFile(assembly) : std::string();
  fs::remove_all(dir);

  REQUIRE(built);
  const auto freeReturn = text.find("give:");
  const auto main = text.find("main:", freeReturn);
  REQUIRE(freeReturn != std::string::npos);
  REQUIRE(main != std::string::npos);
  const auto freeBody = text.substr(freeReturn, main - freeReturn);
  CHECK(freeBody.find("movq\t%rdi,-") != std::string::npos);
  CHECK(freeBody.find("movq\t-16(%rbp),%rdi") != std::string::npos);
  CHECK(freeBody.find("movq\t$0,-") != std::string::npos);

  const auto methodReturn = text.find("pub_main$Factory_give:");
  REQUIRE(methodReturn != std::string::npos);
  const auto methodEnd = text.find("\tleave", methodReturn);
  const auto methodBody = text.substr(methodReturn, methodEnd - methodReturn);
  CHECK(methodBody.find("movq\t%rdi,-") != std::string::npos);
  CHECK(methodBody.find("movq\t%rsi,-") != std::string::npos);

  const auto addCall = text.rfind("call\tpub_main$Thing_add");
  REQUIRE(addCall != std::string::npos);
  const auto addSetup = text.substr(addCall - 800, 800);
  const auto explicitArg = addSetup.rfind(",%rdx");
  const auto receiver = addSetup.rfind(",%rsi");
  const auto destination = addSetup.rfind(",%rdi");
  REQUIRE(explicitArg != std::string::npos);
  REQUIRE(receiver != std::string::npos);
  REQUIRE(destination != std::string::npos);
  CHECK(explicitArg < receiver);
  CHECK(receiver < destination);
}

TEST_CASE("local union and struct returns execute from caller stack storage",
          "[codegen][runtime][return][stack]") {
  namespace fs = std::filesystem;
  struct RestoreWorkingDirectory {
    fs::path previous = fs::current_path();
    ~RestoreWorkingDirectory() { fs::current_path(previous); }
  } restoreWorkingDirectory;
  fs::current_path(fs::path(getExePath()).parent_path().parent_path());

  const auto dir = fs::path("tmp/compiler_local_aggregate_return_runtime");
  fs::remove_all(dir);
  fs::create_directories(dir / "std");
  for (const auto &entry : fs::directory_iterator("libraries/std")) {
    if (entry.is_regular_file() && entry.path().extension() == ".s")
      fs::copy_file(entry.path(), dir / "std" / entry.path().filename());
  }

  std::ofstream(dir / "main.af") << R"(.needs <std>
import {print} from "uni_string" under uni;
struct Pair { int first; int second; };
union Value { Number(int) };
fn givePair() -> local Pair {
  Pair value;
  return value;
};
fn giveValue() -> local Value {
  let value = Value->Number(42);
  return value;
};
fn main() -> int {
  givePair();
  const float progress = 1.0;
  uni.print(`{progress} `);
  match giveValue() {
    Number(value) => { if value == 42 { return 0; }; }
  };
  return 1;
};
)";

  cfg::Config config;
  config.entryPoint = "../" + (dir / "main").string();
  config.outPutFile = (dir / "main").string();
  const bool built = runConfig(config, (dir / "std").string() + "/", 'e');
  const int ran = built ? std::system(config.outPutFile.c_str()) : -1;
  fs::remove_all(dir);

  REQUIRE(built);
  CHECK(ran == 0);
}

TEST_CASE("heap-constructed unique classes still run del and af_free",
          "[codegen][ownership][heap]") {
  namespace fs = std::filesystem;
  struct RestoreWorkingDirectory {
    fs::path previous = fs::current_path();
    ~RestoreWorkingDirectory() { fs::current_path(previous); }
  } restoreWorkingDirectory;
  fs::current_path(fs::path(getExePath()).parent_path().parent_path());

  const auto dir = fs::path("tmp/compiler_heap_drop_regression");
  fs::remove_all(dir);
  fs::create_directories(dir / "std");
  for (const auto &entry : fs::directory_iterator("libraries/std")) {
    if (entry.is_regular_file() && entry.path().extension() == ".s")
      fs::copy_file(entry.path(), dir / "std" / entry.path().filename());
  }

  // This case used to grep the emitted asm for the HeapBuffer_del call
  // and the af_free call. HeapBuffer_del is a leaf, so asm inlining now
  // splices the call away; the case instead runs the program and
  // observes the destruction itself: del must fire exactly once (the
  // drops counter) and the heap shell must come back (af_live_blocks
  // returns to baseline). A dropped cleanup fails both checks.
  std::ofstream(dir / "main.af") << R"(.needs <std>
int af_live_blocks();
mutable int drops = 0;
class HeapBuffer {
  fn del() -> void { drops = drops + 1; };
};
fn scope() -> void {
  let buffer = new HeapBuffer();
  return;
};
fn main() -> int {
  const int blocks = af_live_blocks();
  scope();
  if drops != 1 { return 1; };
  if af_live_blocks() != blocks { return 2; };
  return 0;
};
)";

  cfg::Config config;
  config.entryPoint = "../" + (dir / "main").string();
  config.outPutFile = (dir / "main").string();
  const bool built = runConfig(config, (dir / "std").string() + "/", 'e');
  const int ran = built ? std::system(config.outPutFile.c_str()) : -1;
  fs::remove_all(dir);

  REQUIRE(built);
  CHECK(ran == 0);
}

TEST_CASE("stack-constructed values are cleaned at function exit",
          "[codegen][ownership][stack]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_stack_escape_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";

  std::ofstream(source) << R"(.needs <std>
class StackBuffer { fn del() -> void { return; }; };
fn main() -> int {
  mutable StackBuffer alias;
  const bool condition = true;
  if condition {
    let buffer = StackBuffer();
    alias = buffer;
  };
  return 0;
};
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  const auto text = built ? readFile(assembly) : std::string();
  fs::remove_all(dir);

  REQUIRE(built);
  CHECK(text.find("lea\tpub_main$StackBuffer_del(%rip)") != std::string::npos);
  CHECK(text.find("call\t*16(%rax)") != std::string::npos);
}

TEST_CASE("local class fields use embedded storage",
          "[codegen][class][local]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_local_field_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";

  std::ofstream(source) << R"(.needs <std>
class Child { int value; };
unique class Parent {
  local Child child;
  fn get() -> int { return my.child.value; };
};
fn main() -> int {
  let parent = new Parent();
  return parent.get();
};
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  const auto text = built ? readFile(assembly) : std::string();

  fs::remove_all(dir);
  REQUIRE(built);
  CHECK(text.find("lea") != std::string::npos);
}

TEST_CASE("unique local fields transfer through nested lifecycle hooks",
          "[codegen][class][local][ownership][transfer]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_local_field_transfer_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";

  std::ofstream(source) << R"(.needs <std>
fn record_del() -> void;
unique class Child {
  int value = 7;
  fn init() -> Self { return my; };
  fn del() -> void { record_del(); return; };
};
unique class Parent {
  local Child child;
  fn init() -> Self { my.child.init(); return my; };
  fn get() -> int { return my.child.value; };
};
fn make() -> Parent {
  let parent = new Parent();
  return parent;
};
fn main() -> int {
  let moved = make();
  return moved.get();
};
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  const auto text = built ? readFile(assembly) : std::string();
  fs::remove_all(dir);

  REQUIRE(built);
  CHECK(text.find("pub_main$Parent___transfer_to__:") != std::string::npos);
  CHECK(text.find("call\tpub_main$Child___transfer_to__") != std::string::npos);
  CHECK(text.find("call\tpub_main$Child_del") != std::string::npos);
}

TEST_CASE("assignment into unique local fields transfers the source object",
          "[codegen][class][local][ownership][assignment]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_local_field_assignment_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";

  std::ofstream(source) << R"(.needs <std>
unique class Child {
  mutable int value = 7;
  fn init() -> Self { return my; };
};
unique class Parent {
  mutable local Child child;
};
fn main() -> int {
  let parent = new Parent();
  let source = new Child();
  parent.child = source;
  return parent.child.value;
};
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  const auto text = built ? readFile(assembly) : std::string();
  fs::remove_all(dir);

  REQUIRE(built);
  const auto firstTransfer = text.find("call\tpub_main$Child___transfer_to__");
  REQUIRE(firstTransfer != std::string::npos);
  CHECK(text.find("call\tpub_main$Child___transfer_to__", firstTransfer + 1) !=
        std::string::npos);
}

TEST_CASE("local fields can be initialized from class constructor calls",
          "[codegen][class][local][initializer]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_local_field_initializer_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";

  std::ofstream(source) << R"(.needs <std>
class Child {
  int value = value;
  fn init(const int value) -> Self { return my; };
};
class Parent {
  local Child child = Child(42);
  fn init() -> Self { return my; };
};
fn main() -> int {
  let parent = new Parent();
  return parent.child.value;
};
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  const auto text = built ? readFile(assembly) : std::string();
  fs::remove_all(dir);

  REQUIRE(built);
  CHECK(text.find("call\tpub_main$Child___transfer_to__") != std::string::npos);
  CHECK(text.find("call\taf_free") != std::string::npos);
}

TEST_CASE("local fields can transfer from other local fields",
          "[codegen][class][local][assignment]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_local_field_to_field_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";

  std::ofstream(source) << R"(.needs <std>
unique class Child {
  mutable int value = value;
  fn init(const int value) -> Self { return my; };
};
unique class Parent {
  mutable local Child source = Child(42);
  mutable local Child destination;
  fn init() -> Self {
    my.destination = my.source;
    return my;
  };
};
fn main() -> int {
  let parent = new Parent();
  return parent.destination.value;
};
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  fs::remove_all(dir);

  REQUIRE(built);
}

TEST_CASE("local returns can forward stack union expressions",
          "[codegen][local][return][union]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_local_return_expr_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";

  std::ofstream(source) << R"(.needs <std>
unique union Box {
  Value(int)
};
fn makeBox() -> local Box {
  return Box->Value(7);
};
fn forwardBox() -> local Box {
  return makeBox();
};
fn main() -> int {
  const local Box box = forwardBox();
  return 0;
};
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  fs::remove_all(dir);

  REQUIRE(built);
}

TEST_CASE("local helper overloads preserve values without wrapper allocations",
          "[codegen][runtime][local][overload]") {
  namespace fs = std::filesystem;
  struct RestoreWorkingDirectory {
    fs::path previous = fs::current_path();
    ~RestoreWorkingDirectory() { fs::current_path(previous); }
  } restoreWorkingDirectory;
  fs::current_path(fs::path(getExePath()).parent_path().parent_path());
  const auto dir = fs::path("tmp/compiler_local_helpers_runtime");
  fs::remove_all(dir);
  fs::create_directories(dir / "std");
  for (const auto &entry : fs::directory_iterator("libraries/std")) {
    if (entry.is_regular_file() && entry.path().extension() == ".s")
      fs::copy_file(entry.path(), dir / "std" / entry.path().filename());
  }
  std::ofstream(dir / "main.af") << R"(.needs <std>
import option from "Utils/option";
import result from "Utils/result";
import {Some, None, optionWrapper} from "Utils/option" under opt;
import {accept, reject, resultWrapper} from "Utils/result" under res;
import {optionWrapper} from "Utils/option" under option;
import {resultWrapper, reject} from "Utils/result" under result;
import Error from "Utils/Error";
long af_total_allocations();
mutable int drops = 0;
class Item {
  int value = value;
  fn init(const int value) -> Self { return my; };
  fn del() -> void { drops = drops + 1; return; };
};
class CopyItem {
  int value = value;
  fn init(immutable int value) -> Self { return my; };
  safe fn __copy__() -> local CopyItem { return CopyItem(my.value); };
  safe fn __copy__() -> CopyItem { return new CopyItem(my.value); };
  fn del() -> void { drops = drops + 1; return; };
};
class Maker {
  int seed = seed;
  fn init(const int seed) -> Self { return my; };
  safe fn get() -> local Item { return Item(110); };
  safe fn get() -> Item { return new Item(210); };
};
class LateItem {
  int value = value;
  fn init(const int value) -> Self { return my; };
};
fn makeItem(const int value) -> local Item { return Item(value); };
fn forwardItem(const int value) -> local Item { return makeItem(value); };
fn guardedItem() -> local Item {
  const let value = Item(80);
  const let __guard = Item(81);
  return value;
};
fn branchItem(const bool first) -> local Item {
  const let __guard = Item(82);
  if first { return makeItem(83); };
  return makeItem(84);
};
fn choose(const int a, const int b) -> local Item { return Item(a + b); };
fn choose(const int value) -> local Item { return Item(value + 100); };
fn choose(const int value) -> Item { return new Item(value + 200); };
fn sum(const int a, const int b, const int c, const int d, const int e,
       const int f, const int g) -> local Item {
  return Item(a + b + c + d + e + f + g);
};
fn maybe(const int value) -> local int? { return value; };
fn heapMaybe(const int value) -> int? { return value; };
fn nothing() -> local int? { return; };
fn success(const int value) -> local int! { return value; };
fn failure(const Error &&err) -> local int! { return $err; };
fn localSome() -> local option::<int> { return (opt.Some::<int>(42)); };
fn localNone() -> local option::<int> { return opt.None::<int>(); };
fn itemSome() -> local option::<Item> { return opt.Some(makeItem(73)); };
fn itemSugar() -> local Item? { return makeItem(74); };
fn itemResultSugar() -> local Item! { return makeItem(75); };
fn forwardSome() -> local option::<Item> { return itemSome(); };
fn readOption(immutable local option::<int> value) -> int {
  match value { Some(n) => return n, None() => return -1 };
};
fn readResult(immutable local result::<int> value) -> int {
  match value { Ok(n) => return n, Err() => return -1 };
};
fn optionalArg(?immutable int value) -> int {
  match value { Some(n) => return n, None() => return -1 };
};
fn optionalItem(?immutable local Item &&value) -> int {
  match value { Some(v) => return v.value, None() => return -1 };
};
fn optionalHeapItem(?const Item &&value) -> int {
  match value { Some(v) => return v.value, None() => return -1 };
};
fn consume(const local Item &&value) -> int { return value.value; };
fn exercise() -> int {
  const local let a = localSome();
  const local let b = localNone();
  const local let c = opt.optionWrapper::<int>(43);
  const local let d = res.accept::<int>(44);
  const local let e = res.resultWrapper::<int>(45);
  if readOption(a) != 42 { return 1; };
  if readOption(b) != -1 { return 2; };
  if readOption(c) != 43 { return 3; };
  if readResult(d) != 44 { return 4; };
  if readResult(e) != 45 { return 5; };
  if readOption(opt.Some::<int>(46)) != 46 { return 6; };
  if readResult(res.accept::<int>(47)) != 47 { return 7; };
  if readOption(maybe(48)) != 48 { return 8; };
  if readOption(nothing()) != -1 { return 9; };
  if readResult(success(49)) != 49 { return 10; };
  if optionalArg(50) != 50 { return 11; };
  if optionalArg(0) != -1 { return 12; };
  if optionalArg() != -1 { return 52; };
  if optionalItem(makeItem(53)) != 53 { return 45; };
  if forwardItem(51).value != 51 { return 13; };
  if consume(makeItem(52)) != 52 { return 14; };
  const local let nested = forwardSome();
  match nested { Some(value) => { if value.value != 73 { return 15; }; }, None() => return 16 };
  const local let sugar = itemSugar();
  match sugar { Some(value) => { if value.value != 74 { return 17; }; }, None() => return 18 };
  const local let resultSugar = itemResultSugar();
  match resultSugar { Ok(value) => { if value.value != 75 { return 19; }; }, Err() => return 20 };
  if guardedItem().value != 80 { return 28; };
  if branchItem(true).value != 83 { return 41; };
  if branchItem(false).value != 84 { return 42; };
  const local let selected = choose(2);
  if selected.value != 102 { return 29; };
  const local let nestedSelected = opt.Some(choose(5));
  match nestedSelected { Some(v) => { if v.value != 105 { return 43; }; }, None() => return 44 };
  const local let chain = Maker(0).get();
  if chain.value != 110 { return 46; };
  mutable local option::<int> reassigned = opt.None::<int>();
  reassigned = opt.Some::<int>(91);
  if readOption(reassigned) != 91 { return 47; };
  if sum(1, 2, 3, 4, 5, 6, 7).value != 28 { return 30; };
  const let copySource = CopyItem(90);
  const local let copiedSome = opt.Some(copySource);
  const local let copiedOption = opt.optionWrapper(copySource);
  const local let copiedAccept = res.accept(copySource);
  const local let copiedResult = res.resultWrapper(copySource);
  match copiedSome { Some(v) => { if v.value != 90 { return 31; }; }, None() => return 32 };
  match copiedOption { Some(v) => { if v.value != 90 { return 33; }; }, None() => return 34 };
  match copiedAccept { Ok(v) => { if v.value != 90 { return 35; }; }, Err() => return 36 };
  match copiedResult { Ok(v) => { if v.value != 90 { return 37; }; }, Err() => return 38 };
  return 0;
};
fn main() -> int {
  const long before = af_total_allocations();
  const int status = exercise();
  if status != 0 { return status; };
  if af_total_allocations() != before { return 21; };
  if drops != 21 { return 22; };
  const long beforeHeap = af_total_allocations();
  const let heap = opt.Some(61);
  if af_total_allocations() != beforeHeap + #1 { return 23; };
  match heap { Some(n) => { if n != 61 { return 24; }; }, None() => return 25 };
  const let regular = choose(3);
  if regular.value != 203 { return 39; };
  const let errorSource = new Error("bad");
  const long beforeReject = af_total_allocations();
  const local let err = res.reject::<int>($errorSource);
  if af_total_allocations() != beforeReject { return 40; };
  if readResult(err) != -1 { return 26; };
  if readResult(failure(new Error("bad"))) != -1 { return 27; };
  const local let heapPayload = opt.Some(new LateItem(120));
  const local let stackPayload = opt.Some(LateItem(121));
  match heapPayload { Some(v) => { if v.value != 120 { return 48; }; }, None() => return 49 };
  match stackPayload { Some(v) => { if v.value != 121 { return 50; }; }, None() => return 51 };
  const let optionalPayload = new Item(122);
  const long beforeOptional = af_total_allocations();
  const int dropsBeforeOptional = drops;
  if optionalHeapItem($optionalPayload) != 122 { return 53; };
  if af_total_allocations() != beforeOptional { return 54; };
  if drops != dropsBeforeOptional + 1 { return 55; };
  const long beforeHeapMaybe = af_total_allocations();
  const let heapOption = heapMaybe(123);
  if af_total_allocations() != beforeHeapMaybe + #1 { return 56; };
  match heapOption { Some(n) => { if n != 123 { return 57; }; }, None() => return 58 };
  return 0;
};
)";
  cfg::Config config;
  config.entryPoint = "../" + (dir / "main").string();
  config.outPutFile = (dir / "main").string();
  const bool built = runConfig(config, (dir / "std").string() + "/", 'e');
  const int ran = built ? std::system(config.outPutFile.c_str()) : -1;
  REQUIRE(built);
  REQUIRE(ran == 0);
  fs::remove_all(dir);
}

TEST_CASE("local overloads reject incompatible storage and ownership",
          "[codegen][local][overload][ownership]") {
  namespace fs = std::filesystem;
  std::string body;
  SECTION("local binding cannot own a heap allocation") {
    body =
        "fn main() -> int { const local let value = new Item(); return 0; };";
  }
  SECTION("a local overload cannot fall back to a heap overload") {
    body = R"(
fn value(const int a, const int b) -> local Item { return Item(); };
fn value(const int a) -> Item { return new Item(); };
fn main() -> int { const local let item = value(1); return 0; };
)";
  }
  SECTION("heap consuming parameters reject stack values") {
    body = R"(
fn consume(const Item &&value) -> int { return 0; };
fn main() -> int { return consume(Item()); };
)";
  }
  SECTION("borrowed local parameters cannot be moved out") {
    body = R"(
fn escape(const local Item value) -> local Item { return value; };
fn main() -> int { return 0; };
)";
  }
  SECTION("local consuming parameters cannot escape as heap pointers") {
    body = R"(
fn escape(const local Item &&value) -> Item { return $value; };
fn main() -> int { return 0; };
)";
  }
  SECTION("implicit optional parameters cannot escape as owned options") {
    body = R"(
import option from "Utils/option";
import {optionWrapper} from "Utils/option" under option;
fn escape(?const int value) -> option::<int> { return value; };
fn main() -> int { return 0; };
)";
  }
  SECTION("implicit optional parameters cannot escape through return sugar") {
    body = R"(
import option from "Utils/option";
import {optionWrapper} from "Utils/option" under option;
fn escape(?const int value) -> int? { return value; };
fn main() -> int { return 0; };
)";
  }
  const auto dir = fs::path("tmp/compiler_local_overload_negative");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";
  std::ofstream(source) << ".needs <std>\nclass Item { int value = 1; "
                           "fn init() -> Self { return my; }; };\n"
                        << body;
  CHECK_FALSE(build(source.string(), assembly.string(), cfg::Mutability::Strict,
                    false));
  fs::remove_all(dir);
}

TEST_CASE("local fields cannot escape through owning returns",
          "[codegen][class][local][ownership]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_local_field_return_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";

  std::ofstream(source) << R"(.needs <std>
class Child {};
unique class Parent {
  local Child child;
  fn leak() -> Child { return my.child; };
};
fn main() -> int { return 0; };
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  fs::remove_all(dir);
  CHECK_FALSE(built);
}

TEST_CASE("float literals remain SSE values in every expression context",
          "[codegen][float][regression]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_float_literal_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";
  const auto object = dir / "main.o";

  std::ofstream(source) << R"(.needs <std>
import uni_string from "uni_string";
union Value { Float(float) };
fn echo(float value) -> float { return value; };
fn literal() -> float { return 1.25; };
fn main() -> int {
  mutable float assigned = 0.0;
  assigned = 3.14;
  let formatted = `value = {assigned}`;
  let arithmetic = assigned + echo(literal());
  if arithmetic > 4.0 { return 1; };
  let wrapped = new Value->Float(3.14);
  match wrapped {
    Float(value) => { if value == 3.14 { return 0; }; }
  };
  return 1;
};
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  const auto text = built ? readFile(assembly) : std::string();
  bool integerMoveTouchesXmm = false;
  std::istringstream lines(text);
  for (std::string line; std::getline(lines, line);) {
    if (line.find("movl") != std::string::npos &&
        line.find("%xmm") != std::string::npos)
      integerMoveTouchesXmm = true;
  }
  const int assembled = built ? std::system(("gcc -c " + assembly.string() +
                                             " -o " + object.string())
                                                .c_str())
                              : -1;

  fs::remove_all(dir);
  REQUIRE(built);
  CHECK_FALSE(integerMoveTouchesXmm);
  CHECK(text.find(".asciz\t\"value = %f\"") != std::string::npos);
  CHECK(assembled == 0);
}

TEST_CASE("classes with no owning fields have their no-op destructor elided",
          "[class][ownership][destructor][regression]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_noop_destructor_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";
  const auto object = dir / "main.o";

  std::ofstream(source) << R"(.needs <std>
class Vec3 {};
fn main() -> int {
  const Vec3 value = new Vec3();
  return 0;
};
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  const auto text = built ? readFile(assembly) : std::string();
  const int assembled = built ? std::system(("gcc -c " + assembly.string() +
                                             " -o " + object.string())
                                                .c_str())
                              : -1;

  fs::remove_all(dir);
  REQUIRE(built);
  // Vec3's destructor is provably empty (no user del, no owned fields):
  // dead-del elimination emits no call to it. (The definition may still
  // be generated with the class; nothing invokes it.)
  CHECK(text.find("call\tpub_main$Vec3_del") == std::string::npos);
  CHECK(assembled == 0);
}

TEST_CASE("imported constructors retain their required argument count",
          "[imports][class][constructor][regression]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_imported_constructor_args");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";

  std::ofstream(dir / "Vec3.af") << R"(class Vec3 {
  fn init(float x, float y, float z) -> Self { return my; };
};
)";
  std::ofstream(source) << R"(.needs <std>
import Vec3 from "./Vec3";
fn main() -> int {
  const Vec3 value = new Vec3();
  return 0;
};
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  fs::remove_all(dir);

  CHECK_FALSE(built);
}

TEST_CASE("f-strings keep owned toString results alive while formatting",
          "[codegen][fstring][ownership][regression]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_fstring_owned_tostring");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";
  const auto object = dir / "main.o";

  std::ofstream(source) << R"(.needs <std>
import uni_string from "uni_string";
class Vec3 {
  fn init() -> Self { return my; };
  fn toString() -> uni_string { return `Vec3`; };
};
fn main() -> int {
  const Vec3 value = new Vec3();
  const uni_string rendered = `{value}`;
  return 0;
};
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  const auto text = built ? readFile(assembly) : std::string();
  const int assembled = built ? std::system(("gcc -c " + assembly.string() +
                                             " -o " + object.string())
                                                .c_str())
                              : -1;
  fs::remove_all(dir);

  REQUIRE(built);
  CHECK(text.find("call\tpub_main$Vec3_toString") != std::string::npos);
  CHECK(text.find("call\tpub_uni_string$uni_string_cstr") != std::string::npos);
  CHECK(assembled == 0);
}

TEST_CASE("fstring specifier for i8", "[codegen][fstring]") {
  const auto text = fstringAsmFor("  const i8 x = -128;\n  let r = `v={x}`;", "i8");
  CHECK(text.find("\"v=%t\"") != std::string::npos);
}

TEST_CASE("fstring specifier for i16", "[codegen][fstring]") {
  const auto text =
      fstringAsmFor("  const i16 x = -30000;\n  let r = `v={x}`;", "i16");
  CHECK(text.find("\"v=%w\"") != std::string::npos);
}

TEST_CASE("fstring specifier for i32", "[codegen][fstring]") {
  const auto text =
      fstringAsmFor("  const i32 x = -123456789;\n  let r = `v={x}`;", "i32");
  CHECK(text.find("\"v=%d\"") != std::string::npos);
}

TEST_CASE("fstring specifier for i64", "[codegen][fstring]") {
  const auto text = fstringAsmFor(
      "  const i64 x = #1234567890123456789;\n  let r = `v={x}`;", "i64");
  CHECK(text.find("\"v=%l\"") != std::string::npos);
}

TEST_CASE("fstring specifier for u8", "[codegen][fstring]") {
  const auto text = fstringAsmFor("  const u8 x = 255;\n  let r = `v={x}`;", "u8");
  CHECK(text.find("\"v=%T\"") != std::string::npos);
}

TEST_CASE("fstring specifier for u16", "[codegen][fstring]") {
  const auto text =
      fstringAsmFor("  const u16 x = 65535;\n  let r = `v={x}`;", "u16");
  CHECK(text.find("\"v=%W\"") != std::string::npos);
}

TEST_CASE("fstring specifier for u32", "[codegen][fstring]") {
  const auto text = fstringAsmFor(
      "  const u32 two = 2000000000;\n  const u32 x = two + two;\n  let r = "
      "`v={x}`;",
      "u32");
  CHECK(text.find("\"v=%u\"") != std::string::npos);
}

TEST_CASE("fstring specifier for u64", "[codegen][fstring]") {
  const auto text = fstringAsmFor(
      "  const u64 zero = 0;\n  const u64 x = zero - 1;\n  let r = `v={x}`;",
      "u64");
  CHECK(text.find("\"v=%U\"") != std::string::npos);
}

TEST_CASE("fstring specifier for isize", "[codegen][fstring]") {
  const auto text = fstringAsmFor(
      "  mutable isize x = 987654321;\n  x = x * 10;\n  x = x * -1;\n  let r = "
      "`v={x}`;",
      "isize");
  CHECK(text.find("\"v=%l\"") != std::string::npos);
}

TEST_CASE("fstring specifier for usize", "[codegen][fstring]") {
  const auto text = fstringAsmFor(
      "  const usize base = 123456789;\n  const usize x = base * 100 + 1;\n  "
      "let r = `v={x}`;",
      "usize");
  CHECK(text.find("\"v=%U\"") != std::string::npos);
}

TEST_CASE("fstring specifier for short", "[codegen][fstring]") {
  const auto text =
      fstringAsmFor("  const short x = -30000;\n  let r = `v={x}`;", "short");
  CHECK(text.find("\"v=%w\"") != std::string::npos);
}

TEST_CASE("fstring specifier for long", "[codegen][fstring]") {
  const auto text = fstringAsmFor(
      "  const long x = #987654321098765432;\n  let r = `v={x}`;", "long");
  CHECK(text.find("\"v=%l\"") != std::string::npos);
}

TEST_CASE("fstring specifier for byte", "[codegen][fstring]") {
  const auto text =
      fstringAsmFor("  const byte x = 200;\n  let r = `v={x}`;", "byte");
  CHECK(text.find("\"v=%T\"") != std::string::npos);
}

TEST_CASE("fstring specifier for int (control)", "[codegen][fstring]") {
  const auto text =
      fstringAsmFor("  const int x = -42;\n  let r = `v={x}`;", "intctl");
  CHECK(text.find("\"v=%d\"") != std::string::npos);
}

TEST_CASE("imported union aliases preserve float operand metadata",
          "[imports][union][float][regression]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_imported_union_float_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";
  const auto object = dir / "main.o";

  std::ofstream(dir / "Value.af") << R"(export unique union DBValue {
  Float(float)
};
)";
  std::ofstream(source) << R"(.needs <std>
import DBValue from "./Value";
fn main() -> int {
  let wrapped = new DBValue->Float(3.14);
  match wrapped {
    Float(value) => { if value == 3.14 { return 0; }; }
  };
  return 1;
};
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  const auto text = built ? readFile(assembly) : std::string();
  bool integerMoveTouchesXmm = false;
  std::istringstream lines(text);
  for (std::string line; std::getline(lines, line);) {
    if (line.find("movl") != std::string::npos &&
        line.find("%xmm") != std::string::npos)
      integerMoveTouchesXmm = true;
  }
  const int assembled = built ? std::system(("gcc -c " + assembly.string() +
                                             " -o " + object.string())
                                                .c_str())
                              : -1;
  fs::remove_all(dir);
  REQUIRE(built);
  CHECK_FALSE(integerMoveTouchesXmm);
  CHECK(text.find("movss") != std::string::npos);
  CHECK(assembled == 0);
}

TEST_CASE("explicitly sold union payload is evaluated once",
          "[union][ownership][regression]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_union_sold_payload_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";

  std::ofstream(source) << R"(.needs <std>
import uni_string from "uni_string";

unique union Value { Text(uni_string) };

fn wrap(uni_string &&value) -> Value {
  return new Value->Text($value);
};

fn main() -> int {
  const Value wrapped = wrap(new uni_string("text"));
  return 0;
};
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  const auto text = built ? readFile(assembly) : std::string();
  fs::remove_all(dir);
  REQUIRE(built);
  CHECK(text.find("pub_main$Value_del:") != std::string::npos);
  CHECK(text.find("call\tpub_uni_string$uni_string_del") != std::string::npos);
  CHECK(text.find("call\tpub_uni_string$uni_string___transfer_to__") != std::string::npos);
  CHECK(text.find("call\taf_free") != std::string::npos);
}

TEST_CASE("owning union falls back to byte transfer without a transfer hook",
          "[union][ownership][regression]") {
  namespace fs = std::filesystem;
  struct RestoreWorkingDirectory {
    fs::path previous = fs::current_path();
    ~RestoreWorkingDirectory() { fs::current_path(previous); }
  } restoreWorkingDirectory;
  fs::current_path(fs::path(getExePath()).parent_path().parent_path());
  const auto dir = fs::path("tmp/compiler_union_raw_transfer_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);

  // The Payload_endScope assertion used to grep Value_del's body for
  // the call; endScope is a leaf, so asm inlining now splices it into
  // the union destructor and the call text is gone. The case now also
  // runs the program: endScope increments a counter when the union's
  // destruction cleans the payload up, so a Value_del that stopped
  // dispatching to the payload fails the run instead. The structural
  // assertions inlining cannot disturb — the union destructor exists,
  // no transfer hook is synthesized (the byte-transfer fallback this
  // case is named for), and the shell free is emitted — stay as-is.
  std::ofstream(dir / "main.af") << R"(.needs <std>
int af_live_blocks();
mutable int drops = 0;
shared class Payload {
  int value = value;
  fn init(int value) -> Self { return my; };
  fn endScope() -> void { drops = drops + 1; };
};

unique union Value { Item(Payload) };

fn make() -> void {
  const Value wrapped = new Value->Item(new Payload(7));
  return;
};
fn main() -> int {
  const int blocks = af_live_blocks();
  make();
  if drops != 1 { return 1; };
  if af_live_blocks() != blocks { return 2; };
  return 0;
};
)";

  cfg::Config config;
  config.asm_ = true;
  config.entryPoint = "../" + (dir / "main").string();
  config.outPutFile = (dir / "main").string();
  REQUIRE(runConfig(config, "libraries/std/", 'e'));
  const auto text = readFile(dir / "main.s");
  const int ran = std::system(("timeout 10s " + config.outPutFile).c_str());
  fs::remove_all(dir);

  CHECK(ran == 0);
  // Symbol suffixes, not full pub_main$ names: this case now builds
  // through runConfig, whose module prefix is path-derived.
  CHECK(text.find("$Value_del:") != std::string::npos);
  CHECK(text.find("$Payload___transfer_to__") == std::string::npos);
  CHECK(text.find("call\taf_free") != std::string::npos);
}

TEST_CASE("automatic transfers copy receiver bytes instead of its stack slot",
          "[ownership][transfer][regression]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_transfer_receiver_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";

  std::ofstream(source) << R"(.needs <std>
unique class Payload {
  int value = value;
  fn init(int value) -> Self { return my; };
};

fn main() -> int {
  const Payload payload = new Payload(7);
  return 0;
};
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  const auto text = built ? readFile(assembly) : std::string();
  fs::remove_all(dir);

  REQUIRE(built);
  const auto transferStart = text.find("pub_main$Payload___transfer_to__:");
  REQUIRE(transferStart != std::string::npos);
  const auto copyCall = text.find("call\taf_memcpy", transferStart);
  REQUIRE(copyCall != std::string::npos);
  const auto transferPrefix =
      text.substr(transferStart, copyCall - transferStart);
  const auto receiverLoad = transferPrefix.find("movq\t-");
  REQUIRE(receiverLoad != std::string::npos);
  const auto receiverEnd = transferPrefix.find(",%r15", receiverLoad);
  REQUIRE(receiverEnd != std::string::npos);
  const auto receiverSlot = transferPrefix.substr(
      receiverLoad + std::string("movq\t").size(),
      receiverEnd - (receiverLoad + std::string("movq\t").size()));
  CHECK(receiverSlot.find("(%rbp)") != std::string::npos);
  CHECK(transferPrefix.find("lea\t" + receiverSlot + ",%rax") ==
        std::string::npos);
}

TEST_CASE("integer immediates use the width of long comparisons",
          "[codegen][long][comparison][regression]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_long_comparison_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";

  std::ofstream(source) << R"(fn differs(long value) -> bool {
  return value != -1;
};
fn main() -> int {
  if differs(#-1) { return 1; };
  return 0;
};
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  const auto text = built ? readFile(assembly) : std::string();
  fs::remove_all(dir);

  REQUIRE(built);
  CHECK(text.find("movq\t$-1") != std::string::npos);
  CHECK(text.find("movl\t$4294967295") == std::string::npos);
}

TEST_CASE("class allocations use the realized decorated layout",
          "[codegen][class][layout][regression]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_decorated_layout_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";

  const bool decoratorFirst = GENERATE(true, false);
  INFO("import decorator first: " << decoratorFirst);
  std::ofstream(source)
      << ".needs <std>\n"
      << (decoratorFirst ? "import Render from \"Utils/Error/Render\";\n"
                           "import Error from \"Utils/Error\";\n"
                         : "import Error from \"Utils/Error\";\n"
                           "import Render from \"Utils/Error/Render\";\n")
      << R"(fn make() -> Error { return new Error("layout"); };
fn main() -> int { return 0; };
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  const auto text = built ? readFile(assembly) : std::string();
  fs::remove_all(dir);

  REQUIRE(built);
  // Error stores four pointers, its _hasMessage bool, and the Render
  // decorator's inline int: 32 + 1 + 4 realized as a 40-byte allocation.
  // af_malloc takes a usize size, so the size is materialized with a
  // 64-bit move.
  CHECK(text.find("movq\t$40,%rax") != std::string::npos);
  CHECK(text.find("call\tpub_Utils$Error$Error_init") != std::string::npos);
}

TEST_CASE("nested new uses finalized class layouts", "[codegen][new]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_nested_new_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";
  const auto innerImportedSource = dir / "inner_imported.af";
  const auto innerImportedAssembly = dir / "inner_imported.s";
  const auto bothImportedSource = dir / "both_imported.af";
  const auto bothImportedAssembly = dir / "both_imported.s";

  std::ofstream(source) << R"(.needs <std>
fn allocBytes(const int size) -> adr {
  return af_malloc(size as wrap usize);
};
fn copyBytes(adr dst, immutable adr src, const int size) -> void {
  af_memcpy(dst, src, size as wrap usize);
};
unique class View {
  adr data = data;
  int size = size;
  fn init(adr data, int size) -> Self { return my; };
};
unique class Owner {
  adr data = allocBytes(view.size);
  int size = view.size;
  fn init(immutable View&& view) -> Self {
    copyBytes(my.data, view.data, my.size);
    delete view;
    return my;
  };
};
fn make(adr bytes, int size) -> Owner {
  return new Owner(new View(bytes, size));
};
fn main() -> int { return 0; };
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  const auto text = built ? readFile(assembly) : std::string();

  std::ofstream(dir / "ViewOnly.af") << R"(.needs <std>
unique class View {
  adr data = data;
  int size = size;
  fn init(adr data, int size) -> Self { return my; };
};
)";
  std::ofstream(innerImportedSource) << R"(.needs <std>
import View from "./ViewOnly";
fn allocBytes(const int size) -> adr {
  return af_malloc(size as wrap usize);
};
fn copyBytes(adr dst, immutable adr src, const int size) -> void {
  af_memcpy(dst, src, size as wrap usize);
};
unique class Owner {
  adr data = allocBytes(view.size);
  int size = view.size;
  fn init(immutable View&& view) -> Self {
    copyBytes(my.data, view.data, my.size);
    delete view;
    return my;
  };
};
fn make(adr bytes, int size) -> Owner {
  return new Owner(new View(bytes, size));
};
fn main() -> int { return 0; };
)";
  const bool innerImportedBuilt =
      build(innerImportedSource.string(), innerImportedAssembly.string(),
            cfg::Mutability::Strict, false);
  const auto innerImportedText =
      innerImportedBuilt ? readFile(innerImportedAssembly) : std::string();

  std::ofstream(dir / "Models.af") << R"(.needs <std>
fn allocBytes(const int size) -> adr {
  return af_malloc(size as wrap usize);
};
fn copyBytes(adr dst, immutable adr src, const int size) -> void {
  af_memcpy(dst, src, size as wrap usize);
};
unique class ImportedView {
  adr data = data;
  int size = size;
  fn init(adr data, int size) -> Self { return my; };
};
unique class ImportedOwner {
  adr data = allocBytes(view.size);
  int size = view.size;
  fn init(ImportedView&& view) -> Self {
    copyBytes(my.data, view.data, my.size);
    delete view;
    return my;
  };
};
)";
  std::ofstream(bothImportedSource) << R"(.needs <std>
import ImportedView, ImportedOwner from "./Models";
fn make(adr bytes, int size) -> ImportedOwner {
  return new ImportedOwner(new ImportedView(bytes, size));
};
fn main() -> int { return 0; };
)";
  const bool bothImportedBuilt =
      build(bothImportedSource.string(), bothImportedAssembly.string(),
            cfg::Mutability::Strict, false);
  const auto bothImportedText =
      bothImportedBuilt ? readFile(bothImportedAssembly) : std::string();
  fs::remove_all(dir);

  REQUIRE(built);
  CHECK(text.find("$12") != std::string::npos);
  CHECK(text.find("movl\t$1,%eax") == std::string::npos);
  REQUIRE(innerImportedBuilt);
  CHECK(innerImportedText.find("$12") != std::string::npos);
  CHECK(innerImportedText.find("movl\t$1,%eax") == std::string::npos);
  REQUIRE(bothImportedBuilt);
  CHECK(bothImportedText.find("$12") != std::string::npos);
  CHECK(bothImportedText.find("movl\t$1,%eax") == std::string::npos);
}

TEST_CASE("non-callable fields are rejected before indirect call lowering",
          "[codegen][call][regression]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_noncallable_field_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);

  const std::vector<std::pair<std::string, std::string>> fields = {
      {"int", "int value = 1;"},
      {"class", "Child value = new Child();"},
  };
  for (const auto &[name, declaration] : fields) {
    const auto source = dir / (name + ".af");
    const auto assembly = dir / (name + ".s");
    std::ofstream(source)
        << ".needs <std>\n"
        << "class Child { fn init() -> Self { return my; }; };\n"
        << "unique class Buffer {\n  " << declaration << "\n"
        << "  fn init() -> Self { return my; };\n};\n"
        << "fn main() -> int {\n"
        << "  let buffer = new Buffer();\n"
        << "  let invalid = buffer.value();\n"
        << "  return 0;\n};\n";

    const bool built = build(source.string(), assembly.string(),
                             cfg::Mutability::Strict, false);
    const auto text = fs::exists(assembly) ? readFile(assembly) : std::string();
    CHECK_FALSE(built);
    CHECK(text.find("call\t*%r11") == std::string::npos);
  }
  fs::remove_all(dir);
}

TEST_CASE("adr fields remain callable as untyped function pointers",
          "[codegen][call][function-pointer][regression]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_adr_field_call_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";
  const auto runtime = dir / "runtime.c";
  const auto executable = dir / "main";

  std::ofstream(source) << R"(.needs <std>
class Callable {
  int bias = bias;
  adr foo = foo;
  fn init(int bias, adr foo) -> Self { return my; };
  adr invoke(int value) { return my.foo(value); };
};
adr memberCallback(Callable receiver, int value);
adr standaloneCallback(int value);
fn main() -> int {
  let callable = new Callable(37, memberCallback);
  const adr memberRaw = callable.invoke(5);
  adr standalone = standaloneCallback;
  const adr standaloneRaw = standalone(5);
  if (memberRaw as int) != 42 { return 1; };
  if (standaloneRaw as int) != 6 { return 2; };
  return 0;
};
)";
  std::ofstream(runtime) << R"(#include <stddef.h>
struct Callable { int bias; void *foo; };
static unsigned char storage[64];
static int memberResult;
static int standaloneResult;
void *af_malloc(int size) { (void)size; return storage; }
int af_free(void *pointer) { (void)pointer; return 0; }
int af_memcpy(void *destination, const void *source, int size) {
  unsigned char *out = destination;
  const unsigned char *in = source;
  for (int index = 0; index < size; ++index)
    out[index] = in[index];
  return 0;
}
void *memberCallback(struct Callable *receiver, int value) {
  memberResult = receiver->bias + value;
  return &memberResult;
}
void *standaloneCallback(int value) {
  standaloneResult = value + 1;
  return &standaloneResult;
}
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  const auto text = built ? readFile(assembly) : std::string();
  const int linked =
      built ? std::system(("gcc -no-pie " + assembly.string() + " " +
                           runtime.string() + " -o " + executable.string())
                              .c_str())
            : -1;
  const int ran = linked == 0 ? std::system(executable.string().c_str()) : -1;
  fs::remove_all(dir);

  REQUIRE(built);
  CHECK(text.find("call\t*%r11") != std::string::npos);
  REQUIRE(linked == 0);
  CHECK(ran == 0);
}

TEST_CASE("computed pointer expressions are valid store targets",
          "[parser][codegen][pointer-store]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_pointer_store_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";
  const auto object = dir / "main.o";

  std::ofstream(source) << R"(.needs <std>
fn end(adr bytes, int size) -> adr { return bytes + size; };
fn main() -> int {
  adr bytes = af_malloc(4);
  bytes =: 'a';
  (bytes) =: 'b';
  (bytes + 1) =: 'c';
  end(bytes, 2) =: 'd';
  return 0;
};
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  const int assembled = built ? std::system(("gcc -c " + assembly.string() +
                                             " -o " + object.string())
                                                .c_str())
                              : -1;
  const auto text = built ? readFile(assembly) : std::string();
  fs::remove_all(dir);

  REQUIRE(built);
  CHECK(assembled == 0);
  CHECK(text.find("movb\t%al,(%r11)") != std::string::npos);
}

TEST_CASE("return await does not consume a continuation state while probing",
          "[async][return][regression]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_return_await_state_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";
  const auto object = dir / "main.o";

  std::ofstream(source) << R"(.needs <std>
.needs <Async.gs>
async fn value() -> int { return 7; };
async fn forward() -> int { return await value(); };
fn main() -> int { return 0; };
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  const auto text = built ? readFile(assembly) : std::string();
  const int assembled = built ? std::system(("gcc -c " + assembly.string() +
                                             " -o " + object.string())
                                                .c_str())
                              : -1;
  fs::remove_all(dir);

  REQUIRE(built);
  CHECK(assembled == 0);
  CHECK(text.find("__af_async_state___af_async_body_forward_1:") !=
        std::string::npos);
  CHECK(text.find("__af_async_state___af_async_body_forward_2") ==
        std::string::npos);
}

TEST_CASE("return probing does not discard generic function specializations",
          "[generics][return][regression]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_return_generic_probe_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";
  const auto object = dir / "main.o";

  std::ofstream(source) << R"(.needs <std>
import {Some, optionWrapper} from "Utils/option" under opt;
unique class Value { fn init() -> Self { return my; }; };
fn wrap(Value &&value) -> Value? { return opt.Some($value); };
fn main() -> int {
  const Value value = new Value();
  const let wrapped = wrap($value);
  return 0;
};
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  const auto text = built ? readFile(assembly) : std::string();
  const int assembled = built ? std::system(("gcc -c " + assembly.string() +
                                             " -o " + object.string())
                                                .c_str())
                              : -1;
  fs::remove_all(dir);

  REQUIRE(built);
  CHECK(assembled == 0);
  CHECK(text.find("option.Some") != std::string::npos);
  // Value is an empty unique class, so option<Value>'s synthesized
  // destructor only writes the invalid tag: dead-del elimination removes
  // it, and with no references the definition is not emitted either.
  CHECK(
      text.find(
          "pub_Utils$option$option__std__generic__start__main$Value__std__generic__end___del:") ==
      std::string::npos);
}

TEST_CASE("classes and unions own by default with an explicit shared opt-out",
          "[ownership][defaults][regression]") {
  namespace fs = std::filesystem;
  struct RestoreWorkingDirectory {
    fs::path previous = fs::current_path();
    ~RestoreWorkingDirectory() { fs::current_path(previous); }
  } restoreWorkingDirectory;
  fs::current_path(fs::path(getExePath()).parent_path().parent_path());
  const auto dir = fs::path("tmp/compiler_ownership_defaults_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);

  // This case used to grep the emitted asm for the Resource_del and
  // SharedResource_endScope calls. Both are leaves, so asm inlining now
  // splices them into their callers and the call text is gone. The case
  // instead runs the program and counts the cleanups: the unique
  // Resource must be destroyed through del — directly and through the
  // union's destructor dispatch — while the shared SharedResource must
  // be cleaned through endScope. The two dispatches are mutually
  // exclusive, so observing endScope fire is also the proof the shared
  // value was not descoped as unique (and vice versa).
  std::ofstream(dir / "main.af") << R"(.needs <std>
mutable int delDrops = 0;
mutable int scopeDrops = 0;
class Resource {
  fn init() -> Self { return my; };
  fn del() -> void { delDrops = delDrops + 1; };
};
union Choice { Item(Resource), Empty };
shared class SharedResource {
  fn init() -> Self { return my; };
  fn endScope() -> void { scopeDrops = scopeDrops + 1; };
};
fn make() -> void {
  const Resource resource = new Resource();
  const Choice choice = new Choice->Item(new Resource());
  const Choice empty = new Choice->Empty();
  const SharedResource shared = new SharedResource();
  return;
};
fn main() -> int {
  make();
  if delDrops != 2 { return 1; };
  if scopeDrops != 1 { return 2; };
  return 0;
};
)";

  cfg::Config config;
  config.entryPoint = "../" + (dir / "main").string();
  config.outPutFile = (dir / "main").string();
  REQUIRE(runConfig(config, "libraries/std/", 'e'));
  const int ran = std::system(("timeout 10s " + config.outPutFile).c_str());
  fs::remove_all(dir);

  CHECK(ran == 0);
}

TEST_CASE("union lifecycle dispatch covers scope delete and nested payloads",
          "[union][ownership][lifecycle][regression]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_union_lifecycle_dispatch_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";
  const auto runtime = dir / "runtime.c";
  const auto executable = dir / "main";

  std::ofstream(source) << R"(.needs <std>
fn recordPayloadDrop() -> void;
fn checkCleanup() -> int;

class Payload {
  fn init() -> Self { return my; };
  fn del() -> void { recordPayloadDrop(); return; };
};

union Inner {
  Resource(Payload),
  Primitive(int)
};

union Outer {
  Nested(Inner),
  Primitive(int)
};

fn scoped() -> void {
  const Outer value = new Outer->Nested(
    new Inner->Resource(new Payload()));
  return;
};

fn main() -> int {
  scoped();
  const Outer value = new Outer->Primitive(7);
  delete value;
  return checkCleanup();
};
)";
  std::ofstream(runtime) << R"(#include <stdlib.h>
#include <string.h>
static void *live[4];
static int allocations;
static int frees;
static int payloadDrops;
void *af_malloc(int size) {
  if (allocations == 4) abort();
  void *pointer = calloc(1, size > 0 ? (size_t)size : 1);
  if (!pointer) abort();
  live[allocations++] = pointer;
  return pointer;
}
int af_free(void *pointer) {
  for (int i = 0; i < allocations; ++i) {
    if (live[i] && live[i] == pointer) {
      live[i] = NULL;
      ++frees;
      free(pointer);
      return 0;
    }
  }
  abort();
}
int af_memcpy(void *destination, const void *source, int size) {
  memcpy(destination, source, (size_t)size);
  return 0;
}
void recordPayloadDrop(void) { ++payloadDrops; }
int checkCleanup(void) {
  return allocations == 4 && frees == 4 && payloadDrops == 1 ? 0 : 1;
}
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  const auto text = built ? readFile(assembly) : std::string();
  const int linked =
      built ? std::system(
                  ("gcc -no-pie -mstackrealign -mincoming-stack-boundary=3 " +
                   assembly.string() + " " + runtime.string() + " -o " +
                   executable.string())
                      .c_str())
            : -1;
  const int ran = linked == 0 ? std::system(executable.string().c_str()) : -1;
  fs::remove_all(dir);

  REQUIRE(built);
  REQUIRE(linked == 0);
  CHECK(ran == 0);
  CHECK(text.find("pub_main$Inner_del:") != std::string::npos);
  CHECK(text.find("pub_main$Outer_del:") != std::string::npos);
  CHECK(text.find("call\tpub_main$Payload_del") != std::string::npos);
  CHECK(text.find("call\tpub_main$Inner_del") != std::string::npos);
  // An explicit return and the fallthrough epilogue can each contain cleanup
  // instructions. The runtime checks above verify only one path executes.
  CHECK(text.find("call\tpub_main$Outer_del") != std::string::npos);
  CHECK(text.find("call\taf_free") != std::string::npos);
}

TEST_CASE("explicit delete releases an owned class-valued field shell",
          "[class][ownership][delete][regression]") {
  namespace fs = std::filesystem;
  struct RestoreWorkingDirectory {
    fs::path previous = fs::current_path();
    ~RestoreWorkingDirectory() { fs::current_path(previous); }
  } restoreWorkingDirectory;
  fs::current_path(fs::path(getExePath()).parent_path().parent_path());
  const auto dir = fs::path("tmp/compiler_class_field_delete_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);

  // The field-delete assertions used to grep Owner_del's body for the
  // Resource_del call and an af_free within 500 bytes of it.
  // Resource_del is a leaf, so asm inlining now splices it into
  // Owner_del and the call text (and the byte-distance check built on
  // it) is gone. The case now also runs the program: Resource_del
  // increments a counter, so if Owner_del's `delete my.resource` stops
  // destroying the field the run fails, and af_live_blocks returning to
  // baseline proves both shells — the field's and the owner's — were
  // released. The Owner_del definition check stays: the destructor
  // itself is not a leaf call site and inlining cannot disturb it.
  std::ofstream(dir / "main.af") << R"(.needs <std>
int af_live_blocks();
mutable int drops = 0;
shared safe class Resource {
  fn init() -> Self { return my; };
  fn del() -> void { drops = drops + 1; };
};

unique class Owner {
  private Resource resource = new Resource();
  fn init() -> Self { return my; };
  fn del() -> void {
    delete my.resource;
  };
};

fn make() -> void {
  const Owner owner = new Owner();
  delete owner;
  return;
};
fn main() -> int {
  const int blocks = af_live_blocks();
  make();
  if drops != 1 { return 1; };
  if af_live_blocks() != blocks { return 2; };
  return 0;
};
)";

  cfg::Config config;
  config.asm_ = true;
  config.entryPoint = "../" + (dir / "main").string();
  config.outPutFile = (dir / "main").string();
  REQUIRE(runConfig(config, "libraries/std/", 'e'));
  const auto text = readFile(dir / "main.s");
  const int ran = std::system(("timeout 10s " + config.outPutFile).c_str());
  fs::remove_all(dir);

  CHECK(ran == 0);
  // Symbol suffix, not the full pub_main$ name: this case now builds
  // through runConfig, whose module prefix is path-derived.
  CHECK(text.find("$Owner_del:") != std::string::npos);
}

TEST_CASE("owned chained union receivers are cleaned after primitive results",
          "[union][ownership][temporary][regression]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_union_chain_cleanup_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";

  std::ofstream(source) << R"(.needs <std>
unique class Payload {
  fn init() -> Self { return my; };
};

unique union Mixed {
  Number(int),
  Item(Payload)

  safe fn read() -> int {
    match my {
      Number(value) => return value,
      Item() => return 0
    };
  };
};

fn main() -> int {
  return new Mixed->Number(7).read() - 7;
};
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  const auto text = built ? readFile(assembly) : std::string();
  fs::remove_all(dir);

  REQUIRE(built);
  const auto mainStart = text.find("main:");
  REQUIRE(mainStart != std::string::npos);
  const auto readCall = text.find("call\tpub_main$Mixed_read", mainStart);
  REQUIRE(readCall != std::string::npos);
  // Both Mixed variants are trivially destructible (int; empty Payload),
  // so the temp's del is elided; the heap shell is still released.
  const auto delCall = text.find("call\tpub_main$Mixed_del", readCall);
  CHECK(delCall == std::string::npos);
  const auto freeCall = text.find("call\taf_free", readCall);
  CHECK(freeCall != std::string::npos);
}

TEST_CASE("inline vector moves release source shells and destroy owned fields",
          "[vector][ownership][transfer][regression]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/compiler_vector_inline_move_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto assembly = dir / "main.s";

  std::ofstream(source) << R"(.needs <std>
import vector from "Collections/Vector";

unique class Child {
  int value = value;
  fn init(int value) -> Self { return my; };
};

unique class Item {
  Child child = $child;
  fn init(Child &&child) -> Self { return my; };
};

fn main() -> int {
  let items = new vector::<Item>();
  items.push_back(new Item(new Child(7)));
  items.set(0, new Item(new Child(8)));
  items.insert(0, new Item(new Child(9)));
  delete items;
  return 0;
};
)";

  const bool built =
      build(source.string(), assembly.string(), cfg::Mutability::Strict, false);
  const auto text = built ? readFile(assembly) : std::string();
  fs::remove_all(dir);

  REQUIRE(built);
  const auto itemDel = text.find("pub_main$Item_del:");
  const auto itemInvalidate = text.find("pub_main$Item___invalidate__:", itemDel);
  REQUIRE(itemDel != std::string::npos);
  REQUIRE(itemInvalidate != std::string::npos);
  const auto itemDelBody = text.substr(itemDel, itemInvalidate - itemDel);
  const auto firstFieldLoad = itemDelBody.find("movq\t0(%r14),%r15");
  REQUIRE(firstFieldLoad != std::string::npos);
  CHECK(itemDelBody.find("call\tpub_main$Child_del") != std::string::npos);
  CHECK(itemDelBody.find("call\taf_free") != std::string::npos);

  // Element moves are delegated to raw_buffer: the transfer and the
  // source-shell free live in the raw_buffer operation's body, wherever it
  // was emitted, not in the vector method that delegates to it.
  const auto bufferWrite = text.find(
      "pub_Collections$raw_buffer$raw_buffer__std__generic__start__main$Item__std__generic__end___write:");
  REQUIRE(bufferWrite != std::string::npos);
  const auto bufferWriteBody = text.substr(
      bufferWrite, text.find("\npub_", bufferWrite + 1) - bufferWrite);
  const auto writeTransfer =
      bufferWriteBody.find("call\tpub_main$Item___transfer_to__");
  REQUIRE(writeTransfer != std::string::npos);
  CHECK(bufferWriteBody.find("call\taf_free", writeTransfer) !=
        std::string::npos);
  const auto bufferReplace = text.find(
      "pub_Collections$raw_buffer$raw_buffer__std__generic__start__main$Item__std__generic__end___"
      "replace:");
  REQUIRE(bufferReplace != std::string::npos);
  const auto bufferReplaceBody = text.substr(
      bufferReplace, text.find("\npub_", bufferReplace + 1) - bufferReplace);
  const auto replaceTransfer =
      bufferReplaceBody.find("call\tpub_main$Item___transfer_to__");
  REQUIRE(replaceTransfer != std::string::npos);
  CHECK(bufferReplaceBody.find("call\taf_free", replaceTransfer) !=
        std::string::npos);

  const auto push = text.find(
      "pub_Collections$Vector$vector__std__generic__start__main$Item__std__generic__end___push_back:");
  REQUIRE(push != std::string::npos);
  const auto pushBody =
      text.substr(push, text.find("\npub_", push + 1) - push);
  CHECK(pushBody.find("call\tpub_Collections$raw_buffer$raw_buffer__std__generic__start__main$Item__std__"
                      "generic__end___write") != std::string::npos);
  const auto set = text.find(
      "pub_Collections$Vector$vector__std__generic__start__main$Item__std__generic__end___set:");
  REQUIRE(set != std::string::npos);
  const auto setBody = text.substr(set, text.find("\npub_", set + 1) - set);
  CHECK(setBody.find("call\tpub_Collections$raw_buffer$raw_buffer__std__generic__start__main$Item__std__"
                     "generic__end___replace") != std::string::npos);
  const auto insert = text.find(
      "pub_Collections$Vector$vector__std__generic__start__main$Item__std__generic__end___insert:");
  REQUIRE(insert != std::string::npos);
  const auto insertBody =
      text.substr(insert, text.find("\npub_", insert + 1) - insert);
  CHECK(insertBody.find("call\tpub_Collections$raw_buffer$raw_buffer__std__generic__start__main$Item__"
                        "std__generic__end___write") != std::string::npos);
  const auto vectorDel = text.find(
      "pub_Collections$Vector$vector__std__generic__start__main$Item__std__generic__end___del:");
  REQUIRE(vectorDel != std::string::npos);
  CHECK(text.find("call\tpub_main$Item_del", vectorDel) != std::string::npos);
}

TEST_CASE("async arguments survive dispatch and suspension",
          "[async][codegen][runtime][regression]") {
  namespace fs = std::filesystem;
  struct RestoreWorkingDirectory {
    fs::path previous = fs::current_path();
    ~RestoreWorkingDirectory() { fs::current_path(previous); }
  } restoreWorkingDirectory;
  fs::current_path(fs::path(getExePath()).parent_path().parent_path());
  const auto dir = fs::path("tmp/compiler_async_arguments_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  std::ofstream(dir / "main.af") << R"(.needs <std>
.needs <Async>
class Probe {
  int value = 37;
  fn init() -> Self { return my; };
  fn read() -> int { return my.value; };
};
async fn zero() -> int { yield; return 11; };
async fn one(const int value) -> int {
  if value != 19 { return 1; };
  yield;
  return value;
};
async fn two(const int value, Probe probe) -> int {
  if value != 23 { return 1; };
  if probe.read() != 37 { return 2; };
  yield;
  return value + probe.read();
};
async fn six(const int a, const int b, const int c,
             const int d, const int e, const int f) -> int {
  if a != 2 { return 1; };
  if b != 3 { return 2; };
  if c != 5 { return 3; };
  if d != 7 { return 4; };
  if e != 11 { return 5; };
  if f != 13 { return 6; };
  yield;
  if a != 2 { return 7; };
  if b != 3 { return 8; };
  if c != 5 { return 9; };
  if d != 7 { return 10; };
  if e != 11 { return 11; };
  if f != 13 { return 12; };
  return 41;
};
async fn main() -> int {
  const int noArgs = await zero();
  if noArgs != 11 { return 1; };
  const int oneArg = await one(19);
  if oneArg != 19 { return 2; };
  const Probe probe = new Probe();
  const int twoArgs = await two(23, probe);
  if twoArgs != 60 { return 3; };
  const int sixArgs = await six(2, 3, 5, 7, 11, 13);
  if sixArgs != 41 { return 4; };
  return 0;
};
)";
  cfg::Config config;
  config.entryPoint = "../" + (dir / "main").string();
  config.outPutFile = (dir / "main").string();
  REQUIRE(runConfig(config, "libraries/std/", 'e'));
  const int ran = std::system(("timeout 10s " + config.outPutFile).c_str());
  CHECK(ran == 0);
  fs::remove_all(dir);
}

TEST_CASE("vector lookups borrow existing async worker handles",
          "[async][vector][loan][runtime][regression]") {
  namespace fs = std::filesystem;
  struct RestoreWorkingDirectory {
    fs::path previous = fs::current_path();
    ~RestoreWorkingDirectory() { fs::current_path(previous); }
  } restoreWorkingDirectory;
  fs::current_path(fs::path(getExePath()).parent_path().parent_path());
  const auto dir = fs::path("tmp/compiler_async_vector_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  std::ofstream(dir / "main.af") << R"(.needs <std>
.needs <asm>
import {worker} from "concurrency" under async;
import AsyncResult from "concurrency";
import vector from "Collections/Vector";
fn frameWorker(const adr value) -> adr : async.worker::<adr> {
  return value;
};
fn main() -> int {
  const int marker = 42;
  const vector::<AsyncResult::<adr>> workers = [frameWorker(?marker)];
  mutable int seen = 0;
  foreach worker in workers {
    if worker.await() != ?marker { return 1; };
    seen = seen + 1;
  };
  if seen != 1 { return 2; };
  const let worker = workers.get(0).expect("missing worker");
  if worker.await() != ?marker { return 3; };
  if workers.get(2).isSome() { return 4; };
  if workers.get(1).isSome() { return 5; };
  return 0;
};
)";
  cfg::Config config;
  config.asm_ = true;
  config.entryPoint = "../" + (dir / "main").string();
  config.outPutFile = (dir / "main").string();
  REQUIRE(runConfig(config, "libraries/std/", 'e'));
  const auto assembly = readFile(dir / "main.s");
  const std::string handle =
      "concurrency$AsyncResult__std__generic__start__adr__std__generic__end__";
  const auto getStart = assembly.find("pub_Collections$Vector$vector__std__generic__start__" +
                                      handle + "__std__generic__end___get:");
  REQUIRE(getStart != std::string::npos);
  const auto getEnd = assembly.find("\npub_", getStart + 1);
  REQUIRE(getEnd != std::string::npos);
  const auto getAssembly = assembly.substr(getStart, getEnd - getStart);
  CHECK(getAssembly.find("call\toption.Some_ovl") != std::string::npos);
  CHECK(getAssembly.find("__std__loan__" + handle) != std::string::npos);
  CHECK(getAssembly.find("call\taf_malloc") == std::string::npos);
  CHECK(getAssembly.find("call\tpub_" + handle + "_init") == std::string::npos);
  const int ran = std::system(("timeout 10s " + config.outPutFile).c_str());
  CHECK(ran == 0);
  fs::remove_all(dir);
}

TEST_CASE("loop exits clean borrowed heap receivers and local match values",
          "[codegen][runtime][ownership][loop-cleanup]") {
  namespace fs = std::filesystem;
  struct RestoreWorkingDirectory {
    fs::path previous = fs::current_path();
    ~RestoreWorkingDirectory() { fs::current_path(previous); }
  } restoreWorkingDirectory;
  fs::current_path(fs::path(getExePath()).parent_path().parent_path());
  const auto dir = fs::path("tmp/compiler_loop_cleanup_runtime");
  fs::create_directories(dir);
  const std::string preamble = R"(.needs <std>
import option from "Utils/option";
int af_live_blocks();
long af_live_bytes();
mutable int drops = 0;
unique class Owner {
  int value = value;
  fn init(const int value) -> Self { return my; };
  fn borrow() -> loan Self { return my; };
  fn hit() -> local option::<int> {
    if my.value % 2 == 0 { return option::<int>->Some(my.value); };
    return option::<int>->None();
  };
  fn del() -> void { drops = drops + 1; };
};
fn lookup(const int value) -> Owner { return new Owner(value); };
fn exercise(const int mode) -> int {
)";
  for (const bool whileLoop : {false, true}) {
    INFO("while loop: " << whileLoop);
    std::ofstream source(dir / "main.af");
    source << preamble;
    source << (whileLoop ? "mutable int i = 0; while i < 20 { i = i + 1;\n"
                         : "for mutable int i = 1; i <= 20; i = i + 1 {\n");
    source << R"(
    const let owner = lookup(i).borrow();
    const let hit = owner.hit();
    match hit {
      Some(value) => {
        const let nested = lookup(value).borrow();
        if nested.value != value { return 100; };
        if mode == 1 { continue; };
        if mode == 2 { break; };
        if mode == 3 { return 7; };
      },
      None() => {
        const let nested = lookup(i).borrow();
        if nested.value != i { return 101; };
      }
    };
  };
  return 7;
};
fn main() -> int {
  const int blocks = af_live_blocks();
  const long bytes = af_live_bytes();
  for mutable int mode = 0; mode < 4; mode = mode + 1 {
    drops = 0;
    if exercise(mode) != 7 { return 1; };
    if af_live_blocks() != blocks { return 2; };
    if af_live_bytes() != bytes { return 3; };
    if mode < 2 { if drops != 40 { return 4; }; }
    else { if drops != 4 { return 5; }; };
  };
  return 0;
};
)";
    source.close();
    cfg::Config config;
    config.entryPoint = "../" + (dir / "main").string();
    config.outPutFile = (dir / "main").string();
    REQUIRE(runConfig(config, "libraries/std/", 'e'));
    CHECK(std::system(config.outPutFile.c_str()) == 0);
  }
  fs::remove_all(dir);
}

TEST_CASE(
    "local callable returns preserve receivers and borrowed option payloads",
    "[codegen][runtime][local][callable][loan]") {
  namespace fs = std::filesystem;
  struct RestoreWorkingDirectory {
    fs::path previous = fs::current_path();
    ~RestoreWorkingDirectory() { fs::current_path(previous); }
  } restoreWorkingDirectory;
  fs::current_path(fs::path(getExePath()).parent_path().parent_path());
  const auto dir = fs::path("tmp/compiler_local_callable_runtime");
  fs::create_directories(dir);
  std::ofstream(dir / "main.af") << R"(.needs <std>
import option from "Utils/option";
import {Some} from "Utils/option" under opt;
unique class Item {
  int value = value;
  fn init(const int value) -> Self { return my; };
  fn _call(const int extra) -> local option::<int> {
    return opt.Some(my.value + extra);
  };
};
unique class Iterator {
  mutable int index = 0;
  fn init() -> Self { return my; };
  fn next() -> local option::<int> {
    my.index = my.index + 1;
    if my.index > 5 { return option::<int>->None(); };
    return option::<int>->Some(my.index);
  };
};
fn borrowed(const Item value) -> local option::<&Item> {
  const local let wrapper = opt.Some::<&Item>(value);
  return wrapper;
};
fn main() -> int {
  const let item = new Item(40);
  const long before = af_total_allocations();
  const local let value = item(2);
  if value.unwrap() != 42 { return 1; };
  const local let loan = borrowed(item);
  if loan.unwrap().value != 40 { return 2; };
  const let iterator = Iterator();
  mutable int total = 0;
  foreach element in iterator {
    if element == 2 { continue; };
    total = total + element;
  };
  if total != 13 { return 4; };
  const let early = Iterator();
  foreach element in early {
    if element == 3 { break; };
  };
  if af_total_allocations() != before { return 3; };
  return 0;
};
)";
  cfg::Config config;
  config.entryPoint = "../" + (dir / "main").string();
  config.outPutFile = (dir / "main").string();
  REQUIRE(runConfig(config, "libraries/std/", 'e'));
  CHECK(std::system(config.outPutFile.c_str()) == 0);
  fs::remove_all(dir);
}

TEST_CASE("implicit returns release heap buffers and consumed arguments",
          "[codegen][runtime][ownership][implicit-return]") {
  namespace fs = std::filesystem;
  struct RestoreWorkingDirectory {
    fs::path previous = fs::current_path();
    ~RestoreWorkingDirectory() { fs::current_path(previous); }
  } restoreWorkingDirectory;
  fs::current_path(fs::path(getExePath()).parent_path().parent_path());
  const auto dir = fs::path("tmp/compiler_implicit_return_cleanup");
  fs::create_directories(dir);
  std::ofstream(dir / "main.af") << R"(.needs <std>
import byte_buffer from "Memory";
int af_live_blocks();
long af_live_bytes();
mutable int drops = 0;
unique class Owner {
  int value = 42;
  fn init() -> Self { return my; };
  fn del() -> void { drops = drops + 1; };
  fn render(const bool early) -> void {
    const let buffer = new byte_buffer(1080015);
    const let __heap = new Owner();
    const let __stack = Owner();
    buffer.write_bytes("pixel", 5);
    if early { return; };
    for int i = 0; i < 2; i++ {
      const let row = new byte_buffer(32);
      row.write_bytes("row", 3);
    };
  };
};
fn render(const Owner owner, const bool early) -> void {
  const let buffer = new byte_buffer(1080015);
  buffer.write_bytes("pixel", 5);
  owner.render(early);
};
fn consume(const Owner &&owner) -> void {};
fn borrow(const Owner owner) -> void {};
fn main() -> int {
  const int blocks = af_live_blocks();
  const long bytes = af_live_bytes();
  const let owner = new Owner();
  for int i = 0; i < 20; i++ {
    render(owner, i % 2 == 0);
    if drops != (i + 1) * 2 { return 1; };
    if af_live_blocks() != blocks + 1 { return 2; };
  };
  borrow(owner);
  if drops != 40 { return 3; };
  if owner.value != 42 { return 4; };
  consume($owner);
  if drops != 41 { return 5; };
  if af_live_blocks() != blocks { return 6; };
  if af_live_bytes() != bytes { return 7; };
  return 0;
};
)";
  cfg::Config config;
  config.entryPoint = "../" + (dir / "main").string();
  config.outPutFile = (dir / "main").string();
  REQUIRE(runConfig(config, "libraries/std/", 'e'));
  CHECK(std::system(config.outPutFile.c_str()) == 0);
  fs::remove_all(dir);
}

TEST_CASE("short and long work as size expressions in generic code",
          "[codegen][runtime][generics][sizeof][regression]") {
  namespace fs = std::filesystem;
  struct RestoreWorkingDirectory {
    fs::path previous = fs::current_path();
    ~RestoreWorkingDirectory() { fs::current_path(previous); }
  } restoreWorkingDirectory;
  fs::current_path(fs::path(getExePath()).parent_path().parent_path());
  const auto dir = fs::path("tmp/compiler_sizeof_short_long_regression");
  fs::remove_all(dir);
  fs::create_directories(dir);
  // A bare type name in expression position is the type's size, and
  // generic storage code (raw_buffer and the collections built on it)
  // multiplies and divides by T: 2147483647 / T, capacity * T. short and
  // long were missing from that resolution, so deque::<short> and
  // deque::<long> were rejected outright. Instantiating the deque with
  // both types exercises every size expression in raw_buffer, including
  // the growth path.
  std::ofstream(dir / "main.af") << R"(.needs <std>
import deque from "Collections/deque";
fn main() -> int {
  const short sfirst = -300;
  const short ssecond = 30000;
  const short sthird = -12345;
  let sq = new deque::<short>(2);
  sq.push_back(sfirst).unwrap();
  sq.push_back(ssecond).unwrap();
  sq.push_back(sthird).unwrap();
  if sq.pop_front().unwrap() != sfirst { return 1; };
  if sq.pop_back().unwrap() != sthird { return 2; };
  if sq.pop_front().unwrap() != ssecond { return 3; };
  delete sq;
  const long lfirst = #65536 * #65536 + #1;
  const long lsecond = lfirst * #2 - #1;
  const long lthird = lfirst * #4 - #3;
  let lq = new deque::<long>(2);
  lq.push_back(lfirst).unwrap();
  lq.push_back(lsecond).unwrap();
  lq.push_back(lthird).unwrap();
  if lq.pop_front().unwrap() != lfirst { return 4; };
  if lq.pop_back().unwrap() != lthird { return 5; };
  if lq.pop_front().unwrap() != lsecond { return 6; };
  delete lq;
  return 0;
};
)";
  cfg::Config config;
  config.entryPoint = "../" + (dir / "main").string();
  config.outPutFile = (dir / "main").string();
  REQUIRE(runConfig(config, "libraries/std/", 'e'));
  CHECK(std::system(config.outPutFile.c_str()) == 0);
  fs::remove_all(dir);
}
