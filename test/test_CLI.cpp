#include "CLI.hpp"
#include "Configs.hpp"
#include "Registry.hpp"
#include "catch.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>

void buildTemplate(std::string value);
void libTemplate(std::string value);

TEST_CASE("CLI parses flags", "[cli]") {
  const char *argv[] = {"aflat", "-d", "-t", "-q", "-o", "foo.s", "build"};
  CommandLineOptions opts;
  REQUIRE(parseCommandLine(7, (char **)argv, opts));
  REQUIRE(opts.debug == true);
  REQUIRE(opts.traceAlerts == true);
  REQUIRE(opts.quiet == true);
  REQUIRE(opts.outputFile == "foo.s");
  REQUIRE(opts.command == "build");
}

TEST_CASE("CLI default output empty without flag", "[cli]") {
  const char *argv[] = {"aflat", "build"};
  CommandLineOptions opts;
  REQUIRE(parseCommandLine(2, (char **)argv, opts));
  REQUIRE(opts.outputFile.empty());
  REQUIRE(opts.command == "build");
}

TEST_CASE("CLI dependency flags", "[cli]") {
  const char *argv[] = {"aflat", "--update-deps", "--clean-deps", "build"};
  CommandLineOptions opts;
  REQUIRE(parseCommandLine(4, (char **)argv, opts));
  REQUIRE(opts.updateDeps == true);
  REQUIRE(opts.cleanDeps == true);
  REQUIRE(opts.command == "build");
}

TEST_CASE("CLI name flag", "[cli]") {
  const char *argv[] = {"aflat", "--name", "foo", "install", "repo.git"};
  CommandLineOptions opts;
  REQUIRE(parseCommandLine(5, (char **)argv, opts));
  REQUIRE(opts.installName == "foo");
  REQUIRE(opts.command == "install");
}

TEST_CASE("CLI parses install source flag after package", "[cli]") {
  const char *argv[] = {"aflat", "install", "repo.git", "--src"};
  CommandLineOptions opts;
  REQUIRE(parseCommandLine(4, (char **)argv, opts));
  REQUIRE(opts.installSource);
  REQUIRE(opts.command == "install");
  REQUIRE(opts.args == std::vector<std::string>{"repo.git"});
}

TEST_CASE("CLI installs executables and copies package source",
          "[cli][install]") {
  namespace fs = std::filesystem;
  const auto root = fs::absolute("tmp/install_cli");
  fs::remove_all(root);
  fs::create_directories(root / "package/src");
  fs::create_directories(root / "work");
  fs::create_directories(root / "home");
  std::ofstream(root / "home/.bashrc") << "# shell\n";
  std::ofstream(root / "package/aflat.cfg") << "[build]\nmain = main\n";
  std::ofstream(root / "package/src/main.af")
      << ".needs <std>\nfn main() -> int { return 0; };\n";
  std::ofstream(root / "package/README.md") << "package source\n";
  const auto compiler = fs::canonical("/proc/self/exe").parent_path() / "aflat";
  const auto package = root / "package";
  auto execute = [](const std::string &command) {
    return std::system(command.c_str()) == 0;
  };
  REQUIRE(execute("git -C \"" + package.string() + "\" init -q && git -C \"" +
                  package.string() + "\" add . && git -C \"" +
                  package.string() +
                  "\" -c user.name=test -c user.email=test@example.com commit "
                  "-qm initial"));
  const std::string prefix = "cd \"" + (root / "work").string() +
                             "\" && HOME=\"" + (root / "home").string() +
                             "\" \"" + compiler.string() + "\" install \"" +
                             package.string() + "\"";
  REQUIRE(execute(prefix + " --src"));
  CHECK(fs::exists(root / "work/package/README.md"));
  CHECK_FALSE(fs::exists(root / "work/package/.git"));
  CHECK_FALSE(fs::exists(root / "home/.aflat/bin/package"));
  REQUIRE(execute(prefix));
  CHECK(fs::exists(root / "home/.aflat/bin/package"));
  CHECK(execute("\"" + (root / "home/.aflat/bin/package").string() + "\""));
  std::ifstream shell(root / "home/.bashrc");
  const std::string shellText((std::istreambuf_iterator<char>(shell)), {});
  CHECK(shellText.find("$HOME/.aflat/bin:$PATH") != std::string::npos);
  CHECK_FALSE(execute(prefix + " --src"));

  std::ofstream(root / "package/aflat.cfg")
      << "[package]\nkind = \"lib\"\n[build]\nmain = main\n";
  REQUIRE(execute("git -C \"" + package.string() + "\" add . && git -C \"" +
                  package.string() +
                  "\" -c user.name=test -c user.email=test@example.com commit "
                  "-qm library"));
  fs::create_directories(root / "library-project");
  std::ofstream(root / "library-project/aflat.cfg") << "[dependencies]\n";
  REQUIRE(execute("cd \"" + (root / "library-project").string() + "\" && \"" +
                  compiler.string() + "\" install \"" + package.string() +
                  "\""));
  CHECK(fs::exists(root / "library-project/src/package/main.af"));
  CHECK(fs::exists(root / "library-project/package.aflat.cfg"));

  fs::rename(root / "package/src/main.af", root / "package/src/app.af");
  std::ofstream(root / "package/aflat.cfg")
      << "[package]\nkind = \"bin\"\n[build]\nmain = app\n";
  REQUIRE(execute(
      "git -C \"" + package.string() + "\" add -A && git -C \"" +
      package.string() +
      "\" -c user.name=test -c user.email=test@example.com commit -qm binary"));
  const auto output = root / "install.out";
  REQUIRE(execute(prefix + " > \"" + output.string() + "\" 2>&1"));
  std::ifstream outputFile(output);
  const std::string outputText((std::istreambuf_iterator<char>(outputFile)),
                               {});
  CHECK(outputText.find("Replaced existing package") != std::string::npos);
  CHECK(outputText.find("Add $HOME/.aflat/bin to PATH") == std::string::npos);
  fs::remove_all(root);
}

