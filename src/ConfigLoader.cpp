#include "Registry.hpp"
#include <algorithm>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <sys/wait.h>
#include <unistd.h>

#include "Configs.hpp"

namespace {
int runGit(const std::vector<std::string> &args) {
  pid_t pid = fork();
  if (pid < 0)
    return -1;
  if (pid == 0) {
    std::vector<char *> argv;
    argv.push_back(const_cast<char *>("git"));
    for (const auto &arg : args)
      argv.push_back(const_cast<char *>(arg.c_str()));
    argv.push_back(nullptr);
    execvp("git", argv.data());
    _exit(127);
  }
  int status = 0;
  if (waitpid(pid, &status, 0) < 0 || !WIFEXITED(status))
    return -1;
  return WEXITSTATUS(status);
}
bool safeName(const std::string &name) {
  return !name.empty() && name != "." && name != ".." &&
         std::all_of(name.begin(), name.end(), [](unsigned char c) {
           return std::isalnum(c) || c == '-' || c == '_' || c == '.';
         });
}
} // namespace
namespace cfg {

Config loadConfig(const std::string &cfgFile, bool updateDeps, bool cleanDeps,
                  const PreloadedDependency *preloaded) {
  std::ifstream ifs(cfgFile);
  std::string content((std::istreambuf_iterator<char>(ifs)),
                      (std::istreambuf_iterator<char>()));

  cfg::Config config = cfg::getConfig(content);

  for (const auto &item : config.registryDependencies) {
    const auto &name = item.first;
    if (!safeName(name))
      throw std::runtime_error("Invalid dependency name: " + name);
    auto cfgPath = std::filesystem::path(name + ".aflat.cfg");
    auto srcPath = std::filesystem::path("src") / name;
    auto marker = std::filesystem::path(".aflat/registry") / name;
    if (cleanDeps) {
      if (std::filesystem::exists(marker)) {
        std::filesystem::remove(cfgPath);
        std::filesystem::remove_all(srcPath);
        std::filesystem::remove(marker);
      }
      continue;
    }
    bool reuse = preloaded && preloaded->name == name;
    auto release =
        reuse ? registry::Resolved{preloaded->url, preloaded->version,
                                   preloaded->commit}
              : registry::resolve(item.second.package, item.second.version);
    if (release.url.empty() || release.url.front() == '-' ||
        release.commit.size() < 7 || release.commit.size() > 64 ||
        !std::all_of(release.commit.begin(), release.commit.end(),
                     [](unsigned char c) { return std::isxdigit(c); }))
      throw std::runtime_error(
          "Registry returned an invalid repository or commit for " + name);
    std::ifstream old(marker);
    std::string current;
    std::getline(old, current);
    if (!updateDeps && current == release.url + " " + release.commit &&
        std::filesystem::exists(srcPath) && std::filesystem::exists(cfgPath))
      continue;
    if ((!std::filesystem::exists(marker)) &&
        (std::filesystem::exists(srcPath) || std::filesystem::exists(cfgPath)))
      throw std::runtime_error(
          "Refusing to overwrite existing dependency files for " + name);
    auto baseTmp = std::filesystem::path(".aflat/tmp/git");
    std::filesystem::create_directories(baseTmp);
    auto tmpDir = reuse ? std::filesystem::path(preloaded->checkout)
                        : baseTmp / (name + "-" + std::to_string(getpid()));
    if (!reuse && std::filesystem::exists(tmpDir))
      throw std::runtime_error("Temporary dependency path already exists: " +
                               tmpDir.string());
    if (!reuse && (runGit({"clone", "--no-checkout", "--", release.url,
                           tmpDir.string()}) != 0 ||
                   runGit({"-C", tmpDir.string(), "checkout", "--detach",
                           release.commit}) != 0)) {
      if (!reuse)
        std::filesystem::remove_all(tmpDir);
      throw std::runtime_error("Failed to fetch published commit for " + name);
    }
    auto source = tmpDir / "src";
    auto depCfg = tmpDir / "aflat.cfg";
    if (!std::filesystem::is_directory(source) ||
        !std::filesystem::is_regular_file(depCfg)) {
      if (!reuse)
        std::filesystem::remove_all(tmpDir);
      throw std::runtime_error("Package " + name + " needs src/ and aflat.cfg");
    }
    std::filesystem::remove_all(srcPath);
    std::filesystem::create_directories(srcPath.parent_path());
    std::filesystem::copy(source, srcPath,
                          std::filesystem::copy_options::recursive);
    std::filesystem::copy_file(
        depCfg, cfgPath, std::filesystem::copy_options::overwrite_existing);
    if (!reuse)
      std::filesystem::remove_all(tmpDir);
    std::filesystem::create_directories(marker.parent_path());
    std::ofstream out(marker);
    out << release.url << " " << release.commit << "\n";
    if (!out)
      throw std::runtime_error("Cannot save dependency state");
    std::cout << "Installed " << item.second.package << " " << release.version
              << " (" << release.commit << ")\n";
  }

  for (const auto &dep : config.dependencies) {
    const auto &name = dep.first;
    const auto &url = dep.second;
    if ((preloaded && preloaded->name == name) ||
        (url.size() >= 4 && url.substr(url.size() - 4) == ".git")) {
      auto cfgPath = "./" + name + ".aflat.cfg";
      auto srcPath = "./src/" + name;

      if (cleanDeps) {
        std::filesystem::remove(cfgPath);
        std::filesystem::remove_all(srcPath);
        continue;
      }

      bool existsCfg = std::filesystem::exists(cfgPath);
      bool existsSrc = std::filesystem::exists(srcPath);
      if (updateDeps || !existsCfg || !existsSrc) {
        std::filesystem::remove(cfgPath);
        std::filesystem::remove_all(srcPath);

        auto baseTmp = std::filesystem::path(".aflat/tmp/git");
        std::filesystem::create_directories(baseTmp);
        bool reuse = preloaded && preloaded->name == name;
        auto tmpDir =
            reuse ? std::filesystem::path(preloaded->checkout)
                  : baseTmp / (name + "-" + std::to_string(std::time(nullptr)));

        std::string cmd = "git clone --depth 1 " + url + " " + tmpDir.string();
        if (!reuse && system(cmd.c_str()) != 0) {
          std::cerr << "Failed to clone " << url << std::endl;
          if (!reuse)
            std::filesystem::remove_all(tmpDir);
          continue;
        }

        auto srcDir = tmpDir / "src";
        if (!std::filesystem::exists(srcDir)) {
          std::cerr << "Dependency " << name << " missing src/ directory"
                    << std::endl;
          if (!reuse)
            std::filesystem::remove_all(tmpDir);
          continue;
        }

        std::filesystem::create_directories(srcPath);
        std::filesystem::copy(
            srcDir, srcPath,
            std::filesystem::copy_options::recursive |
                std::filesystem::copy_options::overwrite_existing);

        auto repoCfg = tmpDir / "aflat.cfg";
        if (std::filesystem::exists(repoCfg)) {
          std::filesystem::copy_file(
              repoCfg, cfgPath,
              std::filesystem::copy_options::overwrite_existing);
        } else {
          std::cerr << "Warning: aflat.cfg missing in repo " << url
                    << std::endl;
        }

        if (!reuse)
          std::filesystem::remove_all(tmpDir);
      }
    }
  }

  std::vector<std::string> files;
  for (const auto &entry : std::filesystem::directory_iterator(".")) {
    if (entry.path().string().find(".aflat.cfg") != std::string::npos) {
      files.push_back(entry.path().string());
    }
  }

  for (const auto &file : files) {
    std::string id = file.substr(0, file.find(".aflat.cfg"));
    if (id.rfind("./", 0) == 0)
      id = id.substr(2);
    std::ifstream mifs(file);
    std::string subContent((std::istreambuf_iterator<char>(mifs)),
                           (std::istreambuf_iterator<char>()));
    cfg::Config sub = cfg::getConfig(subContent);
    if (!sub.registryDependencies.empty())
      throw std::runtime_error(
          "Transitive registry dependencies are not yet supported (" + id +
          ")");
    for (auto &mod : sub.modules) {
      config.modules.push_back(id + "/" + mod);
    }
  }

  return config;
}

} // namespace cfg
