#pragma once

#include <optional>
#include <string>
#include <vector>

struct CommandLineOptions {
  bool showVersion = false;
  bool debug = false;
  bool traceAlerts = false;
  bool quiet = false;
  bool updateDeps = false;
  bool cleanDeps = false;
  bool library = false;
  bool cleanCache = false;
  bool noCache = false;
  std::optional<bool> concurrent;
  bool coverage = false;
  bool optAsm = true;
  bool optInline = false;
  bool optFunc = true;
  bool docsAll = false;
  bool installSource = false;
  std::string installName;
  std::string outputFile; // set via -o when compiling single files
  std::string configFile = "aflat.cfg";
  std::string command;
  std::vector<std::string> args;
};

bool parseCommandLine(int argc, char **argv, CommandLineOptions &opts);
void printUsage(const char *prog);
