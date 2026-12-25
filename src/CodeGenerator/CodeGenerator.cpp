#include "CodeGenerator/CodeGenerator.hpp"

#include "ModuleId.hpp"

#include <execinfo.h>
#include <string>
#include <unistd.h>

#include <boost/uuid/random_generator.hpp>
#include <boost/uuid/uuid.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <optional>
#include <sstream>
#include <utility>

#include "CodeGenerator/Conversions.hpp"
#include "CodeGenerator/Expr.hpp"
#include "CodeGenerator/GenerationResult.hpp"
#include "CodeGenerator/Scope/ScopeManager.hpp"
#include "CodeGenerator/Types.hpp"
#include "CodeGenerator/Utils.hpp"
#include "ErrorReporter.hpp"
#include "Exceptions.hpp"
#include "Parser/AST.hpp"
#include "Parser/Parser.hpp"
#include "Scanner.hpp"

using namespace gen::utils;

namespace {
constexpr const char *F_POINTER_ARG_SEPARATOR = "__af_fp_arg__";

std::vector<std::string> splitFunctionPointerArgs(const std::string &args) {
  std::vector<std::string> result;
  size_t start = 0;
  const std::string separator = F_POINTER_ARG_SEPARATOR;

  while (start <= args.size()) {
    const size_t pos = args.find(separator, start);
    const size_t end = pos == std::string::npos ? args.size() : pos;
    if (end > start)
      result.push_back(args.substr(start, end - start));
    if (pos == std::string::npos)
      break;
    start = pos + separator.size();
  }

  return result;
}

ast::Type typeFromName(const std::string &typeName) {
  const auto primitive = parse::PRIMITIVE_TYPES.find(typeName);
  if (primitive != parse::PRIMITIVE_TYPES.end())
    return ast::Type(typeName, gen::utils::toSize(primitive->second));
  return ast::Type(typeName, asmc::QWord);
}

void ensureFunctionPointerTypeRegistered(gen::CodeGenerator &generator,
                                         const std::string &typeName) {
  if (!isEncodedFunctionPointerTypeName(typeName))
    return;

  if (generator.typeList()[typeName] == nullptr) {
    auto concreteType = new gen::Type();
    concreteType->Ident = typeName;
    concreteType->size = 8;
    concreteType->hidden = true;
    generator.typeList().push(concreteType);
  }

  if (generator.TypeList()[typeName] != nullptr)
    return;

  const size_t first = typeName.find('~');
  const size_t last = typeName.rfind('~');
  if (first == std::string::npos || last == std::string::npos || first == last)
    return;

  auto functionPointerType = ast::Type(typeName, asmc::QWord);
  functionPointerType.fPointerArgs.isFPointer = true;
  functionPointerType.fPointerArgs.returnType =
      new ast::Type(typeFromName(typeName.substr(0, first)));

  const std::string args = typeName.substr(first + 1, last - first - 1);
  for (const auto &arg : splitFunctionPointerArgs(args))
    functionPointerType.fPointerArgs.argTypes.push_back(typeFromName(arg));

  functionPointerType.fPointerArgs.requiredArgs =
      functionPointerType.fPointerArgs.argTypes.size();
  generator.TypeList().push(functionPointerType);
}

// The return type of an async function is synthesized as the string
// `task<T>` (Function::toExpr); no class template is ever registered
// under that name, so getType's generic-instantiation path can only
// fail on it. A task value is an opaque pointer-sized handle: register
// it as a hidden concrete type, the same treatment encoded function
// pointer names get above.
bool isTaskWrapperTypeName(const std::string &typeName) {
  return typeName.size() > 5 && typeName.rfind("task<", 0) == 0 &&
         typeName.back() == '>';
}

void ensureTaskWrapperTypeRegistered(gen::CodeGenerator &generator,
                                     const std::string &typeName) {
  if (generator.typeList()[typeName] == nullptr) {
    auto concreteType = new gen::Type();
    concreteType->Ident = typeName;
    concreteType->size = 8;
    concreteType->hidden = true;
    generator.typeList().push(concreteType);
  }

  if (generator.TypeList()[typeName] == nullptr)
    generator.TypeList().push(ast::Type(typeName, asmc::QWord));
}
} // namespace

struct gen::CodeGenerator::Impl {
  Impl(std::string moduleId, parse::Parser &parser, const std::string &source,
       const std::string &cwd, const std::string &diagnosticFile)
      : parser(parser), moduleId(std::move(moduleId)), source(source),
        diagnosticFile(diagnosticFile.empty() ? this->moduleId
                                              : diagnosticFile),
        cwd(cwd.empty() ? std::filesystem::current_path()
                        : std::filesystem::path(cwd)) {
    registers << asmc::Register("rax", "eax", "ax", "al");
    registers << asmc::Register("rcx", "ecx", "cx", "cl");
    registers << asmc::Register("rdx", "edx", "dx", "dl");
    registers << asmc::Register("rbx", "ebx", "bx", "bl");
    registers << asmc::Register("rsi", "esi", "si", "sil");
    registers << asmc::Register("rdi", "edi", "di", "dil");
    registers << asmc::Register("rsp", "esp", "sp", "spl");
    registers << asmc::Register("rbp", "ebp", "bp", "bpl");
    registers << asmc::Register("r8", "r8d", "r8w", "r8b");
    registers << asmc::Register("r9", "r9d", "r9w", "r9b");
    registers << asmc::Register("r11", "r11d", "r11w", "r11b");
    registers << asmc::Register("r12", "r12d", "r12w", "r12b");
    registers << asmc::Register("r13", "r13d", "r13w", "r13b");
    registers << asmc::Register("r14", "r14d", "r14w", "r14b");
    registers << asmc::Register("r15", "r15d", "r15w", "r15b");
    registers << asmc::Register("xmm0", "xmm0", "xmm0", "xmm0");
    registers << asmc::Register("xmm1", "xmm1", "xmm1", "xmm1");
    registers << asmc::Register("xmm2", "xmm2", "xmm2", "xmm2");
    registers << asmc::Register("xmm3", "xmm3", "xmm3", "xmm3");
    registers.foo = asmc::Register::compare;
    nameTable.foo = compareFunc;
    genericFunctions.foo = compareFunc;
    includedMemo = HashMap<ast::Statement *>();
    nameSpaceTable = HashMap<std::string>();
    activeImports = std::set<std::string>();
    typeList.foo = gen::Type::compare;
    TypeList.foo = ast::Type::compare;
    auto nullType = new ast::Type("NULLTYPE", asmc::QWord);
    TypeList.push(*nullType);
    intArgs = {asmc::Register("rdi", "edi", "di", "dil"),
               asmc::Register("rsi", "esi", "si", "sil"),
               asmc::Register("rdx", "edx", "dx", "dl"),
               asmc::Register("rcx", "ecx", "cx", "cl"),
               asmc::Register("r8", "r8d", "r8w", "r8b"),
               asmc::Register("r9", "r9d", "r9w", "r9b")};
  }

  parse::Parser &parser;
  gen::Class *scope = nullptr;
  ast::Match *matchScope = nullptr;
  ast::Type returnType;
  int scopePop = 0;
  int mutability = 0;
  int labelCount = 0;
  int intArgsCounter = 0;
  int selectReg = 0;
  bool globalScope = true;
  bool inFunction = false;
  bool returnFlag = false;
  bool errorFlag = false;
  bool suppressLazyMethodEmission = false;
  bool suppressOwnershipEffects = false;
  bool emittingLazyConcreteMethod = false;
  HashMap<ast::Statement *> includedMemo;
  HashMap<ast::Statement *> includedClasses;
  HashMap<std::string> nameSpaceTable;
  std::set<std::string> activeImports;
  std::set<std::string> completedClassImports;
  std::unordered_map<std::string, std::string> genericTypeConversions;
  std::set<std::string> generatedFunctionNames;
  std::set<std::string> generatedLazyConcreteMethodNames;
  asmc::File deferredMethods;
  std::set<std::string> generatedClassNames;
  ast::Function *currentFunction = nullptr;
  std::string lambdaReturns;
  asmc::Size lambdaSize = asmc::AUTO;
  links::SLinkedList<gen::Type *, std::string> typeList;
  std::unordered_map<std::string, ast::Class *> genericTypes;
  links::SLinkedList<asmc::Register, std::string> registers;
  links::LinkedList<Symbol> SymbolTable;
  links::LinkedList<Symbol> GlobalSymbolTable;
  links::SLinkedList<ast::Function, std::string> nameTable;
  links::SLinkedList<ast::Function, std::string> genericFunctions;
  links::SLinkedList<ast::Type, std::string> TypeList;
  std::unordered_map<std::string, ast::Transform> transforms;
  std::vector<EnvState> envStack;
  std::array<asmc::Register, 6> intArgs;
  int logicalLine = 0;
  int tempCount = 0;
  std::string moduleId;
  std::string source;
  std::string diagnosticFile;
  InferredTypeCallback inferredTypeCallback;
  std::optional<ast::SourceLocation> currentSourceLocation;
  std::vector<std::optional<ast::SourceLocation>> sourceLocationStack;
  std::vector<InstantiationFrame> instantiationStack;
  std::filesystem::path cwd;
  links::LinkedList<std::string> breakContext;
  links::LinkedList<std::string> continueContext;
  struct StackCleanupFrame {
    bool functionRoot = false;
    scope::ScopeId scopeId = 0;
    int headOffset = 0;
    std::vector<StackCleanup> cleanups;
  };
  std::vector<StackCleanupFrame> stackCleanupFrames;
  std::vector<std::size_t> loopCleanupFrames;
  // Dead-destructor analysis state (isTriviallyDestructible): memoized
  // verdicts per type, plus the set of types currently being evaluated
  // so recursive types terminate (and resolve conservatively).
  std::unordered_map<const gen::Type *, bool> trivialDestructCache;
  std::set<const gen::Type *> trivialDestructActive;
};

