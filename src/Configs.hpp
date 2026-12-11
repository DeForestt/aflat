#pragma once
#include <string>
#include <unordered_map>
#include <vector>

namespace cfg {

enum Mutability { Promiscuous = 0, Strict = 1, Safe = 2 };

struct RegistryDependency {
  std::string package, version;
};

struct PreloadedDependency {
  std::string name, url, commit, version;
  std::string checkout;
};

struct Config {
  std::string packageName, packageVersion, repositoryUrl, description,
      packageKind;
  std::unordered_map<std::string, RegistryDependency> registryDependencies;
  std::string aflatVersion;
  std::vector<std::string> modules;
  std::vector<std::string> cFiles;
  std::unordered_map<std::string, std::string> dependencies;
  std::string testFile;
  std::string entryPoint;
  std::string outPutFile = "./bin/a.out";
  Mutability mutability = Mutability::Strict;
  bool debug = false;
  bool compatibility = false;
  bool asm_ = false;
  bool link = true;
  bool concurrent = false;
};

Config getConfig(std::string content);
Config loadConfig(const std::string &cfgFile, bool updateDeps = false,
                  bool cleanDeps = false,
                  const PreloadedDependency *preloaded = nullptr);

} // namespace cfg