TEST_CASE("CLI library flag", "[cli]") {
  const char *argv[] = {"aflat", "--lib", "make", "proj"};
  CommandLineOptions opts;
  REQUIRE(parseCommandLine(4, (char **)argv, opts));
  REQUIRE(opts.library == true);
  REQUIRE(opts.command == "make");
  REQUIRE(opts.args.size() == 1);
  REQUIRE(opts.args[0] == std::string("proj"));
}

TEST_CASE("CLI cache flags", "[cli]") {
  const char *argv[] = {"aflat", "--no-cache", "--clean-cache", "build"};
  CommandLineOptions opts;
  REQUIRE(parseCommandLine(4, (char **)argv, opts));
  REQUIRE(opts.noCache == true);
  REQUIRE(opts.cleanCache == true);
  REQUIRE(opts.command == "build");
}

TEST_CASE("CLI concurrent build flag", "[cli]") {
  const char *argv[] = {"aflat", "-j", "build"};
  CommandLineOptions opts;
  REQUIRE(parseCommandLine(3, (char **)argv, opts));
  REQUIRE(opts.concurrent == true);
  REQUIRE(opts.command == "build");
}

TEST_CASE("CLI concurrency overrides project configuration", "[cli][Configs]") {
  auto config = cfg::getConfig("[build]\nconcurrent = true\n");
  const char *argv[] = {"aflat", "--no-jobs", "build"};
  CommandLineOptions opts;
  REQUIRE(parseCommandLine(3, (char **)argv, opts));
  REQUIRE_FALSE(opts.concurrent.value_or(config.concurrent));

  config = cfg::getConfig("[build]\nconcurrent = false\n");
  const char *enabled[] = {"aflat", "-j", "build"};
  CommandLineOptions enabledOpts;
  REQUIRE(parseCommandLine(3, (char **)enabled, enabledOpts));
  REQUIRE(enabledOpts.concurrent.value_or(config.concurrent));

  const char *defaults[] = {"aflat", "build"};
  CommandLineOptions defaultOpts;
  REQUIRE(parseCommandLine(2, (char **)defaults, defaultOpts));
  REQUIRE_FALSE(defaultOpts.concurrent.value_or(config.concurrent));
  config.concurrent = true;
  REQUIRE(defaultOpts.concurrent.value_or(config.concurrent));
}

