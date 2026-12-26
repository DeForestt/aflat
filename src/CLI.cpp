#include "CLI.hpp"

#include <getopt.h>

#include <iostream>

bool parseCommandLine(int argc, char **argv, CommandLineOptions &opts) {
  optind = 1; // reset getopt state for repeated calls
  static option longOptions[] = {{"help", no_argument, nullptr, 'h'},
                                 {"version", no_argument, nullptr, 'V'},
                                 {"output", required_argument, nullptr, 'o'},
                                 {"debug", no_argument, nullptr, 'd'},
                                 {"quiet", no_argument, nullptr, 'q'},
                                 {"jobs", no_argument, nullptr, 'j'},
                                 {"no-jobs", no_argument, nullptr, 1001},
                                 {"trace-alerts", no_argument, nullptr, 't'},
                                 {"config", required_argument, nullptr, 'c'},
                                 {"name", required_argument, nullptr, 'n'},
                                 {"update-deps", no_argument, nullptr, 'U'},
                                 {"clean-deps", no_argument, nullptr, 'K'},
                                 {"clean-cache", no_argument, nullptr, 'C'},
                                 {"no-cache", no_argument, nullptr, 'N'},
                                 {"lib", no_argument, nullptr, 'L'},
                                 {"coverage", no_argument, nullptr, 1000},
                                 {"all", no_argument, nullptr, 1002},
                                 {"src", no_argument, nullptr, 1003},
                                 {"opt-asm", no_argument, nullptr, 1004},
                                 {"no-opt-asm", no_argument, nullptr, 1005},
                                 {"opt-inline", no_argument, nullptr, 1006},
                                 {"no-opt-inline", no_argument, nullptr, 1007},
                                 {"opt-func", no_argument, nullptr, 1008},
                                 {"no-opt-func", no_argument, nullptr, 1009},
                                 {"opt-ir", no_argument, nullptr, 1010},
                                 {"no-opt-ir", no_argument, nullptr, 1011},
                                 {nullptr, 0, nullptr, 0}};

  int opt;
  while ((opt = getopt_long(argc, argv, "hVdo:tc:qjUKn:LNC", longOptions,
                            nullptr)) != -1) {
    switch (opt) {
    case 'V':
      opts.showVersion = true;
      break;
    case 'o':
      opts.outputFile = optarg;
      break;
    case 'd':
      opts.debug = true;
      break;
    case 'q':
      opts.quiet = true;
      break;
    case 'j':
      opts.concurrent = true;
      break;
    case 1001:
      opts.concurrent = false;
      break;
    case 't':
      opts.traceAlerts = true;
      break;
    case 'c':
      opts.configFile = optarg;
      break;
    case 'n':
      opts.installName = optarg;
      break;
    case 'U':
      opts.updateDeps = true;
      break;
    case 'K':
      opts.cleanDeps = true;
      break;
    case 'L':
      opts.library = true;
      break;
    case 'C':
      opts.cleanCache = true;
      break;
    case 'N':
      opts.noCache = true;
      break;
    case 1000:
      opts.coverage = true;
      break;
    case 1002:
      opts.docsAll = true;
      break;
    case 1003:
      opts.installSource = true;
      break;
    case 1004:
      opts.optAsm = true;
      break;
    case 1005:
      opts.optAsm = false;
      break;
    case 1006:
      opts.optInline = true;
      break;
    case 1007:
      opts.optInline = false;
      break;
    case 1008:
      opts.optFunc = true;
      break;
    case 1009:
      opts.optFunc = false;
      break;
    case 1010:
      opts.optIR = true;
      break;
    case 1011:
      opts.optIR = false;
      break;
    case 'h':
    case '?':
      printUsage(argv[0]);
      return false;
    }
  }

  if (opts.showVersion)
    return true;

  if (optind >= argc) {
    printUsage(argv[0]);
    return false;
  }

  opts.command = argv[optind++];
  for (; optind < argc; ++optind) {
    opts.args.emplace_back(argv[optind]);
  }
  return true;
}

void printUsage(const char *prog) {
  std::cout << "Usage: " << prog << " [options] <command> [args]\n";
  std::cout
      << "Commands:\n"
      << "  make <name>         Create project template\n"
      << "  build               Build using aflat.cfg\n"
      << "  run                 Build and run using aflat.cfg\n"
      << "  test                Build and run tests\n"
      << "  add <module>        Add a header/src pair\n"
      << "  file <name>         Add a single source file\n"
      << "  module <name>       Add a folder-based module (mod.af)\n"
      << "  login               Save a registry token\n"
      << "  register            Provision a registry key\n"
      << "  launch              Register a package\n"
      << "  publish             Publish a package version\n"
      << "  versions <package>  List published registry versions\n"
      << "  install <package>   Install a package or add a library dependency\n"
      << "  readme [dir] [name] Generate README scaffolding\n"
      << "  docs <lib|file>     Show declarations (use --all for private)\n"
      << "  docs list           List standard library modules\n"
      << "  update              Update AFlat\n"
      << "  clean               Remove ./bin directory\n"
      << "  lsp                 Start the language server\n"
      << "  <file> [out.s]      Compile single file\n\n"
      << "Options:\n"
      << "  -o, --output <file> Output file when compiling a single file\n"
      << "  -c, --config <file> Use alternative config file\n"
      << "  -n, --name <name>   Module name when installing\n"
      << "      --src           Copy package source into a new project folder\n"
      << "  -d, --debug         Enable debug information\n"
      << "  -q, --quiet         Suppress build progress output\n"
      << "  -t, --trace-alerts  Trace CodeGenerator alerts\n"
      << "  -U, --update-deps   Refresh git dependencies\n"
      << "  -K, --clean-deps    Remove all git dependencies\n"
      << "  -C, --clean-cache   Remove build cache\n"
      << "  -N, --no-cache      Disable cache for this run\n"
      << "  -j, --jobs         Enable concurrent module builds\n"
      << "      --no-jobs      Disable concurrent module builds\n"
      << "  -L, --lib           Create a library project with make\n"
      << "      --coverage      Collect source line coverage when testing\n"
      << "      --opt-asm       Enable asm peephole optimization (default)\n"
      << "      --no-opt-asm    Disable asm peephole optimization\n"
      << "      --opt-inline    Enable asm-level function inlining (default)\n"
      << "      --no-opt-inline Disable asm-level function inlining\n"
      << "      --opt-func      Enable function-level asm passes (default)\n"
      << "      --no-opt-func   Disable function-level asm passes\n"
      << "      --opt-ir        Enable function-local IR register allocation\n"
      << "      --no-opt-ir     Disable function-local IR register allocation\n"
      << "  -V, --version       Display the compiler version\n"
      << "  -h, --help          Display this help message\n";
}
