#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "CodeGenerator/Utils.hpp"
#include "Configs.hpp"
#include "ErrorReporter.hpp"
#include "catch.hpp"

bool build(std::string path, std::string output, cfg::Mutability mutability,
           bool debug);

namespace {

struct CapturedDiagnostic {
  std::string file;
  int line;
  std::string message;
  std::string source;
  bool isWarning;
};

bool endsWith(const std::string &text, const std::string &suffix) {
  return text.size() >= suffix.size() &&
         text.compare(text.size() - suffix.size(), suffix.size(), suffix) ==
             0;
}

// Writes defs.af (when non-empty) and main.af into a fresh tmp dir,
// compiles main.af with diagnostics captured, and returns the captured
// diagnostics. `compiled` receives build()'s result.
std::vector<CapturedDiagnostic> compileProgram(const std::string &name,
                                               const std::string &defs,
                                               const std::string &main,
                                               bool &compiled) {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp") / name;
  fs::remove_all(dir);
  fs::create_directories(dir);
  if (!defs.empty())
    std::ofstream(dir / "defs.af") << defs;
  const auto mainPath = dir / "main.af";
  std::ofstream(mainPath) << main;

  std::vector<CapturedDiagnostic> captured;
  error::DiagnosticCaptureScope capture(
      [&](const std::string &file, int line, const std::string &message,
          const std::string &source, bool isWarning) {
        captured.push_back({file, line, message, source, isWarning});
      });
  compiled = build(mainPath.string(), (dir / "main.s").string(),
                   cfg::Mutability::Strict, false);
  fs::remove_all(dir);
  return captured;
}

const CapturedDiagnostic *findDiagnostic(
    const std::vector<CapturedDiagnostic> &diagnostics,
    const std::string &messagePart) {
  for (const auto &diagnostic : diagnostics)
    if (diagnostic.message.find(messagePart) != std::string::npos)
      return &diagnostic;
  return nullptr;
}

// The initializer calls a function that does not exist: a bare type
// name as a cast operand (`T as wrap usize`) was finding #7 and is
// valid now, so this fixture reaches its error through the missing
// function instead. The error still lands in a template field
// initializer, which is what the rendering test below exercises.
const std::string kSizerDefs = R"(types(T)
class Sizer {
    usize type_size = missingFn(T);
    fn init() -> Self { return my; };
};
)";

const std::string kSizerMain = R"(.needs <std>
import Sizer from "./defs";
fn main() -> int {
    let s = new Sizer::<int>();
    return 0;
};
)";

} // namespace

TEST_CASE("template type substitution respects word boundaries",
          "[template-errors]") {
  using gen::utils::substituteTemplateTypes;
  const std::unordered_map<std::string, std::string> map = {{"T", "int"},
                                                            {"Self", "Box<int>"}};
  // Whole words are replaced, including next to punctuation.
  REQUIRE(substituteTemplateTypes("T value = value;", map) ==
          "int value = value;");
  REQUIRE(substituteTemplateTypes("fn get() -> T { return my; };", map) ==
          "fn get() -> int { return my; };");
  REQUIRE(substituteTemplateTypes("-> Self {", map) == "-> Box<int> {");
  // A parameter name inside a longer identifier is left alone.
  REQUIRE(substituteTemplateTypes("Type TValue = T;", map) ==
          "Type TValue = int;");
  // Text without parameters is unchanged.
  REQUIRE(substituteTemplateTypes("int x = 3;", map) == "int x = 3;");
  // The longest parameter name wins when names share a prefix.
  const std::unordered_map<std::string, std::string> prefixed = {
      {"T", "int"}, {"TT", "long"}};
  REQUIRE(substituteTemplateTypes("TT a = T;", prefixed) == "long a = int;");
  // An empty map is the identity.
  REQUIRE(substituteTemplateTypes("T;", {}) == "T;");
}

