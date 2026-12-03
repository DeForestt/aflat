#pragma once

// Canonical module identity for class namespacing.
//
// A class's identity is (module, name). The module is the file's import
// path, resolved and canonicalized: standard library files are named by
// their path relative to the library source root ("Collections/Vector"),
// project files by their path relative to the project root (the main
// input file's directory). Two spellings of the same module therefore
// mint one identity, and the same identity is produced in every
// compilation that includes the module -- which is what allows class
// symbols to be qualified with it (see qualifiedClassName).

#include <filesystem>
#include <string>

namespace moduleid {

// Process-wide roots, configured once per compilation by the driver
// (main.cpp / LSP). When unset, moduleIdForFile falls back to an empty
// module for files it cannot place, and qualifiedClassName degrades to
// the bare class name (the pre-namespacing behavior).
inline std::filesystem::path &libSrcRoot() {
  static std::filesystem::path root;
  return root;
}

inline std::filesystem::path &projectRoot() {
  static std::filesystem::path root;
  return root;
}

inline std::filesystem::path normalizeRoot(std::filesystem::path root) {
  root = std::filesystem::absolute(root).lexically_normal();
  // A trailing slash (getLibPath appends one) iterates as a final empty
  // component, which would defeat the component-wise prefix walk in
  // isUnder; strip it.
  while (root.filename().empty() && root.has_parent_path() &&
         root != root.root_path())
    root = root.parent_path();
  return root;
}

inline void configure(const std::filesystem::path &libSrc,
                      const std::filesystem::path &project) {
  if (!libSrc.empty())
    libSrcRoot() = normalizeRoot(libSrc);
  if (!project.empty())
    projectRoot() = normalizeRoot(project);
}

// While a project build (runConfig) is in flight, the project root is
// owned by that build: per-module build() calls must not re-derive it
// from each module file's parent, or cross-module class identities
// diverge. Standalone build() calls (single-file compiles, unit
// tests) configure the root from their own file instead.
inline bool &projectRootLocked() {
  static bool locked = false;
  return locked;
}

inline bool isUnder(const std::filesystem::path &file,
                    const std::filesystem::path &root) {
  if (root.empty())
    return false;
  auto fileIt = file.begin();
  for (auto rootIt = root.begin(); rootIt != root.end(); ++rootIt, ++fileIt) {
    if (fileIt == file.end() || *fileIt != *rootIt)
      return false;
  }
  return true;
}

// The readable module identity of a source file: its path relative to
// the library source root when it lives there, else relative to the
// project root, else its absolute path -- always without the ".af"
// extension and with '/' separators. Returns "" when the file cannot be
// placed and no fallback applies (only for empty input).
inline std::string moduleIdForFile(const std::filesystem::path &file) {
  if (file.empty())
    return "";
  std::filesystem::path abs =
      std::filesystem::absolute(file).lexically_normal();
  std::filesystem::path rel;
  if (isUnder(abs, libSrcRoot())) {
    rel = abs.lexically_relative(libSrcRoot());
  } else if (isUnder(abs, projectRoot())) {
    rel = abs.lexically_relative(projectRoot());
  } else {
    rel = abs;
  }
  rel.replace_extension("");
  return rel.generic_string();
}

// Symbol-safe encoding of a readable module identity. AFlat identifiers
// consist of [A-Za-z0-9_], so every other character becomes '$' and the
// encoding can never be confused with (or split into) identifier text.
inline std::string encodeModuleId(const std::string &readableModule) {
  std::string out = readableModule;
  for (auto &c : out) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    (c >= '0' && c <= '9') || c == '_';
    if (!ok)
      c = '$';
  }
  return out;
}

// The qualified identity of a class: encoded module + '$' + bare name.
// With an empty module this is just the bare name, preserving the
// historical behavior for ad-hoc parses (unit tests, LSP scratch files).
inline std::string qualifiedClassName(const std::string &readableModule,
                                      const std::string &bareName) {
  if (readableModule.empty())
    return bareName;
  return encodeModuleId(readableModule) + "$" + bareName;
}

// The bare class name of a qualified identity: the class name with the
// module prefix removed. The module prefix ends at the last '$' BEFORE
// any '<' -- type arguments are themselves qualified and contain '$',
// so a naive last-'$' split would cut into them.
inline std::string bareClassName(const std::string &qualified) {
  const auto angle = qualified.find('<');
  const std::string head =
      angle == std::string::npos ? qualified : qualified.substr(0, angle);
  const auto pos = head.find_last_of('$');
  if (pos == std::string::npos)
    return qualified;
  return head.substr(pos + 1) +
         (angle == std::string::npos ? "" : qualified.substr(angle));
}

// A type name with every class's module prefix removed, recursively
// through template arguments: "Utils$result$result<String$string>"
// becomes "result<string>". Used where code compares a type against
// the historical bare spelling of a wrapper (option<...>/result<...>)
// whose arguments may be spelled qualified.
inline std::string bareTypeName(const std::string &name) {
  const auto angle = name.find('<');
  if (angle == std::string::npos)
    return bareClassName(name);
  std::string out = bareClassName(name.substr(0, angle)) + "<";
  const std::string inner = name.substr(angle + 1, name.size() - angle - 2);
  int depth = 0;
  std::string current;
  bool first = true;
  auto flush = [&]() {
    if (!first)
      out += ",";
    first = false;
    out += bareTypeName(current);
    current.clear();
  };
  for (const char c : inner) {
    if (c == '<')
      ++depth;
    else if (c == '>')
      --depth;
    if (c == ',' && depth == 0) {
      flush();
      continue;
    }
    current += c;
  }
  flush();
  return out + ">";
}

// Resolve an import path exactly the way Import::generate does: a
// '.'-prefixed path is relative to the importing file's directory, any
// other relative path is relative to the library source root; ".af" is
// appended when missing, and a missing file falls back to the
// directory's mod.af. Returns the normalized absolute file path (which
// may not exist, mirroring the generator's behavior of reporting the
// failure later).
inline std::filesystem::path
resolveImportFile(const std::string &importPath,
                  const std::filesystem::path &cwdDir) {
  std::filesystem::path path = importPath;
  if (path.is_relative()) {
    if (!importPath.empty() && importPath[0] == '.') {
      path = cwdDir / path;
    } else {
      path = libSrcRoot() / path;
    }
  }
  if (path.extension() != ".af")
    path += ".af";
  path = std::filesystem::absolute(path).lexically_normal();
  if (!std::filesystem::exists(path)) {
    auto mod = path;
    mod.replace_extension("");
    mod /= "mod.af";
    if (std::filesystem::exists(mod))
      path = mod;
  }
  return path;
}

} // namespace moduleid
