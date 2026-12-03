#include "Parser/AST/Statements/Import.hpp"
#include <algorithm>

#include <filesystem>
#include <fstream>
#include <unordered_map>
#include <utility>
#include <vector>

#include "CodeGenerator/CodeGenerator.hpp"
#include "CodeGenerator/Scope/ScopeManager.hpp"
#include "CodeGenerator/Utils.hpp"
#include "ErrorReporter.hpp"
#include "ModuleId.hpp"
#include "Parser/Lower.hpp"
#include "Parser/Parser.hpp"
#include "PreProcessor.hpp"

namespace ast {

namespace {

class NamespaceTableGuard {
public:
  explicit NamespaceTableGuard(gen::CodeGenerator &generator)
      : generator(generator), snapshot(generator.nameSpaceTable()) {}

  ~NamespaceTableGuard() { generator.nameSpaceTable() = snapshot; }

private:
  gen::CodeGenerator &generator;
  HashMap<std::string> snapshot;
};

// The namespace stem of an import path: the file's stem, except that
// a directory import's "mod.af" takes the directory's name. Import
// paths are mutated by the mod.af fallback during generation, so
// deriving the stem from whichever spelling is current would mint
// "mod" for one pass and the directory name for another; the stem
// must be the same for every pass over the same import.
static std::string importStemForPath(const std::string &path) {
  std::filesystem::path p(path);
  std::string stem = p.stem().string();
  if (stem == "mod" && p.has_parent_path())
    return p.parent_path().filename().string();
  return stem;
}

class CwdGuard {
public:
  explicit CwdGuard(gen::CodeGenerator &generator)
      : generator(generator), snapshot(generator.cwd()) {}

  ~CwdGuard() { generator.cwd() = snapshot; }

private:
  gen::CodeGenerator &generator;
  std::filesystem::path snapshot;
};

class ActiveImportGuard {
public:
  ActiveImportGuard(gen::CodeGenerator &generator, std::string path)
      : generator(generator), path(std::move(path)),
        active(generator.activeImports().find(this->path) ==
               generator.activeImports().end()) {
    if (active)
      generator.activeImports().insert(this->path);
  }

  ~ActiveImportGuard() {
    if (active)
      generator.activeImports().erase(path);
  }

