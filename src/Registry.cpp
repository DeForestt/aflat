#include "Registry.hpp"
#include "Configs.hpp"
#include <algorithm>
#include <array>
#include <boost/property_tree/json_parser.hpp>
#include <cstdlib>
#include <curl/curl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

namespace registry {
namespace {
using boost::property_tree::ptree;
using Version = std::array<unsigned long long, 3>;
Version parseVersion(const std::string &text) {
  Version result{};
  size_t start = 0;
  for (size_t i = 0; i < 3; ++i) {
    size_t end = text.find('.', start);
    if ((i < 2 && end == std::string::npos) ||
        (i == 2 && end != std::string::npos))
      throw std::runtime_error("Invalid version: " + text);
    auto part =
        text.substr(start, end == std::string::npos ? end : end - start);
    if (part.empty() || (part.size() > 1 && part[0] == '0'))
      throw std::runtime_error("Invalid version: " + text);
    unsigned long long n = 0;
    for (char c : part) {
      if (c < '0' || c > '9' ||
          n > (std::numeric_limits<unsigned long long>::max() - (c - '0')) / 10)
        throw std::runtime_error("Invalid version: " + text);
      n = n * 10 + c - '0';
    }
    result[i] = n;
    start = end + 1;
  }
  return result;
}
std::string base() {
  const char *v = std::getenv("AFLAT_REGISTRY_URL");
  std::string s = v && *v ? v : "https://aflat-registry.fly.dev";
  while (!s.empty() && s.back() == '/')
    s.pop_back();
  return s;
}
size_t writeBody(char *data, size_t size, size_t count, void *target) {
  static_cast<std::string *>(target)->append(data, size * count);
  return size * count;
}
std::string encode(const std::string &s) {
  CURL *c = curl_easy_init();
  if (!c)
    throw std::runtime_error("Cannot initialize curl");
  char *p = curl_easy_escape(c, s.c_str(), static_cast<int>(s.size()));
  if (!p) {
    curl_easy_cleanup(c);
    throw std::runtime_error("Cannot encode URL");
  }
  std::string out(p);
  curl_free(p);
  curl_easy_cleanup(c);
  return out;
}
ptree request(const std::string &path, const ptree *body = nullptr,
              const std::string &key = "") {
  CURL *c = curl_easy_init();
  if (!c)
    throw std::runtime_error("Cannot initialize curl");
  std::string url = base() + path, response, json;
  curl_slist *headers = nullptr;
  if (body) {
    std::ostringstream out;
    boost::property_tree::write_json(out, *body, false);
    json = out.str();
    headers = curl_slist_append(headers, "Content-Type: application/json");
    curl_easy_setopt(c, CURLOPT_POSTFIELDS, json.c_str());
  }
  if (!key.empty()) {
    if (key.find_first_of("\r\n") != std::string::npos) {
      curl_easy_cleanup(c);
      curl_slist_free_all(headers);
      throw std::runtime_error("Invalid API key");
    }
    headers = curl_slist_append(headers, ("x-api-key: " + key).c_str());
  }
  curl_easy_setopt(c, CURLOPT_URL, url.c_str());
  curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers);
  curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, writeBody);
  curl_easy_setopt(c, CURLOPT_WRITEDATA, &response);
  curl_easy_setopt(c, CURLOPT_TIMEOUT, 30L);
  curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
  CURLcode result = curl_easy_perform(c);
  long status = 0;
  curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
  curl_slist_free_all(headers);
  curl_easy_cleanup(c);
  if (result != CURLE_OK)
    throw std::runtime_error(std::string("Registry request failed: ") +
                             curl_easy_strerror(result));
  ptree tree;
  try {
    std::istringstream in(response);
    boost::property_tree::read_json(in, tree);
  } catch (...) {
    throw std::runtime_error("Registry returned invalid JSON (HTTP " +
                             std::to_string(status) + ")");
  }
  if (status < 200 || status >= 300)
    throw std::runtime_error("Registry HTTP " + std::to_string(status) + ": " +
                             tree.get<std::string>("error", "request failed"));
  return tree;
}
std::filesystem::path credentialPath() {
  const char *xdg = std::getenv("XDG_CONFIG_HOME");
  const char *home = std::getenv("HOME");
  if (xdg && *xdg)
    return std::filesystem::path(xdg) / "aflat" / "registry-token";
  if (!home || !*home)
    throw std::runtime_error("HOME is not set");
  return std::filesystem::path(home) / ".config/aflat/registry-token";
}
void saveKey(const std::string &key) {
  if (key.empty() || key.find_first_of("\r\n") != std::string::npos)
    throw std::runtime_error("Invalid empty or multiline token");
  auto path = credentialPath();
  std::filesystem::create_directories(path.parent_path());
  mode_t old = umask(0077);
  std::ofstream out(path, std::ios::trunc);
  umask(old);
  if (!out)
    throw std::runtime_error("Cannot save token");
  chmod(path.c_str(), 0600);
  out << key << '\n';
  if (!out)
    throw std::runtime_error("Cannot save token");
}
std::string loadKey() {
  std::ifstream in(credentialPath());
  std::string key;
  std::getline(in, key);
  if (key.empty())
    throw std::runtime_error(
        "No registry token; run aflat login or aflat register");
  return key;
}
std::string prompt(const std::string &label, const std::string &fallback = "",
                   bool secret = false) {
  std::cout << label;
  if (!fallback.empty())
    std::cout << " [" << fallback << "]";
  std::cout << ": " << std::flush;
  termios saved{};
  bool hidden =
      secret && isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &saved) == 0;
  if (hidden) {
    auto t = saved;
    t.c_lflag &= ~ECHO;
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &t);
  }
  std::string s;
  bool ok = static_cast<bool>(std::getline(std::cin, s));
  if (hidden) {
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &saved);
    std::cout << '\n';
  }
  if (!ok)
    throw std::runtime_error("Input ended");
  return s.empty() ? fallback : s;
}
std::string gitValue(const std::string &cmd) {
  FILE *f = popen(cmd.c_str(), "r");
  if (!f)
    return "";
  char buf[512];
  std::string out;
  while (fgets(buf, sizeof buf, f))
    out += buf;
  if (pclose(f) != 0)
    return "";
  while (!out.empty() && (out.back() == '\n' || out.back() == '\r'))
    out.pop_back();
  return out;
}
} // namespace
const char *compilerVersion() { return AFLAT_VERSION; }

