#include "CodeGenerator/CodeGenerator.hpp"
#include "CodeGenerator/Scope/ScopeManager.hpp"
#include "CodeGenerator/Utils.hpp"
#include "ModuleId.hpp"
#include "Parser/AST/Statements/Class.hpp"
#include "Parser/AST/Statements/Union.hpp"

#include <algorithm>
#include <cctype>

using namespace gen::utils;

namespace gen {
namespace {

std::string joinTypes(const std::vector<std::string> &types) {
  std::string result;
  for (size_t i = 0; i < types.size(); ++i) {
    if (i > 0)
      result += ", ";
    result += types[i];
  }
  return result;
}

std::string lifecycleEmissionKey(std::string label) {
  label.erase(std::remove_if(label.begin(), label.end(),
                             [](unsigned char c) { return std::isspace(c); }),
              label.end());
  return label;
}

// The first line of a template body: the smallest positive logical
// line among its direct members. Used as a frame's fallback line for
// alerts raised before any statement line is current (class layout).
int firstBodyLine(ast::Statement *stmt) {
  if (stmt == nullptr)
    return 0;
  if (auto *seq = dynamic_cast<ast::Sequence *>(stmt)) {
    const int a = firstBodyLine(seq->Statement1);
    const int b = firstBodyLine(seq->Statement2);
    if (a <= 0)
      return b;
    if (b <= 0)
      return a;
    return std::min(a, b);
  }
  return stmt->logicalLine;
}

CodeGenerator::InstantiationFrame makeInstantiationFrame(
    CodeGenerator &generator, const std::string &templateFile,
    const std::string &templateSource, const std::string &baseName,
    const std::vector<std::string> &types,
    const std::unordered_map<std::string, std::string> &genericMap,
    int definitionLine) {
  CodeGenerator::InstantiationFrame frame;
  frame.description = describeInstantiation(baseName, types);
  frame.definitionFile = templateFile;
  frame.definitionSource = templateSource;
  frame.genericMap = genericMap;
  frame.definitionLine = definitionLine;
  std::tie(frame.siteFile, frame.siteLine, frame.siteSource) =
      generator.instantiationSite();
  return frame;
}

void emitGenericLifecycleMethod(CodeGenerator &generator, Class *cls,
                                const std::string &methodName,
                                asmc::File &output) {
  (void)output;
  if (cls == nullptr)
    return;
  // Type/overload probes intentionally suppress concrete method bodies. Do
  // not memoize a lifecycle method from such a pass: no label was emitted and
  // a later real call must still be able to generate it.
  if (generator.suppressLazyMethodEmission())
    return;
  ast::Function *method = nullptr;
  for (auto &candidate : cls->nameTable) {
    if (candidate.ident.ident == methodName && candidate.statement != nullptr) {
      method = &candidate;
      if (candidate.hidden)
        break;
    }
  }
  if (method == nullptr)
    return;

  const auto emissionKey =
      lifecycleEmissionKey("pub_" + cls->Ident + "_" + methodName);
  if (!generator.generatedLazyConcreteMethodNames()
           .insert(emissionKey)
           .second) {
    return;
  }

  auto *body = new ast::Function(*method, false);
  body->hidden = false;
  body->locked = false;
  body->scopeName = cls->Ident;
  body->globalLocked = false;

  auto *savedScope = generator.scope();
  const auto savedReturnType = generator.returnType();
  const auto savedCwd = generator.cwd();
  const auto savedNameSpaceTable = generator.nameSpaceTable();
  generator.scope() = cls;
  if (cls->templateModuleRoot != nullptr) {
    if (!cls->templateModuleCwd.empty())
      generator.cwd() = cls->templateModuleCwd;
    for (const auto &[alias, target] : cls->templateNamespaceMap)
      generator.nameSpaceTable().insert(alias, target);
    generator.deferredMethods()
        << generator.ImportsOnly(cls->templateModuleRoot, true);
  }
  generator.generatedFunctionNames().erase(emissionKey);
  const auto savedEmittingLazy = generator.emittingLazyConcreteMethod();
  generator.emittingLazyConcreteMethod() = true;
  InstantiationScope instantiationScope(
      generator,
      generator.makeClassInstantiationFrame(cls, method->logicalLine));
  auto bodyFile = generator.GenSTMT(body);
  generator.emittingLazyConcreteMethod() = savedEmittingLazy;
  if (bodyFile.text.count == 0 && !bodyFile.hasLambda)
    generator.generatedLazyConcreteMethodNames().erase(emissionKey);
  generator.deferredMethods() << bodyFile;
  generator.nameSpaceTable() = savedNameSpaceTable;
  generator.cwd() = savedCwd;
  generator.returnType() = savedReturnType;
  generator.scope() = savedScope;
}

void registerModuleGenericTemplates(
    ast::Statement *stmt, ast::Statement *moduleRoot, CodeGenerator &generator,
    const std::string &moduleCwd,
    const std::unordered_map<std::string, std::string> &moduleNamespaceMap,
    asmc::File &output) {
  if (stmt == nullptr)
    return;
  if (auto seq = dynamic_cast<ast::Sequence *>(stmt)) {
    registerModuleGenericTemplates(seq->Statement1, moduleRoot, generator,
                                   moduleCwd, moduleNamespaceMap, output);
    registerModuleGenericTemplates(seq->Statement2, moduleRoot, generator,
                                   moduleCwd, moduleNamespaceMap, output);
    return;
  }

  auto cls = dynamic_cast<ast::Class *>(stmt);
  if (cls == nullptr || cls->genericTypes.empty())
    return;

  auto existing = generator.genericTypes().find(
      moduleid::qualifiedClassName(cls->moduleId, cls->ident.ident));
  if (existing != generator.genericTypes().end() &&
      existing->second != nullptr &&
      existing->second->templateModuleRoot != nullptr)
    return;

  auto *copy = dynamic_cast<ast::Class *>(ast::deepCopy(cls));
  if (copy == nullptr)
    return;
  copy->templateModuleRoot = moduleRoot;
  copy->templateModuleCwd = moduleCwd;
  copy->templateNamespaceMap = moduleNamespaceMap;
  output << generator.GenSTMT(copy);
}

} // namespace

void CodeGenerator::ensureGenericLifecycleMethod(Class *cls,
                                                 asmc::File &output) {
  if (cls == nullptr || cls->Ident.find('<') == std::string::npos)
    return;
  ensureGenericMethod(cls, cls->uniqueType ? "del" : "endScope", output);
}

void CodeGenerator::ensureGenericMethod(Class *cls,
                                        const std::string &methodName,
                                        asmc::File &output) {
  if (cls == nullptr || cls->Ident.find('<') == std::string::npos)
    return;
  emitGenericLifecycleMethod(*this, cls, methodName, output);
}

CodeGenerator::InstantiationFrame
CodeGenerator::makeClassInstantiationFrame(Class *cls, int definitionLine) {
  InstantiationFrame frame;
  if (cls == nullptr)
    return frame;
  frame.definitionFile = cls->templateModuleFile.empty()
                             ? this->diagnosticFile()
                             : cls->templateModuleFile;
  frame.definitionSource = cls->templateModuleSource.empty()
                               ? this->source()
                               : cls->templateModuleSource;
  auto parsed = gen::utils::parseGenericName(cls->Ident, *this);
  const std::string baseName = std::get<0>(parsed);
  const std::vector<std::string> types = std::get<1>(parsed);
  frame.description = describeInstantiation(baseName, types);
  auto generic = genericTypes().find(baseName);
  if (generic != genericTypes().end() && generic->second != nullptr) {
    const auto &params = generic->second->genericTypes;
    for (size_t i = 0; i < params.size() && i < types.size(); ++i)
      frame.genericMap[params[i]] = types[i];
  }
  frame.genericMap["Self"] = cls->Ident;
  frame.definitionLine = definitionLine;
  std::tie(frame.siteFile, frame.siteLine, frame.siteSource) =
      this->instantiationSite();
  return frame;
}

Type **CodeGenerator::instantiateGenericClass(
    ast::Class *cls, const std::vector<std::string> &types,
    std::string &newName, asmc::File &OutputFile) {
  std::unordered_map<std::string, std::string> genericMap;
  // The instantiation's identity is qualified by the DEFINING module,
  // with its type arguments spelled by their qualified names, so
  // vector<modA.Foo> and vector<modB.Foo> are distinct classes.
  std::string bareName = cls->ident.ident + "<";
  newName = moduleid::qualifiedClassName(cls->moduleId, cls->ident.ident) + "<";
  if (types.size() != cls->genericTypes.size())
    alert("Generic class " + cls->ident.ident + " requires " +
              std::to_string(cls->genericTypes.size()) +
              " template types, but got " + std::to_string(types.size()),
          true, __FILE__, __LINE__);
  for (size_t i = 0; i < types.size(); i++) {
    newName += types[i];
    bareName += types[i];
    if (i < types.size() - 1) {
      newName += ",";
      bareName += ",";
    }
    genericMap[cls->genericTypes[i]] = types[i];
  }
  newName += ">";
  bareName += ">";
  genericMap["Self"] = newName;

  // Most requests resolve an existing specialization. Avoid retaining a copy
  // of its entire template AST in the compilation arena for each lookup.
  if (auto result = typeList()[newName]) {
    auto *concrete = dynamic_cast<Class *>(*result);
    InstantiationScope instantiationScope(
        *this, makeClassInstantiationFrame(concrete, cls->logicalLine));
    ensureGenericLifecycleMethod(concrete, OutputFile);
    return result;
  }
  auto classStatement = dynamic_cast<ast::Class *>(ast::deepCopy(cls));

  ast::SourceLocation location;
  const std::string templateFile = cls->templateModuleFile.empty()
                                       ? this->diagnosticFile()
                                       : cls->templateModuleFile;
  const std::string templateSource = cls->templateModuleSource.empty()
                                         ? this->source()
                                         : cls->templateModuleSource;
  location.file = templateFile;
  location.source = templateSource;
  location.generatedFromFile = this->diagnosticFile();
  location.generatedFromSource = this->source();
  location.generatedFromLine = this->logicalLine();
  location.description = describeInstantiation(cls->ident.ident, types);

  classStatement->replaceTypes(genericMap);
  // The AST copy keeps the unqualified spelling; Class::generate
  // qualifies it with the template's module exactly once.
  classStatement->ident.ident = bareName;
  classStatement->sourceLocation = location;
  classStatement->genericTypes.clear();
  classStatement->hidden =
      true; // we hid the class so all of its functions are private
  if (OutputFile.lambdas == nullptr)
    OutputFile.lambdas = new asmc::File;
  OutputFile.hasLambda = true;
  scope::ScopeManager::getInstance()->pushIsolated();
  auto outerIncludedMemo = this->includedMemo();
  auto outerIncludedClasses = this->includedClasses();
  auto outerActiveImports = this->activeImports();
  this->pushEnv();
  this->includedMemo() = outerIncludedMemo;
  this->includedClasses() = outerIncludedClasses;
  this->activeImports() = outerActiveImports;
  auto savedCwd = this->cwd();
  auto savedNameSpaceTable = this->nameSpaceTable();
  if (cls->templateModuleRoot != nullptr) {
    if (!cls->templateModuleCwd.empty())
      this->cwd() = cls->templateModuleCwd;
    for (const auto &[alias, target] : cls->templateNamespaceMap)
      this->nameSpaceTable().insert(alias, target);
    OutputFile.lambdas->operator<<(
        this->ImportsOnly(cls->templateModuleRoot, true));
    registerModuleGenericTemplates(
        cls->templateModuleRoot, cls->templateModuleRoot, *this,
        cls->templateModuleCwd, cls->templateNamespaceMap, *OutputFile.lambdas);
  }
  const int definitionLine = classStatement->logicalLine > 0
                                 ? classStatement->logicalLine
                                 : firstBodyLine(classStatement->statement);
  InstantiationScope instantiationScope(
      *this, makeInstantiationFrame(*this, templateFile, templateSource,
                                    cls->ident.ident, types, genericMap,
                                    definitionLine));
  OutputFile.lambdas->operator<<(this->GenSTMT(classStatement));
  auto result = typeList()[newName];
  auto *concreteClass =
      result == nullptr ? nullptr : dynamic_cast<Class *>(*result);
  if (concreteClass != nullptr) {
    ensureGenericLifecycleMethod(concreteClass, *OutputFile.lambdas);
  }
  this->nameSpaceTable() = savedNameSpaceTable;
  this->cwd() = savedCwd;
  this->popEnv();
  scope::ScopeManager::getInstance()->popIsolated();
  return result;
}

std::tuple<std::string, Symbol, bool, asmc::File, Symbol *>
CodeGenerator::resolveSymbol(std::string ident,
                             links::LinkedList<std::string> modList,
                             asmc::File &OutputFile,
                             links::LinkedList<ast::Expr *> indicies,
                             bool internal) {
  asmc::File pops;
  modList.invert();
  modList.reset();

  std::string nsp;
  bool global = false;
  bool owned = false;
  Symbol *sym = scope::ScopeManager::getInstance()->get(ident);
  bool readOnly = sym ? sym->readOnly : false;

  if (sym == nullptr) {
    sym = GlobalSymbolTable().search<std::string>(searchSymbol, ident);
    global = true;
    owned = true; // global symbols are corporatly owned
  }

  if (sym == nullptr && nameSpaceTable().contains(ident) &&
      (modList.count != 0 || (typeList()[ident] == nullptr &&
                              findTypeByBareName(ident) == nullptr))) {
    nsp = nameSpaceTable().get(ident) + ".";
    if (modList.count == 0)
      alert("NameSpace " + ident + " cannot be used as a variable", true,
            __FILE__, __LINE__);
    ident = nsp + modList.shift();

    global = false;
    owned = false;
    sym = scope::ScopeManager::getInstance()->get(ident);
    readOnly = sym ? sym->readOnly : false;
    if (sym == nullptr) {
      sym = GlobalSymbolTable().search<std::string>(searchSymbol, ident);
      global = true;
      owned = true;
    }
  }

  if (sym == nullptr)
    return std::make_tuple("", Symbol(), false, pops, nullptr);

  if (sym->owned) {
    owned = true;
  }
  std::string access = "";
  if (global)
    access = sym->symbol;
  else
    access = '-' + std::to_string(sym->byteMod) + "(%rbp)";
  ast::Type last = sym->type;
  Symbol *modSym = sym;
  bool accessedField = false;
  const int checkTo = (internal) ? 1 : 0;
  if (modList.trail() > checkTo) {
    asmc::Push *push = new asmc::Push;
    push->logicalLine = logicalLine();
    push->op = registers()["%r14"]->get(asmc::QWord);
    OutputFile.text << push;
    while (modList.trail() > checkTo) {
      accessedField = true;
      Type *type = *this->getType(last.typeName, OutputFile);
      std::string sto = modList.touch();
      if (scope() == type) {
        modSym = type->SymbolTable.search<std::string>(searchSymbol,
                                                       modList.shift());
      } else {
        modSym = type->publicSymbols.search<std::string>(searchSymbol,
                                                         modList.shift());
      };
      if (modSym == nullptr)
        alert("variable not found " + last.typeName + "." + sto, true, __FILE__,
              __LINE__);
      last = modSym->type;
      readOnly = readOnly || modSym->readOnly;
      int tbyte = modSym->byteMod;
      const int fieldSize =
          modSym->local ? (dynamic_cast<Class *>(
                               *this->getType(last.typeName, OutputFile))
                               ->instanceSize)
                        : (sizeToInt(last.size) * last.arraySize);
      const std::string offset = std::to_string(tbyte - fieldSize) + "(%r14)";
      asmc::Mov *mov = new asmc::Mov();
      mov->size = asmc::QWord;
      mov->to = registers()["%r14"]->get(asmc::QWord);
      mov->from = access;
      mov->logicalLine = logicalLine();
      OutputFile.text << mov;
      if (modSym->local) {
        auto *lea = new asmc::Lea();
        lea->from = offset;
        lea->to = registers()["%r14"]->get(asmc::QWord);
        lea->logicalLine = logicalLine();
        OutputFile.text << lea;
        access = lea->to;
      } else {
        access = offset;
      }
    }

    asmc::Pop *pop = new asmc::Pop;
    pop->op = registers()["%r14"]->get(asmc::QWord);
    pop->logicalLine = logicalLine();
    pops.text << pop;
  };

  modList.invert();
  modList.reset();

  indicies.reset();
  modSym->type.indices.reset();
  Symbol retSym = *modSym;
  if (auto resolvedType = typeList()[retSym.type.typeName]) {
    if (dynamic_cast<Enum *>(*resolvedType) != nullptr) {
      retSym.type.size = asmc::DWord;
      retSym.type.opType = asmc::Hard;
    }
  }
  if (readOnly)
    retSym.mutable_ = false;
  retSym.readOnly = readOnly || modSym->readOnly;

  if (indicies.trail() != 0) {
    this->canAssign(modSym->type, "adr",
                    "the given type {} is not subscriptable");

    if (modSym->type.indices.trail() != indicies.trail())
      alert("invalid index count", true, __FILE__, __LINE__);

    int multiplier = sizeToInt(modSym->type.typeHint->size);

    int count = 1;

    asmc::Mov *zero = new asmc::Mov();
    zero->from = "$0";
    zero->to = registers()["%r12"]->get(asmc::QWord);
    zero->logicalLine = logicalLine();
    zero->size = asmc::QWord;

    OutputFile.text << zero;

    while (indicies.trail() > 0) {
      ast::Expr *index = indicies.shift();
      Expr expr = this->GenExpr(index, OutputFile);
      asmc::Xor *xr = new asmc::Xor();
      xr->op1 = registers()["%r13"]->get(asmc::QWord);
      xr->op2 = registers()["%r13"]->get(asmc::QWord);
      xr->size = asmc::QWord;
      xr->logicalLine = logicalLine();
      OutputFile.text << xr;

      asmc::Mov *mov = new asmc::Mov();
      mov->size = asmc::DWord;
      mov->to = registers()["%r13"]->get(asmc::DWord);
      mov->from = expr.access;
      mov->logicalLine = logicalLine();
      OutputFile.text << mov;

      asmc::Mul *mul = new asmc::Mul();
      mul->op2 = registers()["%r13"]->get(asmc::QWord);
      mul->op1 = '$' + std::to_string(count);
      mul->logicalLine = logicalLine();
      OutputFile.text << mul;

      asmc::Add *add = new asmc::Add();
      add->op1 = registers()["%r13"]->get(asmc::QWord);
      add->op2 = registers()["%r12"]->get(asmc::QWord);
      add->size = asmc::QWord;
      add->logicalLine = logicalLine();

      OutputFile.text << add;
      count = modSym->type.indices.shift();
    };
    asmc::Mul *mul = new asmc::Mul();
    mul->op2 = registers()["%r12"]->get(asmc::QWord);
    mul->op1 = '$' + std::to_string(multiplier);
    mul->size = asmc::QWord;
    mul->logicalLine = logicalLine();

    OutputFile.text << mul;
    asmc::Mov *mov = new asmc::Mov();
    mov->size = asmc::QWord;
    // rdx may already hold the other operand of a surrounding expression.
    // r13 is index scratch and is no longer needed once the offset is formed.
    mov->to = registers()["%r13"]->get(asmc::QWord);
    mov->from = access;
    mov->logicalLine = logicalLine();
    OutputFile.text << mov;

    asmc::Add *add = new asmc::Add();
    add->op1 = registers()["%r13"]->get(asmc::QWord);
    add->op2 = registers()["%r12"]->get(asmc::QWord);
    add->size = asmc::QWord;
    add->logicalLine = logicalLine();

    OutputFile.text << add;

    access = '(' + registers()["%r12"]->get(asmc::QWord) + ')';
    retSym.type = *retSym.type.typeHint;
  };
  // An object owns its reference-valued fields, but observing a field does not
  // transfer that ownership to the expression. Primitive fields remain value
  // copies. Moving a field is handled explicitly by the buy (`$`) expression
  // from within the owning class.
  auto *resolvedFieldType = typeList()[retSym.type.typeName];
  const bool referenceValuedField =
      accessedField && resolvedFieldType != nullptr &&
      dynamic_cast<Class *>(*resolvedFieldType) != nullptr;
  retSym.owned = owned && !referenceValuedField;
  return std::make_tuple(access, retSym, true, pops, modSym);
}

} // namespace gen