TEST_CASE("CLI coverage flag", "[cli][coverage]") {
  const char *argv[] = {"aflat", "test", "--coverage"};
  CommandLineOptions opts;
  REQUIRE(parseCommandLine(3, (char **)argv, opts));
  REQUIRE(opts.coverage == true);
  REQUIRE(opts.command == "test");
}

TEST_CASE("CLI coverage reports uncovered production lines",
          "[cli][coverage]") {
  namespace fs = std::filesystem;
  const fs::path project = fs::current_path() / "tmp/coverage_cli";
  fs::remove_all(project);
  fs::create_directories(project / "src/test");
  fs::create_directories(project / "src/vendor");
  fs::create_directories(project / "bin");
  fs::create_directories(project / ".cache/coverage/vendor");

  std::ofstream staleCoverage(project /
                              ".cache/coverage/vendor/mod.s.coverage");
  staleCoverage << "__stale_vendor_counter\n./src/vendor/mod.af\n4\n";
  staleCoverage.close();

  std::ofstream config(project / "aflat.cfg");
  config << "[build]\nmain = calc\ntest = test/test\n"
            "[dependencies]\nvendor = "
            "\"https://example.invalid/vendor.git\"\n";
  config.close();

  std::ofstream vendorConfig(project / "vendor.aflat.cfg");
  vendorConfig << "[dependencies]\nvendor = \"./src/mod.af\"\n";
  vendorConfig.close();

  std::ofstream vendor(project / "src/vendor/mod.af");
  vendor << ".needs <std>\n\n"
            "export fn identity(const int value) -> int {\n"
            "  return value;\n"
            "};\n";
  vendor.close();

  std::ofstream production(project / "src/calc.af");
  production << ".needs <std>\n\n"
                "import {identity} from \"./vendor\" under vendor;\n\n"
                "export fn classify(const int value) -> int {\n"
                "  if vendor.identity(value) > 0 {\n"
                "    return 1;\n"
                "  };\n"
                "  return 0;\n"
                "};\n";
  production.close();

  std::ofstream tests(project / "src/test/test.af");
  tests << ".needs <std>\n.needs <test>\n"
           "import {classify} from \"../calc\" under calc;\n"
           "import {describe, it, assertEqual, summary} from \"ATest\" under "
           "test;\n"
           "fn main() -> int {\n"
           "  test.describe(\"coverage\", fn () {\n"
           "    test.it(\"covers one branch\", fn () {\n"
           "      test.assertEqual(calc.classify(1), 1);\n"
           "    });\n"
           "  });\n"
           "  test.summary();\n"
           "  return 0;\n"
           "};\n";
  tests.close();

  const fs::path compiler =
      fs::canonical("/proc/self/exe").parent_path() / "aflat";
  const fs::path output = project / "coverage.out";
  const std::string command =
      "cd \"" + project.string() + "\" && \"" + compiler.string() +
      "\" test --coverage --quiet > \"" + output.string() + "\" 2>&1";
  REQUIRE(std::system(command.c_str()) == 0);

  std::ifstream report(output);
  const std::string content((std::istreambuf_iterator<char>(report)),
                            std::istreambuf_iterator<char>());
  CHECK(content.find("./src/calc.af: 2/3 (66.7%)") != std::string::npos);
  CHECK(content.find("missing: 9") != std::string::npos);
  CHECK(content.find("may be dead code or missing test coverage") !=
        std::string::npos);
  CHECK(content.find("src/test/test.af:") == std::string::npos);
  CHECK(content.find("src/vendor/mod.af:") == std::string::npos);

  fs::remove_all(project);
}

TEST_CASE("generated project README documents native async resources",
          "[cli][readme][async]") {
  namespace fs = std::filesystem;
  const auto project = fs::path("tmp/generated_async_readme");
  fs::remove_all(project);

  buildTemplate(project.string());

  std::ifstream input(project / "README.md");
  REQUIRE(input.is_open());
  const std::string readme((std::istreambuf_iterator<char>(input)),
                           std::istreambuf_iterator<char>());
  CHECK(readme.find("aflat docs Async") != std::string::npos);
  CHECK(readme.find("aflat test --coverage") != std::string::npos);
  CHECK(readme.find("async fn") != std::string::npos);
  CHECK(readme.find("Async.md") != std::string::npos);

  fs::remove_all(project);
}

