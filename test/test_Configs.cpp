#include <filesystem>
#include <fstream>
#include <string>

#include "Configs.hpp"
#include "catch.hpp"

TEST_CASE("Config Comments", "[Configs]") {
  std::string content = "; This is a comment\n"
                        "";
  cfg::Config config = cfg::getConfig(content);
  REQUIRE(config.aflatVersion == "");
  REQUIRE(config.modules.size() == 0);
  REQUIRE(config.cFiles.size() == 0);
  REQUIRE(config.testFile == "");
};

TEST_CASE("Config Version", "[Configs]") {
  std::string content = "v 0.0.1\n"
                        "";
  cfg::Config config = cfg::getConfig(content);
  REQUIRE(config.aflatVersion == "0.0.1");
  REQUIRE(config.modules.size() == 0);
  REQUIRE(config.cFiles.size() == 0);
  REQUIRE(config.testFile == "");
};

TEST_CASE("Config Modules", "[Configs]") {
  std::string content = "m main\n"
                        "m Cat\n"
                        "m Dog\n";
  cfg::Config config = cfg::getConfig(content);
  REQUIRE(config.aflatVersion == "");
  REQUIRE(config.modules.size() == 3);
  REQUIRE(config.modules[0] == "main");
  REQUIRE(config.modules[1] == "Cat");
  REQUIRE(config.modules[2] == "Dog");
  REQUIRE(config.cFiles.size() == 0);
  REQUIRE(config.testFile == "");
};

TEST_CASE("Config CFiles", "[Configs]") {
  std::string content = "c main\n"
                        "c Cat\n"
                        "c Dog\n";
  cfg::Config config = cfg::getConfig(content);
  REQUIRE(config.aflatVersion == "");
  REQUIRE(config.modules.size() == 0);
  REQUIRE(config.cFiles.size() == 3);
  REQUIRE(config.cFiles[0] == "main");
  REQUIRE(config.cFiles[1] == "Cat");
  REQUIRE(config.cFiles[2] == "Dog");
  REQUIRE(config.testFile == "");
};

TEST_CASE("Config TestFile", "[Configs]") {
  std::string content = "t test\n";
  cfg::Config config = cfg::getConfig(content);
  REQUIRE(config.aflatVersion == "");
  REQUIRE(config.modules.size() == 0);
  REQUIRE(config.cFiles.size() == 0);
  REQUIRE(config.testFile == "test");
};

TEST_CASE("Ini Build", "[Configs]") {
  std::string content = "[build]\n"
                        "output = ./bin/main\n"
                        "debug = true\n"
                        "link = false\n"
                        "main = src/main\n"
                        "test = src/test\n";
  cfg::Config config = cfg::getConfig(content);
  REQUIRE(config.outPutFile == "./bin/main");
  REQUIRE(config.debug == true);
  REQUIRE(config.link == false);
  REQUIRE(config.entryPoint == "src/main");
  REQUIRE(config.testFile == "src/test");
};

TEST_CASE("Legacy config can disable linking", "[Configs]") {
  std::string content = "set nolink\n";
  cfg::Config config = cfg::getConfig(content);
  REQUIRE(config.link == false);
};

TEST_CASE("Concurrent builds default off and can be configured", "[Configs]") {
  REQUIRE_FALSE(cfg::getConfig("[build]\n").concurrent);
  REQUIRE(cfg::getConfig("[build]\nconcurrent = true\n").concurrent);
  REQUIRE_FALSE(cfg::getConfig("[build]\nconcurrent = false\n").concurrent);
}

TEST_CASE("Ini Dependencies", "[Configs]") {
  std::string content = "[build]\nmain = main\n\n[dependencies]\ncollections = "
                        "\"./src/answer.af\"\n";
  cfg::Config config = cfg::getConfig(content);
  REQUIRE(config.modules.size() == 1);
  REQUIRE(config.modules[0] == "answer");
};

TEST_CASE("Git dependencies stored separately", "[Configs]") {
  std::string content = "[build]\nmain = main\n\n[dependencies]\nlogger = "
                        "\"https://example.com/repo.git\"\n";
  cfg::Config config = cfg::getConfig(content);
  REQUIRE(config.modules.empty());
  REQUIRE(config.dependencies.at("logger") == "https://example.com/repo.git");
};

TEST_CASE("Subconfig modules", "[Configs]") {
  std::ofstream sub("lib.aflat.cfg");
  sub << "[dependencies]\nfoo = \"./src/foo.af\"\n";
  sub.close();

  std::ofstream mainCfg("temp.cfg");
  mainCfg << "[build]\nmain = main\n";
  mainCfg.close();

  cfg::Config config = cfg::loadConfig("temp.cfg");

  std::filesystem::remove("temp.cfg");
  std::filesystem::remove("lib.aflat.cfg");

  REQUIRE(config.modules.size() == 1);
  REQUIRE(config.modules[0] == "lib/foo");
};

TEST_CASE("Legacy config ignores empty lines and incomplete settings",
          "[Configs]") {
  const auto config =
      cfg::getConfig("; legacy config\n\nm logger\n\t\nset\nset mut\ne main\n");
  REQUIRE(config.modules.size() == 1);
  REQUIRE(config.modules[0] == "logger");
  REQUIRE(config.entryPoint == "main");
  REQUIRE(config.mutability == cfg::Mutability::Strict);
}
