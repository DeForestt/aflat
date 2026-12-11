#include "Configs.hpp"
#include "Registry.hpp"
#include "catch.hpp"

TEST_CASE("Registry resolves the latest compatible published version",
          "[Registry]") {
  std::vector<registry::Release> releases = {{"2.0.0", "^2.0.0", "new"},
                                             {"1.2.0", "^1.0.0", "a"},
                                             {"1.10.0", "^1.0.0", "b"},
                                             {"1.11.0", "~1.2.0", "c"}};
  REQUIRE(registry::selectRelease(releases, "", "1.1.0").version == "1.10.0");
  REQUIRE(registry::selectRelease(releases, "1.2.0", "1.1.0").commit == "a");
  REQUIRE_THROWS(registry::selectRelease(releases, "9.0.0", "1.1.0"));
}

TEST_CASE("Registry releases sort by numeric version", "[Registry]") {
  std::vector<registry::Release> releases = {{"1.2.0", "*", "a"},
                                             {"1.10.0", "*", "b"},
                                             {"bad", "*", "c"},
                                             {"2.0.0", "*", "d"}};
  registry::sortReleases(releases);
  REQUIRE(releases[0].version == "2.0.0");
  REQUIRE(releases[1].version == "1.10.0");
  REQUIRE(releases[2].version == "1.2.0");
  REQUIRE(releases[3].version == "bad");
}

TEST_CASE("Registry version requirements handle zero major and tilde",
          "[Registry]") {
  REQUIRE(registry::compatible("0.2.8", "^0.2.1"));
  REQUIRE_FALSE(registry::compatible("0.3.0", "^0.2.1"));
  REQUIRE_FALSE(registry::compatible("0.0.2", "^0.0.1"));
  REQUIRE(registry::compatible("1.2.9", "~1.2.0"));
  REQUIRE_FALSE(registry::compatible("1.3.0", "~1.2.0"));
  REQUIRE_THROWS(registry::compatible("01.0.0", "*"));
}

TEST_CASE("Registry install requirements preserve compatible release bounds",
          "[Registry]") {
  auto requirement = registry::installRequirement("1.2.3", "");
  REQUIRE(requirement == "^1.2.3");
  REQUIRE(registry::compatible("1.9.0", requirement));
  REQUIRE_FALSE(registry::compatible("2.0.0", requirement));
  REQUIRE_FALSE(registry::compatible("1.2.2", requirement));
  REQUIRE(registry::installRequirement("1.2.3", "~1.2.0") == "~1.2.0");
  REQUIRE(registry::installRequirement("1.2.3", "1.2.3") == "1.2.3");
  REQUIRE(registry::installRequirement("0.2.3", "") == "^0.2.3");
  REQUIRE_FALSE(registry::compatible("0.3.0", "^0.2.3"));
}

TEST_CASE("Config distinguishes registry, local, and Git dependencies",
          "[Registry]") {
  auto config = cfg::getConfig(
      "[package]\nname = \"demo\"\nversion = \"1.0.0\"\naflat-version = "
      "\"^1.1.0\"\n[dependencies]\nlog = \"flat-log\"\ndb = { package = "
      "\"aflatdb\", version = \"0.0.1\" }\nlocal = \"./src/local.af\"\ngit = "
      "\"https://example.com/repo.git\"\n");
  REQUIRE(config.packageName == "demo");
  REQUIRE(config.packageVersion == "1.0.0");
  REQUIRE(config.aflatVersion == "^1.1.0");
  REQUIRE(config.registryDependencies.at("log").package == "flat-log");
  REQUIRE(config.registryDependencies.at("db").version == "0.0.1");
  REQUIRE(config.dependencies.at("local") == "./src/local.af");
  REQUIRE(config.dependencies.at("git") == "https://example.com/repo.git");
  REQUIRE(config.modules.size() == 1);
}

TEST_CASE("Package kind accepts binary and library declarations", "[Configs]") {
  REQUIRE(cfg::getConfig("[package]\nkind = \"bin\"\n").packageKind == "bin");
  REQUIRE(cfg::getConfig("[package]\nkind = \"lib\"\n").packageKind == "lib");
  REQUIRE(
      cfg::getConfig("[package]\nname = \"example\"\n").packageKind.empty());
  REQUIRE_THROWS(cfg::getConfig("[package]\nkind = \"other\"\n"));
}

TEST_CASE("Registry config handles TOML comments and rejects malformed tables",
          "[Registry]") {
  auto config = cfg::getConfig(
      "# example\n[dependencies]\nlog = \"flat-log\" # latest\n");
  REQUIRE(config.registryDependencies.at("log").package == "flat-log");
  REQUIRE_THROWS(
      cfg::getConfig("[dependencies]\nlog = { package = flat-log }\n"));
}