TEST_CASE("error in a template field initializer names the definition file",
          "[template-errors]") {
  bool compiled = true;
  const auto diagnostics =
      compileProgram("template_errors_sizer", kSizerDefs, kSizerMain, compiled);
  REQUIRE_FALSE(compiled);

  // The primary diagnostic is reported against the file the template
  // was defined in, at the template's own line.
  const auto *primary =
      findDiagnostic(diagnostics, "Cannot Find Function: missingFn");
  REQUIRE(primary != nullptr);
  CHECK(endsWith(primary->file, "defs.af"));
  CHECK(primary->line == 3);
  CHECK(primary->source.find("missingFn(T)") != std::string::npos);

  // A second report shows the same source with the template parameter
  // replaced by the concrete type of the failing instantiation.
  const auto *instantiated = findDiagnostic(diagnostics, "instantiated source");
  REQUIRE(instantiated != nullptr);
  CHECK(endsWith(instantiated->file, "defs.af"));
  CHECK(instantiated->line == 3);
  CHECK(instantiated->source.find("missingFn(int)") != std::string::npos);

  // The instantiation site in the importing file is reported as a note.
  const auto *site = findDiagnostic(diagnostics, "generation site");
  REQUIRE(site != nullptr);
  CHECK(endsWith(site->file, "main.af"));
  CHECK(site->line == 4);
}

TEST_CASE("error in a lazily generated template method names the definition",
          "[template-errors]") {
  const std::string defs = R"(types(T)
class Box {
    T value = value;
    fn init(T value) -> Self { return my; };
    fn get() -> T { return missing_variable; };
};
)";
  const std::string main = R"(.needs <std>
import Box from "./defs";
fn main() -> int {
    let b = new Box::<int>(5);
    return b.get();
};
)";
  bool compiled = true;
  const auto diagnostics =
      compileProgram("template_errors_lazy_method", defs, main, compiled);
  REQUIRE_FALSE(compiled);

  const auto *primary =
      findDiagnostic(diagnostics, "variable not found missing_variable");
  REQUIRE(primary != nullptr);
  CHECK(endsWith(primary->file, "defs.af"));
  CHECK(primary->line == 5);

  const auto *instantiated = findDiagnostic(diagnostics, "instantiated source");
  REQUIRE(instantiated != nullptr);
  CHECK(instantiated->source.find("fn get() -> int") != std::string::npos);

  const auto *site = findDiagnostic(diagnostics, "generation site");
  REQUIRE(site != nullptr);
  CHECK(endsWith(site->file, "main.af"));
  CHECK(site->line == 5);
}

TEST_CASE("nested instantiation reports the chain innermost first",
          "[template-errors]") {
  const std::string defs = R"(types(T)
class Inner {
    NoSuchType field = field;
    fn init(NoSuchType field) -> Self { return my; };
};
types(T)
class Outer {
    fn init() -> Self { return my; };
    fn make() -> Inner::<T> { return new Inner::<T>(3); };
};
)";
  const std::string main = R"(.needs <std>
import Outer from "./defs";
fn main() -> int {
    let o = new Outer::<int>();
    let i = o.make();
    return 0;
};
)";
  bool compiled = true;
  const auto diagnostics =
      compileProgram("template_errors_nested", defs, main, compiled);
  REQUIRE_FALSE(compiled);

  // The failing template is Inner; its instantiation site is the
  // `new Inner::<T>` line inside Outer's definition (defs.af:9), and
  // the outer instantiation site is the make() call in main.af:5.
  std::vector<const CapturedDiagnostic *> sites;
  for (const auto &diagnostic : diagnostics)
    if (diagnostic.message == "generation site")
      sites.push_back(&diagnostic);
  REQUIRE(sites.size() >= 2);
  CHECK(endsWith(sites[0]->file, "defs.af"));
  CHECK(sites[0]->line == 9);
  CHECK(endsWith(sites[1]->file, "main.af"));
  CHECK(sites[1]->line == 5);
}

TEST_CASE("error caused by the concrete type names the definition file",
          "[template-errors]") {
  const std::string defs = R"(class Named {
    int v = v;
    fn init(int v) -> Self { return my; };
    fn get() -> int { return my.v; };
};
types(T)
class Box {
    T value = value;
    fn init(T value) -> Self { return my; };
    fn get() -> int { return my.value.get(); };
};
)";
  const std::string main = R"(.needs <std>
import Box from "./defs";
fn main() -> int {
    let b = new Box::<int>(5);
    return b.get();
};
)";
  bool compiled = true;
  const auto diagnostics =
      compileProgram("template_errors_concrete_type", defs, main, compiled);
  REQUIRE_FALSE(compiled);

  // `int` has no get() method, so the body that is valid for class
  // types fails for this instantiation — reported in defs.af.
  const auto *primary = findDiagnostic(diagnostics, "not found in type list");
  REQUIRE(primary != nullptr);
  CHECK(endsWith(primary->file, "defs.af"));
  CHECK(primary->line == 10);
  CHECK(findDiagnostic(diagnostics, "instantiated source") != nullptr);
  CHECK(findDiagnostic(diagnostics, "generation site") != nullptr);
}