std::string installRequirement(const std::string &selectedVersion,
                               const std::string &requestedRequirement) {
  parseVersion(selectedVersion);
  return requestedRequirement.empty() ? "^" + selectedVersion
                                      : requestedRequirement;
}

bool compatible(const std::string &version, const std::string &requirement) {
  auto v = parseVersion(version);
  if (requirement.empty() || requirement == "*")
    return true;
  char op = requirement[0];
  auto min = parseVersion(op == '^' || op == '~' ? requirement.substr(1)
                                                 : requirement);
  if (op != '^' && op != '~')
    return v == min;
  if (v < min)
    return false;
  if (op == '~')
    return v[0] == min[0] && v[1] == min[1];
  if (min[0])
    return v[0] == min[0];
  if (min[1])
    return v[0] == 0 && v[1] == min[1];
  return v == min;
}

void sortReleases(std::vector<Release> &releases) {
  auto parsed = [](const std::string &version, Version &value) {
    try {
      value = parseVersion(version);
      return true;
    } catch (const std::exception &) {
      return false;
    }
  };
  std::stable_sort(releases.begin(), releases.end(),
                   [&](const Release &a, const Release &b) {
                     Version av{}, bv{};
                     bool validA = parsed(a.version, av),
                          validB = parsed(b.version, bv);
                     if (validA != validB)
                       return validA;
                     return validA ? av > bv : a.version > b.version;
                   });
}

std::vector<Release> listReleases(const std::string &package) {
  auto list = request("/api/packages/" + encode(package) + "/versions");
  std::vector<Release> releases;
  for (const auto &entry : list) {
    const auto &v = entry.second;
    releases.push_back({v.get<std::string>("version", ""),
                        v.get<std::string>("aflatVersion", ""),
                        v.get<std::string>("commit", "")});
  }
  return releases;
}