TEST_CASE("CLI lsp command", "[cli]") {
  const char *argv[] = {"aflat", "lsp"};
  CommandLineOptions opts;
  REQUIRE(parseCommandLine(2, (char **)argv, opts));
  REQUIRE(opts.command == "lsp");
  REQUIRE(opts.args.empty());
}

TEST_CASE("CLI accepts package version information command", "[cli]") {
  const char *argv[] = {"aflat", "versions", "example"};
  CommandLineOptions opts;
  REQUIRE(parseCommandLine(3, (char **)argv, opts));
  REQUIRE(opts.command == "versions");
  REQUIRE(opts.args == std::vector<std::string>{"example"});
}

TEST_CASE("CLI docs shows declarations and resolves configured modules",
          "[cli][docs]") {
  namespace fs = std::filesystem;
  const auto project = fs::current_path() / "tmp/docs_features";
  fs::create_directories(project / "src/widget");
  std::ofstream config(project / "aflat.cfg");
  config << "[dependencies]\nwidget = \"./src/widget/mod.af\"\n";
  config.close();
  std::ofstream source(project / "src/widget/mod.af");
  source << "class Widget {\n"
            "  private Lock mutex = new Lock();\n"
            "  private fn secret() -> int { return 1; };\n"
            "  fn visible(\n    const int value\n  ) -> int {\n"
            "    string s = \"} // not a comment\";\n    return value;\n  };\n"
            "  fn after() -> int { return 2; };\n};\n"
            "types(T)\nwhen (T is primitive)\n"
            "export fn publicFunction() -> int { return 1; };\n";
  source.close();
  const auto compiler = fs::canonical("/proc/self/exe").parent_path() / "aflat";
  const auto output = project / "output";
  auto run = [&](const std::string &args) {
    std::string command = "cd \"" + project.string() + "\" && \"" +
                          compiler.string() + "\" docs " + args + " > \"" +
                          output.string() + "\" 2>&1";
    REQUIRE(std::system(command.c_str()) == 0);
    std::ifstream in(output);
    return std::string(std::istreambuf_iterator<char>(in), {});
  };
  const auto docs = run("widget");
  CHECK(docs.find("visible( const int value )") != std::string::npos);
  CHECK(docs.find("after()") != std::string::npos);
  CHECK(docs.find("publicFunction()") != std::string::npos);
  CHECK(docs.find("secret()") == std::string::npos);
  CHECK(docs.find("new Lock") == std::string::npos);
  CHECK(docs.find("types(T)") == std::string::npos);
  CHECK(docs.find("when (T") == std::string::npos);
  CHECK(run("widget --all").find("secret()") != std::string::npos);
  CHECK(run("list").find("HTTP/Server\n") != std::string::npos);
  CHECK(run("String").find("Guide: ") != std::string::npos);
  CHECK(run("HTTP").find("HTTP.af") != std::string::npos);
  fs::remove_all(project);
}

TEST_CASE("CLI version flag requires no command", "[cli]") {
  const char *argv[] = {"aflat", "--version"};
  CommandLineOptions opts;
  REQUIRE(parseCommandLine(2, (char **)argv, opts));
  REQUIRE(opts.showVersion);
}

TEST_CASE("generated project configs include registry metadata",
          "[cli][Configs]") {
  namespace fs = std::filesystem;
  const auto base = fs::path("tmp/generated_registry_templates");
  fs::remove_all(base);
  buildTemplate((base / "application").string());
  libTemplate((base / "library").string());
  for (const auto &name : {"application", "library"}) {
    std::ifstream input(base / name / "aflat.cfg");
    REQUIRE(input.is_open());
    std::string content((std::istreambuf_iterator<char>(input)), {});
    auto config = cfg::getConfig(content);
    CHECK(config.packageName == name);
    CHECK(config.packageVersion == "0.1.0");
    CHECK(config.aflatVersion ==
          std::string("^") + registry::compilerVersion());
    CHECK(content.find("[dependencies]") != std::string::npos);
    CHECK(config.entryPoint ==
          (std::string(name) == "library" ? "mod" : "main"));
  }
  fs::remove_all(base);
}