bool gen::CodeGenerator::traceAlert = false;

void gen::CodeGenerator::enableAlertTrace(bool enable) { traceAlert = enable; }

void gen::CodeGenerator::pushInstantiationFrame(InstantiationFrame frame) {
  // A frame with neither a description nor a definition file carries
  // no provenance (e.g. a null class); pushing it would only shadow
  // the frames below it.
  if (frame.description.empty() && frame.definitionFile.empty())
    return;
  impl->instantiationStack.push_back(std::move(frame));
}

void gen::CodeGenerator::popInstantiationFrame() {
  if (!impl->instantiationStack.empty())
    impl->instantiationStack.pop_back();
}

const std::vector<gen::CodeGenerator::InstantiationFrame> &
gen::CodeGenerator::instantiationStack() const {
  return impl->instantiationStack;
}

std::tuple<std::string, int, std::string>
gen::CodeGenerator::instantiationSite() const {
  if (impl->currentSourceLocation.has_value())
    return {impl->currentSourceLocation->file, impl->logicalLine,
            impl->currentSourceLocation->source};
  if (!impl->instantiationStack.empty()) {
    const auto &frame = impl->instantiationStack.back();
    return {frame.definitionFile, impl->logicalLine, frame.definitionSource};
  }
  return {impl->diagnosticFile, impl->logicalLine, impl->source};
}

void gen::CodeGenerator::alert(std::string message, bool error,
                               const char *file, int line) {
  if (traceAlert && file) {
    std::cerr << "[CG alert] " << file << ":" << line << std::endl;
    void *array[10];
    int size = backtrace(array, 10);
    char **symbols = backtrace_symbols(array, size);
    for (int i = 0; i < size; ++i)
      std::cerr << symbols[i] << std::endl;
    free(symbols);
  }
  // When a template body is being generated, the truthful primary
  // location lives in the innermost instantiation frame: on the lazy
  // generation paths the generator's logical line already walks the
  // template's own lines, but the current location (if any) belongs to
  // the caller, so file and source must come from the frame. A current
  // location that already names the definition file (the eager class
  // path), or that carries some other provenance (a transform's), is
  // kept as the primary location; the frames still contribute their
  // notes below.
  const auto &frames = impl->instantiationStack;
  const auto &location = impl->currentSourceLocation;
  auto primaryLocation = [&]() -> std::tuple<std::string, int, std::string> {
    if (!frames.empty()) {
      const auto &frame = frames.back();
      int line = impl->logicalLine;
      if (line <= 0)
        line = frame.definitionLine;
      if (location.has_value() && location->file == frame.definitionFile)
        return {location->file, line, location->source};
      if (location.has_value() && location->file != impl->diagnosticFile)
        return {location->file, impl->logicalLine, location->source};
      return {frame.definitionFile, line, frame.definitionSource};
    }
    if (location.has_value())
      return {location->file, impl->logicalLine, location->source};
    return {impl->diagnosticFile, impl->logicalLine, impl->source};
  };
  if (error) {
    impl->errorFlag = true;
    std::string context;
    if (impl->scope != nullptr)
      context += "in class " + impl->scope->Ident + ": ";
    if (!impl->globalScope && impl->currentFunction != nullptr)
      context += "in function " + impl->currentFunction->ident.ident + ": ";
    if (!frames.empty()) {
      const auto &frame = frames.back();
      const auto [file, line, source] = primaryLocation();
      error::report(file, line, context + message, source);
      // The source as instantiated: the same window with the real
      // types filled in, so the reader sees the code the compiler was
      // actually generating.
      if (!frame.genericMap.empty() && line > 0 &&
          file == frame.definitionFile) {
        if (!error::diagnosticHandler)
          std::cout << "instantiated as " << frame.description << ":\n";
        error::report(frame.definitionFile, line, "instantiated source",
                      gen::utils::substituteTemplateTypes(
                          frame.definitionSource, frame.genericMap));
      }
      // The instantiation chain, innermost first.
      constexpr size_t maxChainFrames = 8;
      size_t shown = 0;
      for (auto it = frames.rbegin();
           it != frames.rend() && shown < maxChainFrames; ++it, ++shown) {
        if (!error::diagnosticHandler)
          std::cout << "generated from " << it->description << ":\n";
        error::report(it->siteFile, it->siteLine, "generation site",
                      it->siteSource);
      }
      if (frames.size() > shown && !error::diagnosticHandler)
        std::cout << "  ... and " << (frames.size() - shown)
                  << " more instantiation(s)\n";
      throw err::Exception("Line: " + std::to_string(line) + " " + context +
                           message + " (in instantiation of " +
                           frame.description + ")");
    }
    if (location.has_value()) {
      error::report(location->file, impl->logicalLine, context + message,
                    location->source);
      if (!location->generatedFromFile.empty() &&
          location->generatedFromLine > 0) {
        if (!error::diagnosticHandler) {
          std::cout << "generated from";
          if (!location->description.empty())
            std::cout << " " << location->description;
          std::cout << ":\n";
        }
        error::report(location->generatedFromFile, location->generatedFromLine,
                      "generation site", location->generatedFromSource);
      }
    } else {
      error::report(impl->diagnosticFile, impl->logicalLine, context + message,
                    impl->source);
    }
    throw err::Exception("Line: " + std::to_string(impl->logicalLine) + " " +
                         context + message);
  } else {
    std::string context;
    if (impl->scope != nullptr)
      context += "in class " + impl->scope->Ident + ": ";
    if (!impl->globalScope && impl->currentFunction != nullptr)
      context += "in function " + impl->currentFunction->ident.ident + ": ";
    const auto [file, line, source] = primaryLocation();
    error::warn(file, line, context + message, source);
  }
};

gen::CodeGenerator::CodeGenerator(std::string moduleId, parse::Parser &parser,
                                  const std::string &source,
                                  const std::string &cwd,
                                  const std::string &diagnosticFile)
    : impl(std::make_unique<Impl>(std::move(moduleId), parser, source, cwd,
                                  diagnosticFile)) {}

gen::CodeGenerator::~CodeGenerator() = default;

gen::CodeGenerator::CodeGenerator(CodeGenerator &&) noexcept = default;

gen::CodeGenerator &
gen::CodeGenerator::operator=(CodeGenerator &&) noexcept = default;

