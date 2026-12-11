#pragma once
#include <string>
#include <vector>

namespace registry {
const char *compilerVersion();
struct Release {
  std::string version, aflatVersion, commit;
};
void sortReleases(std::vector<Release> &releases);
std::vector<Release> listReleases(const std::string &package);
bool compatible(const std::string &version, const std::string &requirement);
std::string installRequirement(const std::string &selectedVersion,
                               const std::string &requestedRequirement);
Release selectRelease(const std::vector<Release> &releases,
                      const std::string &requirement,
                      const std::string &compilerVersion);
struct Resolved {
  std::string url, version, commit;
};
Resolved resolve(const std::string &package, const std::string &requirement);
int command(const std::string &name, const std::vector<std::string> &args,
            const std::string &configFile);
} // namespace registry
