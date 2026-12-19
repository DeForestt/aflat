#include "PreProcessor.hpp"

#include <filesystem>
#include <fstream>

#include "Exceptions.hpp"
#include "catch.hpp"

TEST_CASE("PreProcessor define replacement", "[preprocessor]") {
  PreProcessor pp;
  std::string input = ".def X = Y\nX\n";
  REQUIRE(pp.PreProcess(input, "", "") == "Y\n");
}

TEST_CASE("PreProcessor expands .embed into an escaped literal",
          "[preprocessor]") {
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "aflat-embed-unit";
  fs::remove_all(dir);
  fs::create_directories(dir);
  {
    std::ofstream fixture(dir / "fixture.txt", std::ios::binary);
    fixture << "one\ntwo \"q\" \\ \t\r\n";
  }

  PreProcessor pp;
  std::string output = pp.PreProcess(
      "const uni_string s = .embed \"fixture.txt\";\n", "", dir.string());
  // Backslash doubled, quote escaped, tab/CR/LF as escape sequences:
  // the spliced literal is one line and round-trips to the file bytes.
  REQUIRE(output.find("\"one\\ntwo \\\"q\\\" \\\\ \\t\\r\\n\"") !=
          std::string::npos);
  REQUIRE(pp.getEmbeds().size() == 1);
  REQUIRE(pp.getEmbeds()[0] ==
          fs::absolute(dir / "fixture.txt").lexically_normal().string());
  fs::remove_all(dir);
}

TEST_CASE("PreProcessor leaves .embed in strings and comments alone",
          "[preprocessor]") {
  PreProcessor pp;
  std::string output =
      pp.PreProcess("const uni_string s = \".embed \\\"missing.txt\\\"\";\n"
                    "// .embed \"missing.txt\"\n",
                    "", "");
  REQUIRE(output.find(".embed") != std::string::npos);
  REQUIRE(pp.getEmbeds().empty());
}

TEST_CASE("PreProcessor rejects a missing .embed file", "[preprocessor]") {
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "aflat-embed-unit-missing";
  fs::remove_all(dir);
  fs::create_directories(dir);
  PreProcessor pp;
  REQUIRE_THROWS_AS(pp.PreProcess(".embed \"nope.txt\"\n", "", dir.string()),
                    err::Exception);
  fs::remove_all(dir);
}