bool gen::CodeGenerator::canAssign(ast::Type type, std::string typeName,
                                   std::string fmt, bool strict, bool panic) {
  auto isObjectCompatibleValue = [](const std::string &name) {
    return name == "adr" ||
           (name != "void" &&
            parse::PRIMITIVE_TYPES.find(name) == parse::PRIMITIVE_TYPES.end());
  };

  if (type.typeName == typeName)
    return true;
  // A class spelled bare (or with a bare base) on one side and by
  // its qualified identity on the other is the same class (wrapper
  // spellings like option<mod$T> from toExpr, contract types, and
  // other compiler-synthesized references keep the written base).
  // Two differently-qualified names are different classes even when
  // their bare forms agree.
  if (moduleid::bareTypeName(type.typeName) ==
      moduleid::bareTypeName(typeName)) {
    auto baseQualified = [](const std::string &n) {
      const auto angle = n.find('<');
      const std::string base =
          angle == std::string::npos ? n : n.substr(0, angle);
      return base.find('$') != std::string::npos;
    };
    if (!(baseQualified(type.typeName) && baseQualified(typeName) &&
          type.typeName != typeName))
      return true;
  }
  if (type.fPointerArgs.returnType != nullptr && typeName == "adr")
    return true;
  if (type.typeName == "adr" && isEncodedFunctionPointerTypeName(typeName))
    return true;
  if (typeName == "void" && type.typeName == "NULLTYPE")
    return true;
  if (typeName == "NULLTYPE" && type.typeName == "void")
    return true;
  if (typeName == "generic" && type.typeName == "NULLTYPE")
    return true;
  if (typeName == "NULLTYPE" && type.typeName == "generic")
    return true;
  if (typeName == "void")
    this->alert("cannot use void function as value", true, __FILE__, __LINE__);
  if (typeName == "--std--flex--function" || typeName == "any" ||
      type.typeName == "any")
    return true;
  if (typeName == "object") {
    if (isObjectCompatibleValue(type.typeName))
      return true;
  }
  if (type.typeName == "object") {
    if (isObjectCompatibleValue(typeName))
      return true;
  }
  if (type.typeName == "int" && typeName == "float")
    return true;
  if (type.typeName == "float" && typeName == "int")
    return true;
  if (type.typeName == "short" && typeName == "number")
    return true;
  if (type.typeName == "int" && typeName == "number")
    return true;
  if (type.typeName == "long" && typeName == "number")
    return true;
  if (type.typeName == "byte" && typeName == "number")
    return true;
  if (type.typeName == "number" && typeName == "short")
    return true;
  if (type.typeName == "number" && typeName == "int")
    return true;
  if (type.typeName == "number" && typeName == "long")
    return true;
  if (type.typeName == "number" && typeName == "float")
    return true;
  if (type.typeName == "number" && typeName == "byte")
    return true;
  // Number literals convert to and from every integer type; whether a
  // specific literal fits is judged by value at the boundaries, which
  // see the literal itself (this function only sees type names).
  if (typeName == "number" && gen::utils::isIntegerTypeName(type.typeName))
    return true;
  if (type.typeName == "number" && gen::utils::isIntegerTypeName(typeName))
    return true;
  // adr and usize are one canonical type (design section 2.2), so
  // the pair stays mutually assignable at the type-name level, as
  // the old alias clause had it. (The value boundaries exclude adr
  // via classifiableIntType; canAssign sees only names, and the
  // legacy rules below cover only an adr source, not this pair.)
  if ((type.typeName == "adr" && typeName == "usize") ||
      (type.typeName == "usize" && typeName == "adr"))
    return true;
  // Typed integer-to-integer assignability is the conversion
  // classifier: identity (alias pairs included) and lossless
  // conversions are assignable. Checked-required conversions are not;
  // the boundaries that meet one produce the conversion diagnostic
  // instead of the generic cannot-assign error. adr-typed values are
  // excluded (classifiableIntType): they are pointers and keep the
  // legacy rules below.
  if (gen::utils::classifiableIntType(type.typeName) != nullptr &&
      gen::utils::classifiableIntType(typeName) != nullptr) {
    const gen::utils::ConversionKind kind =
        gen::utils::classifyConversion(typeName, type.typeName);
    return kind == gen::utils::ConversionKind::Identity ||
           kind == gen::utils::ConversionKind::Lossless;
  }

  gen::Type **expected = impl->typeList[type.typeName];
  gen::Class *cl = nullptr;
  if (expected) {
    cl = dynamic_cast<gen::Class *>(*expected);
  }

  // A generic address bound to an explicit class loan already points to the
  // borrowed object (for example, a vector element passed to Some::<&T>).
  // Pedantic constructor conversion would create a different object instead.
  if (type.isLoan && type.size == asmc::QWord && typeName == "generic" && cl)
    return true;

  auto hasAdrInitializer = [](gen::Class *cls) {
    if (cls == nullptr || cls->nameTable.count == 0) {
      return false;
    }
    ast::Function *init = cls->nameTable["init"];
    return init != nullptr && init->req == 1 && !init->argTypes.empty() &&
           init->argTypes[0].typeName == "adr";
  };

  if (typeName != "generic" && typeName != "object") {
    // search the type list for the type
    gen::Type **udef = impl->typeList[typeName];
    if (udef != nullptr) {
      // if the type is a class
      gen::Class *cl = dynamic_cast<gen::Class *>(*udef);
      if (cl != nullptr) {
        if (type.typeName == "adr") {
          if (cl->dynamic || cl->uniqueType)
            return false;
          if (cl->nameTable.count > 0) {
            // An adr converts to this class if it declares a `__from__`
            // overload whose first parameter is an adr (the overloads
            // replaced the old suffixed `__from__adr` name).
            bool hasAdrFrom = false;
            for (int ovl = 0; ovl <= 9 && !hasAdrFrom; ovl++) {
              const std::string candidateName =
                  ovl == 0 ? "__from__" : "__from___ovl" + std::to_string(ovl);
              ast::Function *candidate = cl->nameTable[candidateName];
              if (candidate != nullptr && !candidate->argTypes.empty() &&
                  candidate->argTypes[0].typeName == "adr")
                hasAdrFrom = true;
            }
            if (hasAdrFrom) {
              return false;
            }
            if (hasAdrInitializer(cl)) {
              return false;
            }
          }
          if (!cl->pedantic)
            return true;
        }
        gen::Class *parent = cl->parent;
        if (parent != nullptr) {
          if (parent->Ident == type.typeName)
            return true;
          // Imported generic signatures can retain a bare contract name,
          // while the signer's parent uses its qualified identity.
          if (type.typeName.find('$') == std::string::npos) {
            auto *resolved = findTypeByBareName(type.typeName);
            if (resolved != nullptr && *resolved == parent)
              return true;
          }
        }
      } else {
        if (type.typeName == "adr")
          return true;
      }
    }

    if (cl && !strict) {
      if (hasAdrInitializer(cl)) {
        return false;
      }
    }
  }

  if ((type.size == asmc::QWord &&
       (typeName == "adr" || typeName == "generic" || typeName == "object")) &&
      (strict || !cl || !cl->pedantic)) {
    if (typeName == "adr" && cl != nullptr && (cl->dynamic || cl->uniqueType)) {
      return false;
    }
    if (typeName == "adr" && hasAdrInitializer(cl)) {
      return false;
    }
    return true;
  }

  if (strict &&
      (type.typeName == "adr" || typeName == "generic" || typeName == "object"))
    return true;

  // compare two function pointers
  if (type.fPointerArgs.returnType != nullptr &&
      isEncodedFunctionPointerTypeName(typeName)) {
    // we need to check return type and args
    auto type2 = impl->TypeList[typeName];
    if (type2 == nullptr)
      return false;
    if (type2->fPointerArgs.returnType == nullptr)
      return false;
    this->canAssign(*type2->fPointerArgs.returnType,
                    type.fPointerArgs.returnType->typeName, fmt);
    if (type.fPointerArgs.returnImmutable !=
        type2->fPointerArgs.returnImmutable)
      return false;
    if (type.fPointerArgs.returnLowOwnership !=
        type2->fPointerArgs.returnLowOwnership)
      return false;
    // type two should have at least as many required args as type
    if (type2->fPointerArgs.requiredArgs < type.fPointerArgs.requiredArgs)
      return false;
    if (type.fPointerArgs.requiredArgs > type.fPointerArgs.argTypes.size() ||
        type.fPointerArgs.requiredArgs > type2->fPointerArgs.argTypes.size())
      return false;
    for (int i = 0; i < type.fPointerArgs.requiredArgs; i++) {
      this->canAssign(type.fPointerArgs.argTypes[i],
                      type2->fPointerArgs.argTypes[i].typeName, fmt);
    };

    // now check the types of any extra optional args
    if (type2->fPointerArgs.argTypes.size() > type.fPointerArgs.requiredArgs) {
      // Callback declarations describe an argument prefix (HTTP endpoints,
      // for example, may also receive a wildcard path). Compare only the
      // optional arguments actually declared on both sides. Starting at -1
      // for a zero-argument prefix or indexing extra callback arguments read
      // outside the target signature and could crash the compiler.
      const auto commonArgs = std::min(type.fPointerArgs.argTypes.size(),
                                       type2->fPointerArgs.argTypes.size());
      for (size_t i = type.fPointerArgs.requiredArgs; i < commonArgs; i++) {
        this->canAssign(type.fPointerArgs.argTypes[i],
                        type2->fPointerArgs.argTypes[i].typeName, fmt);
      }
    }

    // Check that the optional convertion indices are the same
    if (type.fPointerArgs.optConvertionIndices.size() >
        type2->fPointerArgs.optConvertionIndices.size())
      return false;
    for (int i = 0; i < type.fPointerArgs.optConvertionIndices.size(); i++) {
      if (type.fPointerArgs.optConvertionIndices[i] !=
          type2->fPointerArgs.optConvertionIndices[i])
        return false;
    }

    return true;
  };

  if (panic) {
    alert(format("Type mismatch on line {}: " + fmt, impl->logicalLine,
                 type.typeName, typeName),
          true, __FILE__, __LINE__);
  }
  return false;
}

bool gen::CodeGenerator::hasError() const { return impl->errorFlag; }

void gen::CodeGenerator::beginStackCleanupFrame(bool functionRoot) {
  Impl::StackCleanupFrame frame;
  frame.functionRoot = functionRoot;
  frame.scopeId = scope::ScopeManager::getInstance()->currentScope();
  ast::Type headType("adr", asmc::QWord);
  frame.headOffset =
      gen::scope::ScopeManager::getInstance()->assign("", headType, false);
  impl->stackCleanupFrames.push_back(std::move(frame));
}

std::vector<gen::CodeGenerator::StackCleanup>
gen::CodeGenerator::endStackCleanupFrame() {
  if (impl->stackCleanupFrames.empty())
    return {};
  auto cleanups = std::move(impl->stackCleanupFrames.back().cleanups);
  impl->stackCleanupFrames.pop_back();
  return cleanups;
}

gen::CodeGenerator::StackCleanup
gen::CodeGenerator::registerStackCleanup(int objectOffset) {
  if (impl->stackCleanupFrames.empty())
    return {};
  auto &frame = impl->stackCleanupFrames.back();
  ast::Type nodeType;
  nodeType.typeName = "byte";
  nodeType.size = asmc::Byte;
  nodeType.arraySize = 24; // next entry, object address, destructor address
  const int nodeOffset =
      gen::scope::ScopeManager::getInstance()->assign("", nodeType, false);
  StackCleanup cleanup{objectOffset, nodeOffset};
  frame.cleanups.push_back(cleanup);
  return cleanup;
}