Release selectRelease(const std::vector<Release> &releases,
                      const std::string &requirement,
                      const std::string &compilerVersion) {
  Release best;
  for (const auto &r : releases) {
    try {
      if (r.aflatVersion.empty() || !compatible(r.version, requirement) ||
          !compatible(compilerVersion, r.aflatVersion) || r.commit.empty())
        continue;
      if (best.version.empty() ||
          parseVersion(best.version) < parseVersion(r.version))
        best = r;
    } catch (const std::exception &) {
    }
  }
  if (best.version.empty())
    throw std::runtime_error("No compatible published version found");
  return best;
}
Resolved resolve(const std::string &package, const std::string &requirement) {
  auto path = "/api/packages/" + encode(package);
  auto info = request(path);
  auto releases = listReleases(package);
  auto selected = selectRelease(releases, requirement, AFLAT_VERSION);
  auto url = info.get<std::string>("repositoryUrl", "");
  if (url.empty())
    throw std::runtime_error("Registry returned an empty repository URL");
  return {url, selected.version, selected.commit};
}
int command(const std::string &name, const std::vector<std::string> &args,
            const std::string &configFile) {
  try {
    if (name == "versions") {
      if (args.size() != 1 || args[0].empty()) {
        std::cerr << "Usage: aflat versions <registry-package>\n";
        return 1;
      }
      auto info = request("/api/packages/" + encode(args[0]));
      auto releases = listReleases(args[0]);
      sortReleases(releases);
      auto field = [&](const char *key) {
        auto value = info.get<std::string>(key, "");
        return value.empty() ? std::string("unspecified") : value;
      };
      auto packageName = info.get<std::string>("name", "");
      std::cout << "Package: " << (packageName.empty() ? args[0] : packageName)
                << "\nDescription: " << field("description")
                << "\nRepository: " << field("repositoryUrl")
                << "\nOwner: " << field("ownerUserId")
                << "\nPackage ID: " << field("id") << "\n\n";
      if (releases.empty()) {
        std::cout << "No published versions for " << args[0] << ".\n";
        return 0;
      }
      std::cout << "Versions of " << args[0] << " (AFlat " << compilerVersion()
                << "):\n";
      for (const auto &release : releases) {
        std::string status = "unavailable";
        try {
          parseVersion(release.version);
          if (!release.aflatVersion.empty() && release.commit.size() >= 7 &&
              release.commit.size() <= 64 &&
              std::all_of(release.commit.begin(), release.commit.end(),
                          [](unsigned char c) { return std::isxdigit(c); }))
            status = compatible(compilerVersion(), release.aflatVersion)
                         ? "compatible"
                         : "incompatible";
        } catch (const std::exception &) {
        }
        std::cout << "  " << release.version << "  " << status << "  (AFlat "
                  << (release.aflatVersion.empty() ? "unspecified"
                                                   : release.aflatVersion)
                  << ")\n    Commit: "
                  << (release.commit.empty() ? "unspecified" : release.commit)
                  << "\n";
      }
      return 0;
    }
    if (name == "login") {
      auto key = args.empty() ? prompt("Registry token", "", true) : args.at(0);
      saveKey(key);
      std::cout << "Registry token saved.\n";
      return 0;
    }
    if (name == "register") {
      auto user = args.empty()
                      ? prompt("User ID",
                               std::getenv("USER") ? std::getenv("USER") : "")
                      : args.at(0);
      if (user.empty())
        throw std::runtime_error("User ID is required");
      ptree b;
      b.put("userId", user);
      auto key = request("/api/keys", &b).get<std::string>("key");
      saveKey(key);
      std::cout << "Registry key provisioned and saved.\n";
      return 0;
    }
    std::ifstream in(configFile);
    if (!in)
      throw std::runtime_error("Cannot open " + configFile);
    std::string text((std::istreambuf_iterator<char>(in)), {});
    auto config = cfg::getConfig(text);
    if (name == "launch") {
      auto package =
          prompt("Package name",
                 config.packageName.empty()
                     ? std::filesystem::current_path().filename().string()
                     : config.packageName);
      auto url = prompt("Repository URL",
                        config.repositoryUrl.empty()
                            ? gitValue("git remote get-url origin 2>/dev/null")
                            : config.repositoryUrl);
      auto description = prompt("Description", config.description);
      if (package.empty() || url.empty())
        throw std::runtime_error(
            "Package name and repository URL are required");
      ptree b;
      b.put("name", package);
      b.put("repositoryUrl", url);
      b.put("description", description);
      request("/api/packages", &b, loadKey());
      std::cout << "Registered " << package << ".\n";
      return 0;
    }
    if (name == "publish") {
      auto package = prompt("Package name", config.packageName);
      auto version = prompt("Version", config.packageVersion);
      auto aflatVersion =
          prompt("AFlat requirement", config.aflatVersion.empty()
                                          ? std::string("^") + AFLAT_VERSION
                                          : config.aflatVersion);
      auto commit =
          prompt("Git commit", gitValue("git rev-parse HEAD 2>/dev/null"));
      if (package.empty() || version.empty() || aflatVersion.empty() ||
          commit.empty())
        throw std::runtime_error("All fields are required");
      parseVersion(version);
      compatible(AFLAT_VERSION, aflatVersion);
      ptree b;
      b.put("version", version);
      b.put("aflatVersion", aflatVersion);
      b.put("commit", commit);
      request("/api/packages/" + encode(package) + "/versions", &b, loadKey());
      std::cout << "Published " << package << " " << version << ".\n";
      return 0;
    }
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
  return 1;
}
} // namespace registry