TEST_CASE("error in an imported generic function names the definition file",
          "[template-errors]") {
  const std::string defs = R"(types(T)
export fn pick(const T x) -> T {
    return missing_variable;
};
)";
  const std::string main = R"(.needs <std>
import {pick} from "./defs" under defs;
fn main() -> int {
    return defs.pick::<int>(3);
};
)";
  bool compiled = true;
  const auto diagnostics =
      compileProgram("template_errors_generic_function", defs, main, compiled);
  REQUIRE_FALSE(compiled);

  const auto *primary =
      findDiagnostic(diagnostics, "variable not found missing_variable");
  REQUIRE(primary != nullptr);
  CHECK(endsWith(primary->file, "defs.af"));
  CHECK(primary->line == 3);

  const auto *instantiated = findDiagnostic(diagnostics, "instantiated source");
  REQUIRE(instantiated != nullptr);
  CHECK(instantiated->source.find("pick(const int x) -> int") !=
        std::string::npos);

  const auto *site = findDiagnostic(diagnostics, "generation site");
  REQUIRE(site != nullptr);
  CHECK(endsWith(site->file, "main.af"));
  CHECK(site->line == 4);
}

TEST_CASE("error in a same-module generic function is substituted",
          "[template-errors]") {
  const std::string main = R"(.needs <std>
types(T)
fn pick(const T x) -> T {
    return missing_variable;
};
fn main() -> int {
    return pick::<int>(3);
};
)";
  bool compiled = true;
  const auto diagnostics = compileProgram("template_errors_generic_function_same",
                                          "", main, compiled);
  REQUIRE_FALSE(compiled);

  const auto *primary =
      findDiagnostic(diagnostics, "variable not found missing_variable");
  REQUIRE(primary != nullptr);
  CHECK(endsWith(primary->file, "main.af"));
  CHECK(primary->line == 4);

  const auto *instantiated = findDiagnostic(diagnostics, "instantiated source");
  REQUIRE(instantiated != nullptr);
  CHECK(instantiated->source.find("pick(const int x) -> int") !=
        std::string::npos);

  const auto *site = findDiagnostic(diagnostics, "generation site");
  REQUIRE(site != nullptr);
  CHECK(site->line == 7);
}

TEST_CASE("generic function with inferred types reports the inferred types",
          "[template-errors]") {
  const std::string defs = R"(types(T)
export fn pick(const T x) -> T {
    return missing_variable;
};
)";
  const std::string main = R"(.needs <std>
import {pick} from "./defs" under defs;
fn main() -> int {
    return defs.pick(3);
};
)";
  bool compiled = true;
  const auto diagnostics = compileProgram(
      "template_errors_generic_function_inferred", defs, main, compiled);
  REQUIRE_FALSE(compiled);

  const auto *primary =
      findDiagnostic(diagnostics, "variable not found missing_variable");
  REQUIRE(primary != nullptr);
  CHECK(endsWith(primary->file, "defs.af"));
  CHECK(primary->line == 3);
  // The type was inferred from the argument, and the instantiated
  // source shows whatever type inference produced.
  const auto *instantiated = findDiagnostic(diagnostics, "instantiated source");
  REQUIRE(instantiated != nullptr);
  CHECK(instantiated->source.find("pick(const") != std::string::npos);
  CHECK(instantiated->source.find("missing_variable") != std::string::npos);
  CHECK(findDiagnostic(diagnostics, "generation site") != nullptr);
}

TEST_CASE("non-template errors render without instantiation notes",
          "[template-errors]") {
  const std::string main = R"(.needs <std>
fn main() -> int { return missing_variable; };
)";
  bool compiled = true;
  const auto diagnostics =
      compileProgram("template_errors_plain", "", main, compiled);
  REQUIRE_FALSE(compiled);

  const auto *primary =
      findDiagnostic(diagnostics, "variable not found missing_variable");
  REQUIRE(primary != nullptr);
  CHECK(endsWith(primary->file, "main.af"));
  CHECK(primary->line == 2);
  CHECK(primary->message ==
        "in function main: variable not found missing_variable");
  // No template machinery may leak into a plain diagnostic.
  CHECK(findDiagnostic(diagnostics, "instantiated source") == nullptr);
  CHECK(findDiagnostic(diagnostics, "generation site") == nullptr);
}