void gen::CodeGenerator::suppressStackCleanup(int objectOffset) {
  for (auto frame = impl->stackCleanupFrames.rbegin();
       frame != impl->stackCleanupFrames.rend(); ++frame) {
    auto &cleanups = frame->cleanups;
    cleanups.erase(std::remove_if(cleanups.begin(), cleanups.end(),
                                  [objectOffset](const StackCleanup &cleanup) {
                                    return cleanup.objectOffset == objectOffset;
                                  }),
                   cleanups.end());
  }
}

asmc::File gen::CodeGenerator::emitStackCleanupTransfer(const Expr &expr) {
  asmc::File file;
  if (expr.stackCleanupNodeOffset != 0) {
    auto *disable = new asmc::Mov();
    disable->logicalLine = logicalLine();
    disable->size = asmc::QWord;
    disable->from = "$0";
    disable->to =
        "-" + std::to_string(expr.stackCleanupNodeOffset - 16) + "(%rbp)";
    file.text << disable;
  }
  return file;
}

void gen::CodeGenerator::heapBox(Expr &expr, asmc::File &file) {
  auto **entry = getType(expr.type, file);
  auto *objectType = entry == nullptr ? nullptr : *entry;
  auto *unionType = dynamic_cast<gen::Union *>(objectType);
  auto *classType = dynamic_cast<gen::Class *>(objectType);
  const int bytes =
      unionType != nullptr
          ? unionType->largestSize + 4
          : (classType != nullptr
                 ? classType->instanceSize
                 : (objectType == nullptr ? 0 : objectType->size));
  if (bytes <= 0)
    alert("cannot determine the storage size of type " + expr.type, true,
          __FILE__, __LINE__);

  ast::Function *af_malloc = nameTable()["af_malloc"];
  if (af_malloc == nullptr)
    alert("Please import std library in order to heap-box a local "
          "value.\n\n -> .needs <std> \n\n",
          true, __FILE__, __LINE__);

  // Preserve the stack object's address across the allocation call. The
  // value's access may itself be a stack slot, so route through %rax --
  // a direct slot-to-slot mov is not encodable.
  ast::Type ptrType("adr", asmc::QWord);
  const int sourceSlot =
      scope::ScopeManager::getInstance()->assign("", ptrType, false, false);
  auto *loadSource = new asmc::Mov();
  loadSource->logicalLine = logicalLine();
  loadSource->size = asmc::QWord;
  loadSource->from = expr.access;
  loadSource->to = "%rax";
  file.text << loadSource;
  auto *saveSource = new asmc::Mov();
  saveSource->logicalLine = logicalLine();
  saveSource->size = asmc::QWord;
  saveSource->from = "%rax";
  saveSource->to = "-" + std::to_string(sourceSlot) + "(%rbp)";
  file.text << saveSource;

  auto *callMalloc = new ast::CallExpr();
  callMalloc->logicalLine = logicalLine();
  callMalloc->call = new ast::Call;
  callMalloc->call->logicalLine = logicalLine();
  callMalloc->call->ident = af_malloc->ident.ident;
  auto *sizeLiteral = new ast::IntLiteral();
  sizeLiteral->val = bytes;
  sizeLiteral->logicalLine = logicalLine();
  callMalloc->call->Args.push(sizeLiteral);
  GenExpr(callMalloc, file);

  // The box pointer stays in %rax, where a `new` expression's result
  // would be: memMove preserves the registers it uses and the cleanup
  // transfer below does not touch %rax, so the pointer is still live
  // for the consumer. Leaving it in a frame slot instead would break
  // consumers that copy the access into another slot (a slot-to-slot
  // mov is not encodable).
  file << memMove("-" + std::to_string(sourceSlot) + "(%rbp)", "%rax", bytes);
  // The box now owns the object's contents; disable the stack original's
  // cleanup record so its owner does not drop them a second time.
  file << emitStackCleanupTransfer(expr);

  expr.access = "%rax";
  expr.storageOrigin = StorageOrigin::Heap;
  expr.stackObjectOffset = 0;
  expr.stackCleanupNodeOffset = 0;
  expr.owned = true;
}

// ---------------------------------------------------------------------------
// Dead-destructor analysis (OPTRES Part B).
//
// isTriviallyDestructible(cls) answers: is destroying a value of this type
// provably a no-op? The ground truth is the destructor the compiler itself
// synthesizes for the type (Class.cpp / Union.cpp buildAutomaticDestructor):
//
//  - Unique class: the synthesized `del` deletes each non-primitive,
//    non-loan field. A pointer (non-local) field's delete FREES the field's
//    separate heap allocation, so any class with such a field is NOT
//    trivial, even when the field type's own `del` is empty. A `local`
//    (inline) field is destroyed in place, so it is del-free exactly when
//    its own type is trivially destructible. Primitive, loan and enum
//    fields are skipped by the synthesized body entirely.
//  - Union: the synthesized `del` runs the payload destructor for each
//    variant whose payload is an inline class/union, then writes tag := -1.
//    The tag write targets storage whose lifetime ends at the `del` site;
//    no ownership rule permits reading a value after its destructor runs,
//    and elision is applied uniformly at every emission site, so the write
//    is unobservable. A union is trivial iff it has no user `del` and every
//    payload type is del-free by the same rules.
//  - Shared class: destruction is whatever `endScope` does when the
//    author wrote one, so a shared class with an `endScope` is never
//    trivial. Without one, scope exit falls back to the synthesized
//    `del` plus the shell free, so the field analysis below decides --
//    the same rule as a unique class with a synthesized destructor.
//
// A user-defined `del` anywhere in the parent chain, a `dynamic` class, an
// array field of non-primitive type, or any type that cannot be resolved
// makes the verdict false. Verdicts are memoized; a type encountered again
// while it is still being evaluated (recursive type) resolves to false.
// ---------------------------------------------------------------------------
namespace {

// Resolve a spelled type name to its registered gen::Type, falling back to
// a unique bare-name match the way deScope does. Pure lookup: never
// instantiates. Returns nullptr when unresolved or ambiguous.
gen::Type *resolveTypeForTriviality(gen::CodeGenerator &generator,
                                    const std::string &typeName) {
  auto **entry = generator.typeList()[typeName];
  if (entry != nullptr)
    return *entry;
  const std::string wanted = moduleid::bareTypeName(typeName);
  gen::Type *found = nullptr;
  int matches = 0;
  for (auto *candidate : generator.typeList()) {
    if (candidate != nullptr &&
        moduleid::bareTypeName(candidate->Ident) == wanted) {
      found = candidate;
      matches++;
    }
  }
  return matches == 1 ? found : nullptr;
}

bool isPrimitiveTypeName(const std::string &typeName) {
  return parse::PRIMITIVE_TYPES.find(typeName) != parse::PRIMITIVE_TYPES.end();
}

} // namespace

bool gen::CodeGenerator::isTriviallyDestructible(gen::Class *cls) {
  if (cls == nullptr)
    return false;
  const auto cached = impl->trivialDestructCache.find(cls);
  if (cached != impl->trivialDestructCache.end())
    return cached->second;
  if (!impl->trivialDestructActive.insert(cls).second)
    return false; // recursive type: conservative, and not memoized

  // A field/payload type is del-free when the synthesized destructor skips
  // it (primitive, loan, enum) or destroys it in place with a destructor
  // that is itself trivial.
  auto delFreeType = [&](const ast::Type &type) {
    if (type.isLoan || isPrimitiveTypeName(type.typeName))
      return true;
    if (type.arraySize != 1)
      return false;
    auto *resolved = resolveTypeForTriviality(*this, type.typeName);
    if (resolved == nullptr)
      return false;
    if (dynamic_cast<gen::Enum *>(resolved) != nullptr)
      return true;
    auto *fieldClass = dynamic_cast<gen::Class *>(resolved);
    return fieldClass != nullptr && isTriviallyDestructible(fieldClass);
  };

  bool result = false;
  if (cls->dynamic) {
    result = false;
  } else if (!cls->layoutFinalized) {
    // Mid-generation: the field table may still be incomplete and
    // hasExplicitDestructor is only recorded after the class body has
    // been generated, so a verdict now could be based on a partial
    // record. Conservative.
    result = false;
  } else if (cls->parent != nullptr && !isTriviallyDestructible(cls->parent)) {
    result = false;
  } else if (auto *unionType = dynamic_cast<gen::Union *>(cls)) {
    result = !unionType->hasExplicitDestructor;
    for (const auto &alias : unionType->aliases) {
      if (!result)
        break;
      if (!std::holds_alternative<ast::Type *>(alias.value))
        continue; // unit / const-expr variant: nothing to destroy
      result = delFreeType(*std::get<ast::Type *>(alias.value));
    }
  } else if (!cls->uniqueType && cls->nameTable["endScope"] != nullptr) {
    // Shared with an author lifecycle: scope exit runs `endScope`,
    // whose work is not analyzable here -- never trivial.
    result = false;
  } else if (cls->hasExplicitDestructor) {
    result = false;
  } else {
    result = true;
    for (const auto &field : cls->SymbolTable) {
      if (isPrimitiveTypeName(field.type.typeName) || field.type.isLoan)
        continue;
      auto *resolved = resolveTypeForTriviality(*this, field.type.typeName);
      if (resolved != nullptr && dynamic_cast<gen::Enum *>(resolved) != nullptr)
        continue; // enum fields are inline values, skipped on destroy
      if (!field.local) {
        // Pointer field: the synthesized destructor deletes it, and the
        // delete frees the field's own heap allocation -- a real effect
        // even when the pointee's destructor is empty.
        result = false;
        break;
      }
      if (!delFreeType(field.type)) {
        result = false;
        break;
      }
    }
  }

  impl->trivialDestructActive.erase(cls);
  impl->trivialDestructCache[cls] = result;
  return result;
}