  bool isActive() const { return active; }

private:
  gen::CodeGenerator &generator;
  std::string path;
  bool active = false;
};

} // namespace

static void
collectImportNamespacesImpl(ast::Statement *stmt,
                            std::unordered_map<std::string, std::string> &map) {
  if (!stmt)
    return;
  if (auto seq = dynamic_cast<ast::Sequence *>(stmt)) {
    collectImportNamespacesImpl(seq->Statement1, map);
    collectImportNamespacesImpl(seq->Statement2, map);
  } else if (auto imp = dynamic_cast<ast::Import *>(stmt)) {
    map[imp->nameSpace] = importStemForPath(imp->path);
  }
}

static void
collectFunctionNamesImpl(ast::Statement *stmt,
                         std::unordered_map<std::string, std::string> &map) {
  if (!stmt)
    return;
  if (auto seq = dynamic_cast<ast::Sequence *>(stmt)) {
    collectFunctionNamesImpl(seq->Statement1, map);
    collectFunctionNamesImpl(seq->Statement2, map);
  } else if (auto func = dynamic_cast<ast::Function *>(stmt)) {
    map.emplace(func->ident.ident, "");
  }
}

static void registerClassShells(ast::Statement *stmt,
                                gen::CodeGenerator &generator) {
  if (stmt == nullptr)
    return;
  std::vector<ast::Statement *> stack{stmt};
  while (!stack.empty()) {
    ast::Statement *node = stack.back();
    stack.pop_back();
    if (node == nullptr)
      continue;
    if (auto seq = dynamic_cast<ast::Sequence *>(node)) {
      stack.push_back(seq->Statement2);
      stack.push_back(seq->Statement1);
      continue;
    }

    auto cls = dynamic_cast<ast::Class *>(node);
    if (cls == nullptr)
      continue;

    if (!cls->genericTypes.empty())
      continue;

    gen::Class *type = nullptr;
    const std::string qualified =
        moduleid::qualifiedClassName(cls->moduleId, cls->ident.ident);
    auto existing = generator.typeList()[qualified];
    if (existing != nullptr) {
      auto *existingClass = dynamic_cast<gen::Class *>(*existing);
      if (existingClass == nullptr || !existingClass->declarationOnly)
        continue;
      type = existingClass;
    } else {
      type = new gen::Class();
      generator.typeList().push(type);
    }
    type->Ident = qualified;
    type->hidden = cls->hidden;
    type->safeType = cls->safeType;
    type->dynamic = cls->dynamic;
    type->pedantic = cls->pedantic;
    type->uniqueType = cls->uniqueType;
    type->declarationOnly = true;
    type->contract = cls->contract;
    type->body = cls->statement;
    type->templateModuleRoot = cls->templateModuleRoot;
    type->templateModuleCwd = cls->templateModuleCwd;
    type->templateModuleFile = cls->templateModuleFile;
    type->templateModuleSource = cls->templateModuleSource;
    type->templateNamespaceMap = cls->templateNamespaceMap;

    auto prevScope = generator.scope();
    auto prevGlobal = generator.globalScope();
    generator.scope() = type;
    generator.globalScope() = false;

    links::LinkedList<gen::Symbol> table;
    bool layoutAvailable = true;
    auto collect = [&](auto &&self, ast::Statement *node) -> void {
      if (node == nullptr)
        return;
      if (auto innerSeq = dynamic_cast<ast::Sequence *>(node)) {
        self(self, innerSeq->Statement1);
        self(self, innerSeq->Statement2);
        return;
      }

      std::string ident;
      ast::Type typeInfo;
      int count = 1;
      bool local = false;
      bool shouldCollect = false;

      if (auto dec = dynamic_cast<ast::Declare *>(node)) {
        ident = dec->ident;
        typeInfo = dec->type;
        count = 1;
        local = dec->local;
        shouldCollect = true;
      } else if (auto decArr = dynamic_cast<ast::DecArr *>(node)) {
        ident = decArr->ident;
        typeInfo = decArr->type;
        count = decArr->count;
        shouldCollect = true;
      } else if (auto decAssign = dynamic_cast<ast::DecAssign *>(node)) {
        ident = decAssign->declare->ident;
        typeInfo = decAssign->declare->type;
        count = 1;
        local = decAssign->declare->local;
        shouldCollect = true;
      } else if (auto decAssignArr = dynamic_cast<ast::DecAssignArr *>(node)) {
        ident = decAssignArr->declare->ident;
        typeInfo = decAssignArr->declare->type;
        count = decAssignArr->declare->count;
        shouldCollect = true;
      }

      if (!shouldCollect || ident.empty())
        return;

      if (table.search<std::string>(gen::utils::searchSymbol, ident) != nullptr)
        return;

      if (auto typeEntry = generator.typeList()[typeInfo.typeName]) {
        if (dynamic_cast<gen::Enum *>(*typeEntry) != nullptr) {
          typeInfo.size = asmc::DWord;
          typeInfo.opType = asmc::Hard;
        }
      }

      gen::Symbol symbol;
      symbol.symbol = ident;
      symbol.type = typeInfo;
      symbol.local = local;
      symbol.mutable_ = true;
      symbol.readOnly = false;
      int fieldSize = gen::utils::sizeToInt(typeInfo.size);
      if (local) {
        auto nestedEntry = generator.typeList()[typeInfo.typeName];
        auto nested = nestedEntry == nullptr
                          ? nullptr
                          : dynamic_cast<gen::Class *>(*nestedEntry);
        if (nested == nullptr || nested->instanceSize <= 0) {
          // Its import may still be pending in this cycle. Keep the type
          // predeclared and let normal class generation finish its layout.
          layoutAvailable = false;
          return;
        }
        fieldSize = nested->instanceSize;
      }
      const int bytes =
          fieldSize * std::max(1, count) * std::max(1, typeInfo.arraySize);
      int alignment = std::max(1, std::min(fieldSize, 8));
      int current = table.head == nullptr ? 0 : table.peek().byteMod;
      symbol.byteMod = gen::utils::alignTo(current, alignment) + bytes;
      table.push(symbol);
    };

    collect(collect, cls->contract);
    collect(collect, cls->statement);
    if (layoutAvailable) {
      type->SymbolTable = table;
      type->publicSymbols = table;
      // Circular imports use this shell before the class is generated. Local
      // fields need its inline size at that point, not the default zero size.
      type->instanceSize = table.head == nullptr ? 1 : table.peek().byteMod;
    }

    generator.scope() = prevScope;
    generator.globalScope() = prevGlobal;
  }
}

static void predeclareImportTypes(ast::Statement *stmt,
                                  gen::CodeGenerator &generator) {
  if (stmt == nullptr)
    return;
  std::vector<ast::Statement *> stack{stmt};
  while (!stack.empty()) {
    ast::Statement *node = stack.back();
    stack.pop_back();
    if (node == nullptr)
      continue;
    if (auto seq = dynamic_cast<ast::Sequence *>(node)) {
      stack.push_back(seq->Statement2);
      stack.push_back(seq->Statement1);
      continue;
    }

    if (auto cls = dynamic_cast<ast::Class *>(node)) {
      const std::string qualified =
          moduleid::qualifiedClassName(cls->moduleId, cls->ident.ident);
      if (!cls->genericTypes.empty() ||
          generator.typeList()[qualified] != nullptr)
        continue;

      auto *type = new gen::Class();
      type->Ident = qualified;
      type->hidden = cls->hidden;
      type->safeType = cls->safeType;
      type->dynamic = cls->dynamic;
      type->pedantic = cls->pedantic;
      type->uniqueType = cls->uniqueType;
      type->declarationOnly = true;
      type->contract = cls->contract;
      type->body = cls->statement;
      type->templateModuleRoot = cls->templateModuleRoot;
      type->templateModuleCwd = cls->templateModuleCwd;
      type->templateModuleFile = cls->templateModuleFile;
      type->templateModuleSource = cls->templateModuleSource;
      type->templateNamespaceMap = cls->templateNamespaceMap;
      generator.typeList().push(type);
    } else if (auto enm = dynamic_cast<ast::Enum *>(node)) {
      const std::string qualified =
          moduleid::qualifiedClassName(enm->moduleId, enm->Ident);
      if (generator.typeList()[qualified] != nullptr)
        continue;
      auto *type = new gen::Enum();
      type->Ident = qualified;
      type->hidden = false;
      type->size = 4;
      generator.typeList().push(type);
    }
  }
}

void collectImportNamespaces(
    ast::Statement *stmt, std::unordered_map<std::string, std::string> &map) {
  collectImportNamespacesImpl(stmt, map);
}

static void stampImportedGeneratedSources(ast::Statement *stmt,
                                          const std::string &file,
                                          const std::string &source) {
  if (stmt == nullptr)
    return;
  if (auto seq = dynamic_cast<ast::Sequence *>(stmt)) {
    stampImportedGeneratedSources(seq->Statement1, file, source);
    stampImportedGeneratedSources(seq->Statement2, file, source);
  } else if (auto cls = dynamic_cast<ast::Class *>(stmt)) {
    cls->templateModuleFile = file;
    cls->templateModuleSource = source;
  } else if (auto func = dynamic_cast<ast::Function *>(stmt)) {
    if (func->definitionFile.empty()) {
      func->definitionFile = file;
      func->definitionSource = source;
    }
  } else if (auto trans = dynamic_cast<ast::Transform *>(stmt)) {
    trans->definitionFile = file;
    trans->definitionSource = source;
  }
}

static void collectTypeImportIdents(ast::Statement *stmt,
                                    std::vector<std::string> &idents) {
  if (stmt == nullptr)
    return;
  std::vector<ast::Statement *> stack{stmt};
  while (!stack.empty()) {
    ast::Statement *node = stack.back();
    stack.pop_back();
    if (node == nullptr)
      continue;
    if (auto seq = dynamic_cast<ast::Sequence *>(node)) {
      stack.push_back(seq->Statement2);
      stack.push_back(seq->Statement1);
      continue;
    }
    if (auto cls = dynamic_cast<ast::Class *>(node)) {
      idents.push_back(cls->ident.ident);
    } else if (auto enm = dynamic_cast<ast::Enum *>(node)) {
      idents.push_back(enm->Ident);
    } else if (auto trans = dynamic_cast<ast::Transform *>(node)) {
      idents.push_back(trans->ident);
    }
  }
}

static bool containsGenericClass(ast::Statement *stmt) {
  if (stmt == nullptr)
    return false;
  std::vector<ast::Statement *> stack{stmt};
  while (!stack.empty()) {
    ast::Statement *node = stack.back();
    stack.pop_back();
    if (node == nullptr)
      continue;
    if (auto seq = dynamic_cast<ast::Sequence *>(node)) {
      stack.push_back(seq->Statement2);
      stack.push_back(seq->Statement1);
      continue;
    }
    if (auto cls = dynamic_cast<ast::Class *>(node);
        cls != nullptr && !cls->genericTypes.empty())
      return true;
  }
  return false;
}

static asmc::File
emitTypeShells(ast::Statement *added, gen::CodeGenerator &generator,
               const std::string &id, const std::string &cwd,
               const std::unordered_map<std::string, std::string> &nsMap,
               ast::Statement *templateRoot, const std::string &sourceFile,
               const std::string &sourceText) {
  asmc::File output;
  const std::string sourceModule = moduleid::moduleIdForFile(sourceFile);
  std::vector<std::string> typeIdents;
  collectTypeImportIdents(added, typeIdents);
  for (const auto &ident : typeIdents) {
    const std::string qualified =
        moduleid::qualifiedClassName(sourceModule, ident);
    // Repeated dependency imports usually find complete types. Check before
    // extractAll clones a class body that generation would immediately ignore.
    auto generic = generator.genericTypes().find(qualified);
    if (generic != generator.genericTypes().end() &&
        generic->second != nullptr &&
        generic->second->templateModuleRoot != nullptr)
      continue;
    auto existing = generator.typeList()[qualified];
    auto existingClass =
        existing == nullptr ? nullptr : dynamic_cast<gen::Class *>(*existing);
    if (existingClass != nullptr && !existingClass->declarationOnly)
      continue;
    auto allStmts = gen::utils::extractAll(ident, added, id);
    for (auto stmt : allStmts) {
      if (dynamic_cast<ast::Class *>(stmt) == nullptr &&
          dynamic_cast<ast::Enum *>(stmt) == nullptr &&
          dynamic_cast<ast::Transform *>(stmt) == nullptr)
        continue;

      bool genericTemplate = false;
      if (auto cls = dynamic_cast<ast::Class *>(stmt)) {
        genericTemplate = !cls->genericTypes.empty();
        if (!genericTemplate) {
          auto existing = generator.typeList()[moduleid::qualifiedClassName(
              cls->moduleId, cls->ident.ident)];
          auto existingClass = existing == nullptr
                                   ? nullptr
                                   : dynamic_cast<gen::Class *>(*existing);
          if (existingClass != nullptr && !existingClass->declarationOnly)
            continue;
        }
        cls->templateModuleRoot = templateRoot;
        cls->templateModuleCwd = cwd;
        if (cls->templateModuleFile.empty())
          cls->templateModuleFile = sourceFile;
        if (cls->templateModuleSource.empty())
          cls->templateModuleSource = sourceText;
        cls->templateNamespaceMap = nsMap;
      }
      // Classes and enums are deduplicated by qualified identity: two
      // modules in different directories can share a file stem, so the
      // legacy stem key would conflate them. The stem key is still
      // recorded alongside for compatibility.
      std::string qualifiedKey;
      if (auto clsKey = dynamic_cast<ast::Class *>(stmt))
        qualifiedKey = moduleid::qualifiedClassName(clsKey->moduleId,
                                                    clsKey->ident.ident);
      else if (auto enmKey = dynamic_cast<ast::Enum *>(stmt))
        qualifiedKey =
            moduleid::qualifiedClassName(enmKey->moduleId, enmKey->Ident);
      const std::string dedupeKey =
          qualifiedKey.empty() ? id + "::" + ident : qualifiedKey;
      if (generator.includedClasses().contains(dedupeKey) && !genericTemplate)
        continue;
      generator.includedClasses().insert(dedupeKey, nullptr);
      generator.includedClasses().insert(id + "::" + ident, nullptr);
      stmt->namespaceSwap(nsMap);
      output << generator.GenSTMT(stmt);
    }
  }
  return output;
}
Import::Import(links::LinkedList<lex::Token *> &tokens, parse::Parser &parser) {
  this->logicalLine = lex::tokenLine(tokens.peek());
  std::vector<std::string> classImports;
  while (true) {
    auto sym = dynamic_cast<lex::OpSym *>(tokens.peek());
    if (sym != nullptr && sym->Sym == '{') {
      this->hasFunctions = true;
      do {
        tokens.pop();
        auto importObj = dynamic_cast<lex::LObj *>(tokens.pop());
        if (importObj != nullptr) {
          this->imports.push_back(importObj->meta);
        } else {
          throw err::Exception(
              "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
              " Expected Ident");
        }
      } while (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr &&
               dynamic_cast<lex::OpSym *>(tokens.peek())->Sym == ',');
      if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr &&
          dynamic_cast<lex::OpSym *>(tokens.peek())->Sym == '}') {
        tokens.pop();
      } else {
        throw err::Exception(
            "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
            " Expected }");
      }
    } else if (sym != nullptr && sym->Sym == '*') {
      this->hasFunctions = true;
      tokens.pop();
      this->imports.push_back("*");
    } else {
      auto nt = dynamic_cast<lex::LObj *>(tokens.peek());
      if (nt != nullptr) {
        this->hasClasses = true;
        this->imports.push_back(nt->meta);
        classImports.push_back(nt->meta);
        tokens.pop();
      } else {
        break;
      }
    }

    if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr &&
        dynamic_cast<lex::OpSym *>(tokens.peek())->Sym == ',') {
      tokens.pop();
      continue;
    }
    break;
  }

  // check from from keyword
  lex::LObj *from = dynamic_cast<lex::LObj *>(tokens.pop());
  if (from == nullptr || from->meta != "from") {
    throw err::Exception(
        "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
        " Expected from");
  };

  ast::StringLiteral *str =
      dynamic_cast<ast::StringLiteral *>(parser.parseExpr(tokens));
  if (str != nullptr) {
    this->path = str->val;
  } else {
    throw err::Exception(
        "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
        " Expected StringLiteral");
  }

  // check for under keyword
  bool hasUnder = false;
  auto under = dynamic_cast<lex::LObj *>(tokens.peek());
  if (under != nullptr) {
    if (under->meta == "under") {
      tokens.pop();
      auto ident = dynamic_cast<lex::LObj *>(tokens.peek());
      if (ident != nullptr) {
        this->nameSpace = ident->meta;
        hasUnder = true;
        tokens.pop();
      } else {
        throw err::Exception(
            "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
            " Expected Ident");
      }
    }
  } else {
    std::string id = this->path.substr(this->path.find_last_of('/') + 1,
                                       this->path.find_last_of('.'));
    this->nameSpace = id;
  }

  // Register the imported classes under their qualified identities.
  // Without `under` they are visible by their bare name; with it, as
  // "alias.Name" in this file. The alias is a per-file resolution
  // device only -- it never becomes part of the class's identity.
  // Exception: when the alias IS the class's own name (`import string
  // from "String" under string;` in std-cmp), the namespace and the
  // class share a name, so the bare name stays bound as well -- that
  // is how the existing stdlib writes it.
  if (!classImports.empty()) {
    const auto targetFile =
        moduleid::resolveImportFile(this->path, parser.fileDir());
    const std::string targetModule = moduleid::moduleIdForFile(targetFile);
    for (const auto &name : classImports) {
      const std::string qualified =
          moduleid::qualifiedClassName(targetModule, name);
      const std::string writtenKey =
          hasUnder ? this->nameSpace + "." + name : name;
      auto t = ast::Type();
      t.size = asmc::QWord;
      t.typeName = qualified;
      t.keyName = writtenKey;
      t.opType = asmc::Hard;
      parser.getTypeList() << t;
      parser.addClassBinding(writtenKey, name, qualified, targetModule);
      if (hasUnder && this->nameSpace == name) {
        auto bare = ast::Type();
        bare.size = asmc::QWord;
        bare.typeName = qualified;
        bare.keyName = name;
        bare.opType = asmc::Hard;
        parser.getTypeList() << bare;
        parser.addClassBinding(name, name, qualified, targetModule);
      }
    }
  }
}

