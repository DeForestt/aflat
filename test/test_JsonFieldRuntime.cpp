#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include "Configs.hpp"
#include "catch.hpp"

bool runConfig(cfg::Config &config, const std::string &libPath, char pmode);
std::string getExePath();

TEST_CASE("generic JSON fields retain their registered storage and setter",
          "[codegen][runtime][json][properties]") {
  namespace fs = std::filesystem;
  struct RestoreWorkingDirectory {
    fs::path previous = fs::current_path();
    ~RestoreWorkingDirectory() { fs::current_path(previous); }
  } restoreWorkingDirectory;
  fs::current_path(fs::path(getExePath()).parent_path().parent_path());
  const auto dir = fs::path("tmp/compiler_json_field_runtime");
  fs::create_directories(dir);
  std::ofstream(dir / "main.af") << R"(.needs <std>
import JsonSerializable from "JSON/Property";
import json_field, TypedJsonProperty from "JSON/Property/Fields";
import {str_comp} from "strings" under strs;
class Response signs JsonSerializable {
  @json_field
  adr key = "";
  fn init() -> Self { return my; };
};
fn main() -> int {
  let response = new Response();
  let initial = response.serialize().stringify();
  if strs.str_comp(initial.cstr(), "{\"key\":\"\"}") != 1 { return 1; };
  response.key = "example";
  let text = response.serialize().stringify();
  if strs.str_comp(text.cstr(), "{\"key\":\"example\"}") != 1 { return 2; };
  response.key = "updated";
  let updated = response.serialize().stringify();
  if strs.str_comp(updated.cstr(), "{\"key\":\"updated\"}") != 1 { return 3; };
  return 0;
};
)";
  cfg::Config config;
  config.entryPoint = "../" + (dir / "main").string();
  config.outPutFile = (dir / "main").string();
  const bool built = runConfig(config, "libraries/std/", 'e');
  const int result = built ? std::system(config.outPutFile.c_str()) : -1;
  fs::remove_all(dir);
  REQUIRE(built);
  REQUIRE(result == 0);
}