asmc::File
gen::CodeGenerator::emitStackCleanupRegistration(const StackCleanup &cleanup,
                                                 const std::string &typeName) {
  asmc::File file;
  if (cleanup.nodeOffset == 0 || impl->stackCleanupFrames.empty())
    return file;
  auto **entry = findType(typeName, file);
  auto *cls = entry == nullptr ? nullptr : dynamic_cast<gen::Class *>(*entry);
  if (cls == nullptr || cls->nameTable["del"] == nullptr)
    return file;
  // Dead-destructor elision: when the type's destruction is provably a
  // no-op, never link the node into the runtime cleanup list -- scope
  // exit then neither walks to it nor calls through it. The compile-time
  // record (registerStackCleanup, needsDrop, frame layout) is unchanged,
  // so ownership bookkeeping behaves exactly as before; a later
  // emitStackCleanupTransfer on the value still emits its harmless
  // zeroing store to the unlinked node's slot.
  if (isTriviallyDestructible(cls))
    return file;
  ensureGenericLifecycleMethod(cls, file);
  auto *destructor = cls->nameTable["del"];
  const std::string scopeName =
      destructor->scopeName != "global" ? destructor->scopeName : typeName;
  const int headOffset = impl->stackCleanupFrames.back().headOffset;
  const std::string rax = registers()["%rax"]->get(asmc::QWord);
  const std::string rcx = registers()["%rcx"]->get(asmc::QWord);

  auto emitLea = [&](const std::string &from, const std::string &to) {
    auto *instruction = new asmc::Lea();
    instruction->logicalLine = logicalLine();
    instruction->from = from;
    instruction->to = to;
    file.text << instruction;
  };
  auto emitMov = [&](const std::string &from, const std::string &to) {
    auto *instruction = new asmc::Mov();
    instruction->logicalLine = logicalLine();
    instruction->from = from;
    instruction->to = to;
    instruction->size = asmc::QWord;
    file.text << instruction;
  };

  emitLea("-" + std::to_string(cleanup.nodeOffset) + "(%rbp)", rax);
  emitMov("-" + std::to_string(headOffset) + "(%rbp)", rcx);
  emitMov(rcx, "(" + rax + ")");
  emitLea("-" + std::to_string(cleanup.objectOffset) + "(%rbp)", rcx);
  emitMov(rcx, "8(" + rax + ")");
  emitLea("pub_" + scopeName + "_" + destructor->ident.ident + "(%rip)", rcx);
  emitMov(rcx, "16(" + rax + ")");
  emitMov(rax, "-" + std::to_string(headOffset) + "(%rbp)");
  // Registration needs %rax for the cleanup node, but a direct constructor's
  // expression value is the object address in %rax. Restore it before the
  // caller binds or passes the constructed object.
  emitLea("-" + std::to_string(cleanup.objectOffset) + "(%rbp)", rax);
  return file;
}

asmc::File gen::CodeGenerator::emitStackCleanupHeadReset() {
  asmc::File file;
  if (impl->stackCleanupFrames.empty())
    return file;
  auto *clear = new asmc::Mov();
  clear->logicalLine = logicalLine();
  clear->from = "$0";
  clear->to = "-" + std::to_string(impl->stackCleanupFrames.back().headOffset) +
              "(%rbp)";
  clear->size = asmc::QWord;
  file.text << clear;
  return file;
}

int gen::CodeGenerator::stackCleanupHeadOffset() const {
  return impl->stackCleanupFrames.empty()
             ? 0
             : impl->stackCleanupFrames.back().headOffset;
}

asmc::File gen::CodeGenerator::emitStackCleanups(bool allFunctionScopes) {
  asmc::File file;
  for (auto frame = impl->stackCleanupFrames.rbegin();
       frame != impl->stackCleanupFrames.rend(); ++frame) {
    if (!frame->cleanups.empty())
      file << emitStackCleanupsAt(frame->headOffset);
    if (!allFunctionScopes || frame->functionRoot)
      break;
  }
  return file;
}

void gen::CodeGenerator::beginLoopCleanup() {
  impl->loopCleanupFrames.push_back(impl->stackCleanupFrames.size() - 1);
}

void gen::CodeGenerator::endLoopCleanup() {
  impl->loopCleanupFrames.pop_back();
}

asmc::File gen::CodeGenerator::emitLoopExitCleanups(int level) {
  asmc::File file;
  const auto target =
      impl->loopCleanupFrames.at(impl->loopCleanupFrames.size() - level);
  for (auto i = impl->stackCleanupFrames.size(); i > target; --i) {
    const auto &frame = impl->stackCleanupFrames[i - 1];
    if (!frame.cleanups.empty())
      file << emitStackCleanupsAt(frame.headOffset);
    scope::ScopeManager::getInstance()->emitScopeCleanup(this, file,
                                                         frame.scopeId);
  }
  return file;
}

asmc::File gen::CodeGenerator::emitFunctionExitCleanups() {
  asmc::File file;
  for (auto i = impl->stackCleanupFrames.size(); i > 0; --i) {
    const auto &frame = impl->stackCleanupFrames[i - 1];
    const bool functionRoot = frame.functionRoot;
    if (!frame.cleanups.empty())
      file << emitStackCleanupsAt(frame.headOffset);
    // Destructors may instantiate methods and temporarily grow the frame
    // vector. Do not keep iterators or references across that generation.
    scope::ScopeManager::getInstance()->emitScopeCleanup(this, file,
                                                         frame.scopeId);
    if (functionRoot)
      break;
  }
  return file;
}

asmc::File gen::CodeGenerator::emitStackCleanupsAt(int headOffset) {
  asmc::File file;
  const std::string loop = ".stack_cleanup_" + std::to_string(labelCount()++);
  const std::string done = ".stack_cleanup_" + std::to_string(labelCount()++);
  const std::string rax = registers()["%rax"]->get(asmc::QWord);
  const std::string rcx = registers()["%rcx"]->get(asmc::QWord);
  const std::string rdi = registers()["%rdi"]->get(asmc::QWord);
  auto *start = new asmc::Label();
  start->logicalLine = logicalLine();
  start->label = loop;
  file.text << start;
  auto *loadHead = new asmc::Mov();
  loadHead->logicalLine = logicalLine();
  loadHead->from = "-" + std::to_string(headOffset) + "(%rbp)";
  loadHead->to = rax;
  loadHead->size = asmc::QWord;
  file.text << loadHead;
  auto *cmp = new asmc::Cmp();
  cmp->logicalLine = logicalLine();
  cmp->from = "$0";
  cmp->to = rax;
  cmp->size = asmc::QWord;
  file.text << cmp;
  auto *exit = new asmc::Je();
  exit->logicalLine = logicalLine();
  exit->to = done;
  file.text << exit;
  auto emitMov = [&](const std::string &from, const std::string &to) {
    auto *instruction = new asmc::Mov();
    instruction->logicalLine = logicalLine();
    instruction->from = from;
    instruction->to = to;
    instruction->size = asmc::QWord;
    file.text << instruction;
  };
  emitMov("(" + rax + ")", rcx);
  emitMov(rcx, "-" + std::to_string(headOffset) + "(%rbp)");
  auto *checkDestructor = new asmc::Cmp();
  checkDestructor->logicalLine = logicalLine();
  checkDestructor->from = "$0";
  checkDestructor->to = "16(" + rax + ")";
  checkDestructor->size = asmc::QWord;
  file.text << checkDestructor;
  auto *skipTransferred = new asmc::Je();
  skipTransferred->logicalLine = logicalLine();
  skipTransferred->to = loop;
  file.text << skipTransferred;
  emitMov("8(" + rax + ")", rdi);
  auto *call = new asmc::Call();
  call->logicalLine = logicalLine();
  call->function = "*16(" + rax + ")";
  file.text << call;
  auto *jump = new asmc::Jmp();
  jump->logicalLine = logicalLine();
  jump->to = loop;
  file.text << jump;
  auto *finish = new asmc::Label();
  finish->logicalLine = logicalLine();
  finish->label = done;
  file.text << finish;
  return file;
}

std::string gen::CodeGenerator::InferExprType(ast::Expr *expr) {
  struct RestoreInferenceFlags {
    CodeGenerator::Impl &impl;
    bool suppressLazyMethodEmission;
    bool suppressOwnershipEffects;

    ~RestoreInferenceFlags() {
      impl.suppressLazyMethodEmission = suppressLazyMethodEmission;
      impl.suppressOwnershipEffects = suppressOwnershipEffects;
    }
  } restore{*impl, impl->suppressLazyMethodEmission,
            impl->suppressOwnershipEffects};

  impl->suppressLazyMethodEmission = true;
  impl->suppressOwnershipEffects = true;
  asmc::File ignoredOutput;
  return GenExpr(expr, ignoredOutput).type;
}

void gen::CodeGenerator::setInferredTypeCallback(
    InferredTypeCallback callback) {
  impl->inferredTypeCallback = std::move(callback);
}