gen::GenerationResult const Import::generate(gen::CodeGenerator &generator) {
  auto OutputFile = asmc::File();
  std::filesystem::path importPath = this->path;
  if (importPath.is_relative()) {
    if (!this->path.empty() && this->path[0] == '.') {
      importPath = generator.cwd() / importPath;
    } else {
      importPath = gen::utils::getLibPath("src") / importPath;
    }
  }
  if (importPath.extension() != ".af")
    importPath += ".af";
  importPath = std::filesystem::absolute(importPath).lexically_normal();
  this->path = importPath.string();
  this->cwd = importPath.parent_path().string();

  std::string id = importStemForPath(this->path);
  ast::Statement *added;
  std::ifstream file(this->path);
  if (!file.is_open()) {
    this->path = this->path.substr(0, this->path.find_last_of(".")) + "/mod.af";
    file.open(this->path);
    if (!file.is_open()) {
      generator.alert("File " + this->path + " not found");
      return {OutputFile, std::nullopt};
    }
    this->cwd = std::filesystem::path(this->path).parent_path().string();
  }

  if (generator.activeImports().find(this->path) !=
      generator.activeImports().end()) {
    if (generator.includedMemo().contains(this->path))
      registerClassShells(generator.includedMemo().get(this->path), generator);
    return {OutputFile, std::nullopt};
  }
  ActiveImportGuard activeGuard(generator, this->path);
  CwdGuard cwdGuard(generator);
  generator.cwd() = std::filesystem::path(this->path).parent_path();

  if (generator.includedMemo().contains(this->path)) {
    added = ast::deepCopy(generator.includedMemo().get(this->path));
  } else {

    std::string text = std::string((std::istreambuf_iterator<char>(file)),
                                   std::istreambuf_iterator<char>());
    lex::Lexer l = lex::Lexer();
    PreProcessor pp = PreProcessor();

    auto tokens = l.Scan(pp.PreProcess(text, gen::utils::getLibPath("head"),
                                       generator.cwd().string()));
    tokens.invert();
    // parse the file
    parse::Parser p = parse::Parser();
    p.setModuleInfo(moduleid::moduleIdForFile(this->path),
                    std::filesystem::path(this->path)
                        .parent_path()
                        .lexically_normal()
                        .string());
    try {
      ast::Statement *statement = p.parseStmt(tokens);
      auto Lowerer = parse::lower::Lowerer(statement);
      added = Lowerer.result();
      p.resolveFileTypes(added);
    } catch (err::Exception &e) {
      int line = error::extractLine(e.errorMsg);
      error::report(this->path, line, e.errorMsg, text);
      throw e;
    }
    stampImportedGeneratedSources(added, this->path, text);
    generator.includedMemo().insert(this->path, added);
  }
  {
    NamespaceTableGuard namespaceGuard(generator);
    predeclareImportTypes(added, generator);
    OutputFile << generator.ImportsOnly(added, true);
    std::unordered_map<std::string, std::string> nsMap;
    collectImportNamespaces(added, nsMap);
    ast::Statement *templateRoot =
        containsGenericClass(added) ? ast::deepCopy(added) : nullptr;
    bool importsClass = false;
    for (const auto &ident : this->imports) {
      for (auto *stmt : gen::utils::extractAll(ident, added, id)) {
        if (dynamic_cast<ast::Class *>(stmt) != nullptr) {
          importsClass = true;
          break;
        }
      }
      if (importsClass)
        break;
    }

    // An imported class can expose module-local concrete classes through its
    // contract or field layout.  Predeclaration is enough to parse those
    // references, but generic instantiation (for example vector<Helper>)
    // needs the complete element layout.  Materialize the module's type
    // definitions before generating a requested class, just as function
    // imports and the class-preload path already do.  Transform-only imports
    // remain lazy so unrelated classes cannot make them fail.
    if (this->hasFunctions || importsClass)
      OutputFile << emitTypeShells(added, generator, id, this->cwd, nsMap,
                                   templateRoot, this->path, "");
    for (std::string ident : this->imports) {
      if (ident == "*") {
        auto seq = dynamic_cast<ast::Sequence *>(added);
        if (seq != nullptr) {
          auto allStmts = gen::utils::extractAllFunctions(added, id);
          std::unordered_map<std::string, std::string> functionNsMap;
          collectFunctionNamesImpl(added, functionNsMap);
          for (const auto &[name, _] : functionNsMap) {
            nsMap[name] = id;
          }
          allStmts->namespaceSwap(nsMap);
          OutputFile << generator.GenSTMT(allStmts);
        }
        continue;
      }
      auto allStmts = gen::utils::extractAll(ident, added, id);
      if (allStmts.size() <= 0) {
        generator.alert("Identifier " + ident + " not found to import");
      };

      const std::string includedKey = id + "::" + ident;
      const bool importSetAlreadyIncluded =
          generator.includedClasses().contains(includedKey);
      bool importedFunction = false;
      for (auto stmt : allStmts) {
        bool genericTemplate = false;
        if (auto cls = dynamic_cast<ast::Class *>(stmt)) {
          genericTemplate = !cls->genericTypes.empty();
          if (!genericTemplate) {
            auto existing = generator.typeList()[moduleid::qualifiedClassName(
                cls->moduleId, cls->ident.ident)];
            auto existingClass = existing == nullptr
                                     ? nullptr
                                     : dynamic_cast<gen::Class *>(*existing);
            if (existingClass != nullptr && !existingClass->declarationOnly)
              continue;
          }
          cls->templateModuleRoot = templateRoot;
          cls->templateModuleCwd = this->cwd;
          cls->templateModuleFile = cls->templateModuleFile.empty()
                                        ? this->path
                                        : cls->templateModuleFile;
          cls->templateNamespaceMap = nsMap;
        }
        const bool functionImport =
            dynamic_cast<ast::Function *>(stmt) != nullptr;
        // Classes and enums dedupe by qualified identity, not the
        // file-stem key: same-stem modules in different directories
        // (alpha/thing, beta/thing) must each generate.
        std::string qualifiedKey;
        if (auto clsKey = dynamic_cast<ast::Class *>(stmt))
          qualifiedKey = moduleid::qualifiedClassName(clsKey->moduleId,
                                                      clsKey->ident.ident);
        else if (auto enmKey = dynamic_cast<ast::Enum *>(stmt))
          qualifiedKey =
              moduleid::qualifiedClassName(enmKey->moduleId, enmKey->Ident);
        const bool alreadyIncluded =
            qualifiedKey.empty()
                ? importSetAlreadyIncluded
                : generator.includedClasses().contains(qualifiedKey);
        if (functionImport && importSetAlreadyIncluded)
          continue;
        if (!functionImport && alreadyIncluded && !genericTemplate)
          continue;
        if (functionImport)
          importedFunction = true;
        else {
          generator.includedClasses().insert(includedKey, nullptr);
          if (!qualifiedKey.empty())
            generator.includedClasses().insert(qualifiedKey, nullptr);
        }
        if (!genericTemplate)
          stmt->namespaceSwap(nsMap);
        OutputFile << generator.GenSTMT(stmt);
      }
      if (importedFunction)
        generator.includedClasses().insert(includedKey, nullptr);
    }
  }
  if (this->hasFunctions)
    generator.nameSpaceTable().insert(this->nameSpace, id);
  return {OutputFile, std::nullopt};
}

