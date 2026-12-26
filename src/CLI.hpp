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
  bool optInline = true;
  bool optFunc = true;
  bool optIR = true; // shipped default ON, like the other asm
                     // passes; --no-opt-ir is the escape hatch.
                     // (Was opt-in during development; flipped after
                     // all verification gates passed — see DESIGN.md.)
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