void gen::CodeGenerator::reportInferredType(const std::string &identifier,
                                            const ast::Type &type,
                                            int line) const {
  if (!impl->inferredTypeCallback)
    return;
  const auto &location = impl->currentSourceLocation;
  const auto &file = location.has_value() && !location->file.empty()
                         ? location->file
                         : impl->diagnosticFile;
  impl->inferredTypeCallback(file, identifier, type, line);
}

parse::Parser &gen::CodeGenerator::parser() { return impl->parser; }
const parse::Parser &gen::CodeGenerator::parser() const { return impl->parser; }

gen::Class *&gen::CodeGenerator::scope() { return impl->scope; }
const gen::Class *gen::CodeGenerator::scope() const { return impl->scope; }

ast::Match *&gen::CodeGenerator::matchScope() { return impl->matchScope; }
const ast::Match *gen::CodeGenerator::matchScope() const {
  return impl->matchScope;
}

ast::Type &gen::CodeGenerator::returnType() { return impl->returnType; }
const ast::Type &gen::CodeGenerator::returnType() const {
  return impl->returnType;
}

int &gen::CodeGenerator::scopePop() { return impl->scopePop; }
const int &gen::CodeGenerator::scopePop() const { return impl->scopePop; }

int &gen::CodeGenerator::mutability() { return impl->mutability; }
const int &gen::CodeGenerator::mutability() const { return impl->mutability; }

int &gen::CodeGenerator::labelCount() { return impl->labelCount; }
const int &gen::CodeGenerator::labelCount() const { return impl->labelCount; }

int &gen::CodeGenerator::intArgsCounter() { return impl->intArgsCounter; }
const int &gen::CodeGenerator::intArgsCounter() const {
  return impl->intArgsCounter;
}

int &gen::CodeGenerator::selectReg() { return impl->selectReg; }
const int &gen::CodeGenerator::selectReg() const { return impl->selectReg; }

bool &gen::CodeGenerator::globalScope() { return impl->globalScope; }
const bool &gen::CodeGenerator::globalScope() const {
  return impl->globalScope;
}

bool &gen::CodeGenerator::inFunction() { return impl->inFunction; }
const bool &gen::CodeGenerator::inFunction() const { return impl->inFunction; }

bool &gen::CodeGenerator::returnFlag() { return impl->returnFlag; }
const bool &gen::CodeGenerator::returnFlag() const { return impl->returnFlag; }

bool &gen::CodeGenerator::errorFlag() { return impl->errorFlag; }
const bool &gen::CodeGenerator::errorFlag() const { return impl->errorFlag; }

bool &gen::CodeGenerator::suppressLazyMethodEmission() {
  return impl->suppressLazyMethodEmission;
}
const bool &gen::CodeGenerator::suppressLazyMethodEmission() const {
  return impl->suppressLazyMethodEmission;
}

bool &gen::CodeGenerator::suppressOwnershipEffects() {
  return impl->suppressOwnershipEffects;
}
const bool &gen::CodeGenerator::suppressOwnershipEffects() const {
  return impl->suppressOwnershipEffects;
}

bool &gen::CodeGenerator::emittingLazyConcreteMethod() {
  return impl->emittingLazyConcreteMethod;
}

const bool &gen::CodeGenerator::emittingLazyConcreteMethod() const {
  return impl->emittingLazyConcreteMethod;
}

HashMap<ast::Statement *> &gen::CodeGenerator::includedMemo() {
  return impl->includedMemo;
}

HashMap<ast::Statement *> &gen::CodeGenerator::includedClasses() {
  return impl->includedClasses;
}

HashMap<std::string> &gen::CodeGenerator::nameSpaceTable() {
  return impl->nameSpaceTable;
}

std::set<std::string> &gen::CodeGenerator::completedClassImports() {
  return impl->completedClassImports;
}

std::set<std::string> &gen::CodeGenerator::activeImports() {
  return impl->activeImports;
}

std::unordered_map<std::string, std::string> &
gen::CodeGenerator::genericTypeConversions() {
  return impl->genericTypeConversions;
}

std::set<std::string> &gen::CodeGenerator::generatedFunctionNames() {
  return impl->generatedFunctionNames;
}

const std::set<std::string> &
gen::CodeGenerator::generatedFunctionNames() const {
  return impl->generatedFunctionNames;
}

std::set<std::string> &gen::CodeGenerator::generatedLazyConcreteMethodNames() {
  return impl->generatedLazyConcreteMethodNames;
}

const std::set<std::string> &
gen::CodeGenerator::generatedLazyConcreteMethodNames() const {
  return impl->generatedLazyConcreteMethodNames;
}

asmc::File &gen::CodeGenerator::deferredMethods() {
  return impl->deferredMethods;
}

const asmc::File &gen::CodeGenerator::deferredMethods() const {
  return impl->deferredMethods;
}

std::set<std::string> &gen::CodeGenerator::generatedClassNames() {
  return impl->generatedClassNames;
}

ast::Function *&gen::CodeGenerator::currentFunction() {
  return impl->currentFunction;
}

const ast::Function *gen::CodeGenerator::currentFunction() const {
  return impl->currentFunction;
}

std::string &gen::CodeGenerator::lambdaReturns() { return impl->lambdaReturns; }

const std::string &gen::CodeGenerator::lambdaReturns() const {
  return impl->lambdaReturns;
}

asmc::Size &gen::CodeGenerator::lambdaSize() { return impl->lambdaSize; }
const asmc::Size &gen::CodeGenerator::lambdaSize() const {
  return impl->lambdaSize;
}

links::SLinkedList<gen::Type *, std::string> &gen::CodeGenerator::typeList() {
  return impl->typeList;
}

const links::SLinkedList<gen::Type *, std::string> &
gen::CodeGenerator::typeList() const {
  return impl->typeList;
}

std::unordered_map<std::string, ast::Class *> &
gen::CodeGenerator::genericTypes() {
  return impl->genericTypes;
}

const std::unordered_map<std::string, ast::Class *> &
gen::CodeGenerator::genericTypes() const {
  return impl->genericTypes;
}

links::SLinkedList<asmc::Register, std::string> &
gen::CodeGenerator::registers() {
  return impl->registers;
}

const links::SLinkedList<asmc::Register, std::string> &
gen::CodeGenerator::registers() const {
  return impl->registers;
}

links::LinkedList<gen::Symbol> &gen::CodeGenerator::SymbolTable() {
  return impl->SymbolTable;
}

const links::LinkedList<gen::Symbol> &gen::CodeGenerator::SymbolTable() const {
  return impl->SymbolTable;
}

links::LinkedList<gen::Symbol> &gen::CodeGenerator::GlobalSymbolTable() {
  return impl->GlobalSymbolTable;
}

const links::LinkedList<gen::Symbol> &
gen::CodeGenerator::GlobalSymbolTable() const {
  return impl->GlobalSymbolTable;
}

links::SLinkedList<ast::Function, std::string> &
gen::CodeGenerator::nameTable() {
  return impl->nameTable;
}

const links::SLinkedList<ast::Function, std::string> &
gen::CodeGenerator::nameTable() const {
  return impl->nameTable;
}

links::SLinkedList<ast::Function, std::string> &
gen::CodeGenerator::genericFunctions() {
  return impl->genericFunctions;
}

const links::SLinkedList<ast::Function, std::string> &
gen::CodeGenerator::genericFunctions() const {
  return impl->genericFunctions;
}

links::SLinkedList<ast::Type, std::string> &gen::CodeGenerator::TypeList() {
  return impl->TypeList;
}

const links::SLinkedList<ast::Type, std::string> &
gen::CodeGenerator::TypeList() const {
  return impl->TypeList;
}

std::unordered_map<std::string, ast::Transform> &
gen::CodeGenerator::transforms() {
  return impl->transforms;
}

const std::unordered_map<std::string, ast::Transform> &
gen::CodeGenerator::transforms() const {
  return impl->transforms;
}

std::vector<gen::CodeGenerator::EnvState> &gen::CodeGenerator::envStack() {
  return impl->envStack;
}

const std::vector<gen::CodeGenerator::EnvState> &
gen::CodeGenerator::envStack() const {
  return impl->envStack;
}

std::array<asmc::Register, 6> &gen::CodeGenerator::intArgs() {
  return impl->intArgs;
}

const std::array<asmc::Register, 6> &gen::CodeGenerator::intArgs() const {
  return impl->intArgs;
}

int &gen::CodeGenerator::logicalLine() { return impl->logicalLine; }
const int &gen::CodeGenerator::logicalLine() const { return impl->logicalLine; }

int &gen::CodeGenerator::tempCount() { return impl->tempCount; }
const int &gen::CodeGenerator::tempCount() const { return impl->tempCount; }

std::filesystem::path &gen::CodeGenerator::cwd() { return impl->cwd; }
const std::filesystem::path &gen::CodeGenerator::cwd() const {
  return impl->cwd;
}

std::string &gen::CodeGenerator::moduleId() { return impl->moduleId; }
const std::string &gen::CodeGenerator::moduleId() const {
  return impl->moduleId;
}

const std::string &gen::CodeGenerator::diagnosticFile() const {
  return impl->diagnosticFile;
}

std::string &gen::CodeGenerator::source() { return impl->source; }
const std::string &gen::CodeGenerator::source() const { return impl->source; }

void gen::CodeGenerator::pushSourceLocation(
    const std::optional<ast::SourceLocation> &location) {
  impl->sourceLocationStack.push_back(impl->currentSourceLocation);
  if (location.has_value())
    impl->currentSourceLocation = location;
}