gen::GenerationResult const
Import::generateClasses(gen::CodeGenerator &generator) {
  auto OutputFile = asmc::File();
  std::filesystem::path importPath = this->path;
  if (importPath.is_relative()) {
    if (!this->path.empty() && this->path[0] == '.') {
      importPath = generator.cwd() / importPath;
    } else {
      importPath = gen::utils::getLibPath("src") / importPath;
    }
  }
  if (importPath.extension() != ".af")
    importPath += ".af";
  importPath = std::filesystem::absolute(importPath).lexically_normal();
  this->path = importPath.string();
  this->cwd = importPath.parent_path().string();

  std::string id = importStemForPath(this->path);
  ast::Statement *added;
  std::ifstream file(this->path);
  if (!file.is_open()) {
    this->path = this->path.substr(0, this->path.find_last_of(".")) + "/mod.af";
    file.open(this->path);
    if (!file.is_open()) {
      generator.alert("File " + this->path + " not found");
      return {OutputFile, std::nullopt};
    }
    this->cwd = std::filesystem::path(this->path).parent_path().string();
  }

  if (generator.completedClassImports().count(this->path) != 0)
    return {OutputFile, std::nullopt};

  if (generator.activeImports().find(this->path) !=
      generator.activeImports().end()) {
    if (generator.includedMemo().contains(this->path))
      registerClassShells(generator.includedMemo().get(this->path), generator);
    return {OutputFile, std::nullopt};
  }
  ActiveImportGuard activeGuard(generator, this->path);
  CwdGuard cwdGuard(generator);
  generator.cwd() = std::filesystem::path(this->path).parent_path();

  if (generator.includedMemo().contains(this->path)) {
    added = ast::deepCopy(generator.includedMemo().get(this->path));
  } else {

    std::string text = std::string((std::istreambuf_iterator<char>(file)),
                                   std::istreambuf_iterator<char>());
    lex::Lexer l = lex::Lexer();
    PreProcessor pp = PreProcessor();

    auto tokens = l.Scan(pp.PreProcess(text, gen::utils::getLibPath("head"),
                                       generator.cwd().string()));
    tokens.invert();
    parse::Parser p = parse::Parser();
    p.setModuleInfo(moduleid::moduleIdForFile(this->path),
                    std::filesystem::path(this->path)
                        .parent_path()
                        .lexically_normal()
                        .string());
    if (this->path.find("./") != std::string::npos)
      p.setMutability(generator.mutability());
    try {
      ast::Statement *statement = p.parseStmt(tokens);
      auto Lowerer = parse::lower::Lowerer(statement);
      added = Lowerer.result();
      p.resolveFileTypes(added);
    } catch (err::Exception &e) {
      int line = error::extractLine(e.errorMsg);
      error::report(this->path, line, e.errorMsg, text);
      throw e;
    }
    stampImportedGeneratedSources(added, this->path, text);
    generator.includedMemo().insert(this->path, added);
  }
  predeclareImportTypes(added, generator);
  OutputFile << generator.ImportsOnly(added, false);

  std::unordered_map<std::string, std::string> nsMap;
  collectImportNamespaces(added, nsMap);
  ast::Statement *templateRoot =
      containsGenericClass(added) ? ast::deepCopy(added) : nullptr;
  OutputFile << emitTypeShells(added, generator, id, this->cwd, nsMap,
                               templateRoot, this->path, "");

  for (std::string ident : this->imports) {
    ast::Statement *statement = gen::utils::extract(ident, added, id);
    if (statement == nullptr)
      continue;
    if (dynamic_cast<ast::Class *>(statement) == nullptr &&
        dynamic_cast<ast::Enum *>(statement) == nullptr &&
        dynamic_cast<ast::Transform *>(statement) == nullptr)
      continue;
    bool genericTemplate = false;
    if (auto cls = dynamic_cast<ast::Class *>(statement)) {
      genericTemplate = !cls->genericTypes.empty();
      if (!genericTemplate) {
        auto existing = generator.typeList()[moduleid::qualifiedClassName(
            cls->moduleId, cls->ident.ident)];
        auto existingClass = existing == nullptr
                                 ? nullptr
                                 : dynamic_cast<gen::Class *>(*existing);
        if (existingClass != nullptr && !existingClass->declarationOnly)
          continue;
      }
      cls->templateModuleRoot = templateRoot;
      cls->templateModuleCwd = this->cwd;
      cls->templateModuleFile = cls->templateModuleFile.empty()
                                    ? this->path
                                    : cls->templateModuleFile;
      cls->templateNamespaceMap = nsMap;
    }
    // See emitTypeShells: dedupe classes/enums by qualified identity,
    // not the file-stem key, and record both keys.
    std::string qualifiedKey;
    if (auto clsKey = dynamic_cast<ast::Class *>(statement))
      qualifiedKey = moduleid::qualifiedClassName(clsKey->moduleId,
                                                  clsKey->ident.ident);
    else if (auto enmKey = dynamic_cast<ast::Enum *>(statement))
      qualifiedKey =
          moduleid::qualifiedClassName(enmKey->moduleId, enmKey->Ident);
    const std::string dedupeKey =
        qualifiedKey.empty() ? id + "::" + ident : qualifiedKey;
    if (generator.includedClasses().contains(dedupeKey) && !genericTemplate)
      continue;
    generator.includedClasses().insert(dedupeKey, nullptr);
    generator.includedClasses().insert(id + "::" + ident, nullptr);
    if (!genericTemplate)
      statement->namespaceSwap(nsMap);
    OutputFile << generator.GenSTMT(statement);
  }

  generator.completedClassImports().insert(this->path);
  return {OutputFile, std::nullopt};
}
} // namespace ast