void gen::CodeGenerator::popSourceLocation() {
  if (impl->sourceLocationStack.empty()) {
    impl->currentSourceLocation.reset();
    return;
  }
  impl->currentSourceLocation = impl->sourceLocationStack.back();
  impl->sourceLocationStack.pop_back();
}

bool gen::CodeGenerator::hasGeneratedSourceLocation() const {
  return impl->currentSourceLocation.has_value() &&
         !impl->currentSourceLocation->generatedFromFile.empty();
}

links::LinkedList<std::string> &gen::CodeGenerator::breakContext() {
  return impl->breakContext;
}

const links::LinkedList<std::string> &gen::CodeGenerator::breakContext() const {
  return impl->breakContext;
}

links::LinkedList<std::string> &gen::CodeGenerator::continueContext() {
  return impl->continueContext;
}

const links::LinkedList<std::string> &
gen::CodeGenerator::continueContext() const {
  return impl->continueContext;
}

std::vector<std::string> splitTypeName(const std::string &typeName) {
  std::vector<std::string> parts;
  std::stringstream ss(typeName);
  std::string part;

  while (std::getline(ss, part, '.')) {
    if (!part.empty()) {
      parts.push_back(part);
    }
  }

  return parts;
}

// Allocation-free check: does `ident`'s bare class name (module
// prefix and any template arguments removed) equal `bare`?
static bool bareNameEquals(const std::string &ident, const std::string &bare) {
  const auto angle = ident.find('<');
  const std::string_view head(
      ident.data(), angle == std::string::npos ? ident.size() : angle);
  const auto pos = head.find_last_of('$');
  const std::string_view segment =
      pos == std::string_view::npos ? head : head.substr(pos + 1);
  return segment == bare;
}

gen::Type **
gen::CodeGenerator::findTypeByBareName(const std::string &bareName) {
  gen::Type **found = nullptr;
  std::string foundIdent;
  int matches = 0;
  for (auto *entry : impl->typeList) {
    if (entry == nullptr)
      continue;
    if (bareNameEquals(entry->Ident, bareName) && entry->Ident != foundIdent) {
      // The same identity may be registered more than once (a
      // declaration shell plus the full class); that is one match.
      found = impl->typeList[entry->Ident];
      foundIdent = entry->Ident;
      matches++;
    }
  }
  return matches == 1 ? found : nullptr;
}

gen::Type **gen::CodeGenerator::findType(const std::string &typeName,
                                         asmc::File &file) {
  if (auto *entry = impl->typeList[typeName])
    return entry;
  const auto angle = typeName.find('<');
  if (angle == std::string::npos) {
    if (typeName.find('$') == std::string::npos)
      return findTypeByBareName(typeName);
    return nullptr;
  }
  // Generic spelling: only resolve when a matching template is
  // registered (wrapper bases that are not classes -- task<...> --
  // stay unresolved rather than instantiating or alerting).
  const std::string base = typeName.substr(0, angle);
  bool hasTemplate = false;
  if (auto it = impl->genericTypes.find(base);
      it != impl->genericTypes.end() && it->second != nullptr) {
    hasTemplate = true;
  } else {
    ast::Class *foundClass = nullptr;
    int matches = 0;
    for (const auto &[key, value] : impl->genericTypes) {
      if (value == nullptr)
        continue;
      if (bareNameEquals(key, base) && value != foundClass) {
        foundClass = value;
        matches++;
      }
    }
    hasTemplate = matches == 1;
  }
  if (!hasTemplate)
    return nullptr;
  return getType(typeName, file);
}

gen::Type **gen::CodeGenerator::getType(std::string typeName,
                                        asmc::File &OutputFile) {
  gen::Type **type = impl->typeList[typeName];
  if (type == nullptr) {
    if (isEncodedFunctionPointerTypeName(typeName)) {
      ensureFunctionPointerTypeRegistered(*this, typeName);
      type = impl->typeList[typeName];
      if (type != nullptr)
        return type;
    }

    if (isTaskWrapperTypeName(typeName)) {
      ensureTaskWrapperTypeRegistered(*this, typeName);
      type = impl->typeList[typeName];
      if (type != nullptr)
        return type;
    }

    // A still-bare name resolves when exactly one registered class
    // carries it (expression positions that never passed through a
    // parsed type reference).
    if (typeName.find('<') == std::string::npos &&
        typeName.find('$') == std::string::npos) {
      if (auto *byBare = findTypeByBareName(typeName))
        return byBare;
    }

    // find . in the type name
    if (typeName.find('<') == std::string::npos) {
      this->alert("Type " + typeName +
                      " not found in type list, did you forget to "
                      "include the file that defines it?",
                  true, __FILE__, __LINE__);
    }

    auto parsedTemplate = gen::utils::parseGenericName(typeName, *this);

    auto typeNamePart = std::get<0>(parsedTemplate);
    auto templates = std::get<1>(parsedTemplate);
    // find the class of this type...
    auto cl = impl->genericTypes[typeNamePart];

    if (cl == nullptr) {
      // The template may be registered under its qualified name while
      // this use spelled the base bare; retry with a unique match.
      // Null entries are probe artifacts (operator[] inserts on a
      // missed lookup) and the same class may sit under two keys;
      // count distinct classes.
      ast::Class *foundClass = nullptr;
      int matches = 0;
      for (const auto &[key, value] : impl->genericTypes) {
        if (value == nullptr)
          continue;
        if (bareNameEquals(key, typeNamePart) && value != foundClass) {
          foundClass = value;
          matches++;
        }
      }
      if (matches == 1)
        cl = foundClass;
    }

    if (cl == nullptr) {
      this->alert("Type " + typeNamePart +
                      " not found in type list, did you forget to "
                      "include the file that defines it?",
                  true, __FILE__, __LINE__);
    }

    if (cl->genericTypes.size() != templates.size()) {
      this->alert("Type " + typeName + " has " +
                      std::to_string(cl->genericTypes.size()) +
                      " generic types, but " +
                      std::to_string(templates.size()) +
                      " were provided. Please check the type definition.",
                  true, __FILE__, __LINE__);
    }

    for (auto &templateType : templates) {
      const bool loanType =
          !templateType.empty() && templateType.front() == '&';
      const std::string valueType =
          loanType ? templateType.substr(1) : templateType;
      if (isEncodedFunctionPointerTypeName(valueType)) {
        ensureFunctionPointerTypeRegistered(*this, valueType);
        continue;
      }
      if (parse::PRIMITIVE_TYPES.find(valueType) ==
          parse::PRIMITIVE_TYPES.end()) {
        getType(valueType, OutputFile); // This ensures that the types are
                                        // valid and registered in the type
                                        // list if they are also generic
      }
    }

    return this->instantiateGenericClass(cl, templates, typeName, OutputFile);
  }
  return type;
}

asmc::File gen::CodeGenerator::memMove(std::string from, std::string to,
                                       int bytes) {
  asmc::File file;

  asmc::Push *pushRsi = new asmc::Push();
  pushRsi->op = impl->registers["%rsi"]->get(asmc::QWord);
  pushRsi->size = asmc::QWord;
  pushRsi->logicalLine = impl->logicalLine;
  file.text << pushRsi;

  asmc::Push *pushRdi = new asmc::Push();
  pushRdi->op = impl->registers["%rdi"]->get(asmc::QWord);
  pushRdi->size = asmc::QWord;
  pushRdi->logicalLine = impl->logicalLine;
  file.text << pushRdi;

  asmc::Push *pushRcx = new asmc::Push();
  pushRcx->op = impl->registers["%rcx"]->get(asmc::QWord);
  pushRcx->size = asmc::QWord;
  pushRcx->logicalLine = impl->logicalLine;
  file.text << pushRcx;

  asmc::Push *pushRax = new asmc::Push();
  pushRax->op = impl->registers["%rax"]->get(asmc::QWord);
  pushRax->size = asmc::QWord;
  pushRax->logicalLine = impl->logicalLine;
  file.text << pushRax;

  asmc::Mov *movFrom = new asmc::Mov();
  movFrom->from = from;
  movFrom->to = impl->registers["%rsi"]->get(asmc::QWord);
  movFrom->size = asmc::QWord;
  movFrom->logicalLine = impl->logicalLine;
  file.text << movFrom;

  asmc::Mov *movTo = new asmc::Mov();
  movTo->from = to;
  movTo->to = impl->registers["%rdi"]->get(asmc::QWord);
  movTo->size = asmc::QWord;
  movTo->logicalLine = impl->logicalLine;
  file.text << movTo;

  asmc::Mov *movCount = new asmc::Mov();
  movCount->from = "$" + std::to_string(bytes);
  movCount->to = impl->registers["%rcx"]->get(asmc::QWord);
  movCount->size = asmc::QWord;
  movCount->logicalLine = impl->logicalLine;
  file.text << movCount;

  std::string loopLabelStr = "L_" + gen::utils::generateUUID();
  asmc::Label *loopLabel = new asmc::Label();
  loopLabel->label = loopLabelStr;
  loopLabel->logicalLine = impl->logicalLine;
  file.text << loopLabel;

  asmc::Mov *load = new asmc::Mov();
  load->from = '(' + impl->registers["%rsi"]->get(asmc::QWord) + ')';
  load->to = impl->registers["%al"]->get(asmc::Byte);
  load->size = asmc::Byte;
  load->logicalLine = impl->logicalLine;
  file.text << load;

  asmc::Mov *store = new asmc::Mov();
  store->from = impl->registers["%al"]->get(asmc::Byte);
  store->to = '(' + impl->registers["%rdi"]->get(asmc::QWord) + ')';
  store->size = asmc::Byte;
  store->logicalLine = impl->logicalLine;
  file.text << store;

  asmc::Add *incSrc = new asmc::Add();
  incSrc->op1 = "$1";
  incSrc->op2 = impl->registers["%rsi"]->get(asmc::QWord);
  incSrc->size = asmc::QWord;
  incSrc->logicalLine = impl->logicalLine;
  file.text << incSrc;

  asmc::Add *incDst = new asmc::Add();
  incDst->op1 = "$1";
  incDst->op2 = impl->registers["%rdi"]->get(asmc::QWord);
  incDst->size = asmc::QWord;
  incDst->logicalLine = impl->logicalLine;
  file.text << incDst;

  asmc::Sub *dec = new asmc::Sub();
  dec->op1 = "$1";
  dec->op2 = impl->registers["%rcx"]->get(asmc::QWord);
  dec->size = asmc::QWord;
  dec->logicalLine = impl->logicalLine;
  file.text << dec;

  asmc::Cmp *cmp = new asmc::Cmp();
  cmp->from = "$0";
  cmp->to = impl->registers["%rcx"]->get(asmc::QWord);
  cmp->size = asmc::QWord;
  cmp->logicalLine = impl->logicalLine;
  file.text << cmp;

  asmc::Jne *jne = new asmc::Jne();
  jne->to = loopLabelStr;
  jne->logicalLine = impl->logicalLine;
  file.text << jne;

  asmc::Pop *popRax = new asmc::Pop();
  popRax->op = impl->registers["%rax"]->get(asmc::QWord);
  popRax->size = asmc::QWord;
  popRax->logicalLine = impl->logicalLine;
  file.text << popRax;

  asmc::Pop *popRcx = new asmc::Pop();
  popRcx->op = impl->registers["%rcx"]->get(asmc::QWord);
  popRcx->size = asmc::QWord;
  popRcx->logicalLine = impl->logicalLine;
  file.text << popRcx;

  asmc::Pop *popRdi = new asmc::Pop();
  popRdi->op = impl->registers["%rdi"]->get(asmc::QWord);
  popRdi->size = asmc::QWord;
  popRdi->logicalLine = impl->logicalLine;
  file.text << popRdi;

  asmc::Pop *popRsi = new asmc::Pop();
  popRsi->op = impl->registers["%rsi"]->get(asmc::QWord);
  popRsi->size = asmc::QWord;
  popRsi->logicalLine = impl->logicalLine;
  file.text << popRsi;

  return file;
}

asmc::File gen::CodeGenerator::setOffset(std::string to, int offset,
                                         std::string from, asmc::Size size,
                                         asmc::OpType op) {
  asmc::File file;

  asmc::Push *pushRdi = new asmc::Push();
  pushRdi->op = impl->registers["%rdi"]->get(asmc::QWord);
  pushRdi->size = asmc::QWord;
  pushRdi->logicalLine = impl->logicalLine;
  file.text << pushRdi;

  asmc::Push *pushRax = new asmc::Push();
  pushRax->op = impl->registers["%rax"]->get(asmc::QWord);
  pushRax->size = asmc::QWord;
  pushRax->logicalLine = impl->logicalLine;
  file.text << pushRax;

  asmc::Mov *movPtr = new asmc::Mov();
  movPtr->from = to;
  movPtr->to = impl->registers["%rdi"]->get(asmc::QWord);
  movPtr->size = asmc::QWord;
  movPtr->logicalLine = impl->logicalLine;
  file.text << movPtr;

  if (offset != 0) {
    asmc::Add *addOffset = new asmc::Add();
    addOffset->op1 = "$" + std::to_string(offset);
    addOffset->op2 = impl->registers["%rdi"]->get(asmc::QWord);
    addOffset->size = asmc::QWord;
    addOffset->logicalLine = impl->logicalLine;
    file.text << addOffset;
  }

  const auto valueRegister = op == asmc::Float
                                 ? impl->registers["%xmm0"]->get(size)
                                 : impl->registers["%rax"]->get(size);

  asmc::Mov *movVal = new asmc::Mov();
  movVal->from = from;
  movVal->to = valueRegister;
  movVal->size = size;
  movVal->op = op;
  movVal->logicalLine = impl->logicalLine;
  file.text << movVal;

  asmc::Mov *store = new asmc::Mov();
  store->from = valueRegister;
  store->to = '(' + impl->registers["%rdi"]->get(asmc::QWord) + ')';
  store->size = size;
  store->op = op;
  store->logicalLine = impl->logicalLine;
  file.text << store;

  asmc::Pop *popRax = new asmc::Pop();
  popRax->op = impl->registers["%rax"]->get(asmc::QWord);
  popRax->size = asmc::QWord;
  popRax->logicalLine = impl->logicalLine;
  file.text << popRax;

  asmc::Pop *popRdi = new asmc::Pop();
  popRdi->op = impl->registers["%rdi"]->get(asmc::QWord);
  popRdi->size = asmc::QWord;
  popRdi->logicalLine = impl->logicalLine;
  file.text << popRdi;

  return file;
}

bool gen::CodeGenerator::whenSatisfied(const ast::When &when) {
  auto evalPred = [this](const ast::WhenPredicat &pred) -> bool {
    if (pred.op == ast::WhenOperator::IS && pred.ident == "primitive") {
      bool isPrim = (!pred.typeName.empty() && pred.typeName.front() == '&') ||
                    parse::PRIMITIVE_TYPES.find(pred.typeName) !=
                        parse::PRIMITIVE_TYPES.end() ||
                    isEncodedFunctionPointerTypeName(pred.typeName);
      if (!pred.negated && !isPrim)
        return false;
      if (pred.negated && isPrim)
        return false;
      return true;
    } else if (pred.op == ast::WhenOperator::IS && pred.ident == "unique") {
      bool isUnique = false;
      gen::Type **type = impl->typeList[pred.typeName];
      if (type != nullptr) {
        isUnique = (*type)->uniqueType;
      }
      if (!pred.negated && !isUnique)
        return false;
      if (pred.negated && isUnique)
        return false;
      return true;
    } else if (pred.op == ast::WhenOperator::IS) {
      // usize is the sized alias of adr, so the two names satisfy each
      // other's type predicates just as they are mutually assignable.
      // The bare comparison covers constraint idents that kept their
      // written spelling (synthesized functions the resolution walk
      // never visited).
      auto equal = pred.typeName == pred.ident ||
                   moduleid::bareTypeName(pred.typeName) ==
                       moduleid::bareTypeName(pred.ident) ||
                   (pred.ident == "adr" && pred.typeName == "usize");
      if (!pred.negated && !equal)
        return false;
      if (pred.negated && equal)
        return false;
      return true;
    } else if (pred.op == ast::WhenOperator::SIGNS) {
      gen::Type **type = impl->typeList[pred.typeName];
      gen::Type **target = impl->typeList[pred.ident];
      auto *cl = type ? dynamic_cast<gen::Class *>(*type) : nullptr;
      auto *base = target ? dynamic_cast<gen::Class *>(*target) : nullptr;
      for (auto *parent = cl ? cl->parent : nullptr; parent;
           parent = parent->parent) {
        if (parent == base)
          return !pred.negated;
      }
      return pred.negated;
    } else if (pred.op == ast::WhenOperator::HAS) {
      gen::Type **type = impl->typeList[pred.typeName];
      auto has = false;
      if (type != nullptr) {
        gen::Class *cl = dynamic_cast<gen::Class *>(*type);
        if (cl != nullptr) {
          has = cl->publicNameTable[pred.ident] != nullptr;
        }
      }
      if (!pred.negated && !has)
        return false;
      if (pred.negated && has)
        return false;
      return true;
    }
    return false;
  };

  if (when.predicates.empty())
    return true;
  bool result = evalPred(when.predicates[0]);
  for (size_t i = 1; i < when.predicates.size(); ++i) {
    bool cur = evalPred(when.predicates[i]);
    auto join = when.predicates[i - 1].join;
    if (join == ast::WhenJoiner::AND)
      result = result && cur;
    else
      result = result || cur;
  }
  return result;
}

bool gen::CodeGenerator::validateLoanAssignment(gen::Expr expr,
                                                const gen::Symbol &sym) {
  // Direct stack construction is retained by the enclosing function's typed
  // cleanup registry, so references to those frame slots may cross lexical
  // block boundaries within that function.
  if (expr.storageOrigin == StorageOrigin::Stack)
    return true;
  if (sym.loanProvenance != gen::LoanProvenance::Lexical ||
      parse::PRIMITIVE_TYPES.count(expr.type) != 0 || expr.owned ||
      expr.loanProvenance != gen::LoanProvenance::Lexical)
    return true;

  auto *scope = gen::scope::ScopeManager::getInstance();

  if (!scope->contains(expr.loanScope, sym.declarationScope)) {
    this->alert(
        "Loan of type `" + expr.type +
            "` cannot escape into the longer-lived variable `" + sym.symbol +
            "` please consider selling or copying the refrence ScopeID: Symbol",
        true, __FILE__, __LINE__);
    return false;
  };
  return true;
};
