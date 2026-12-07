#pragma once
#include <array>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

#include "ASM.hpp"
#include "CodeGenerator/Types.hpp"

namespace gen::utils {
bool searchSymbol(gen::Symbol sym, std::string str);
// The canonical sized integer type a name denotes (int -> i32, long ->
// i64, adr -> usize, ...), or "" when the name is not an integer type.
std::string integerTypeAlias(const std::string &name);
bool isIntegerTypeName(const std::string &name);
bool isUnsignedIntegerTypeName(const std::string &name);
int sizeToInt(asmc::Size size);
int alignTo(int value, int alignment);
asmc::Size toSize(size_t size);

bool compareFunc(const ast::Function &F, const std::string &input);
ast::Statement *extract(std::string ident, ast::Statement *stmt,
                        std::string id);
ast::Statement *extract(std::string ident, ast::Statement *stmt);
std::vector<ast::Statement *> extractAll(std::string ident,
                                         ast::Statement *stmt, std::string id);
ast::Sequence *extractAllFunctions(ast::Statement *stmt);
ast::Sequence *extractAllFunctions(ast::Statement *stmt,
                                   const std::string &prefix);
ast::Sequence *extractAllDeclarations(ast::Statement *stmt);
ast::Sequence *copyAllFunctionShells(ast::Statement *stmt);
void shellStatement(ast::Statement *stmt);
std::string getLibPath(std::string lib);
std::string generateUUID();

using GenericNameConstruct = std::tuple<std::string, std::vector<std::string>>;

std::tuple<std::string, std::vector<std::string>>
parseGenericName(const std::string &name, CodeGenerator &generator);

// True when a type name is an encoded flex (function-pointer) type:
// `Ret~Arg1__af_fp_arg__Arg2~`. The separators are the '~' characters
// at angle-bracket depth 0 -- a templated return or argument type
// (task<int>, vector<int>) carries its own brackets, so a plain
// "contains '~' but no '<'" test misses exactly those flex types.
bool isEncodedFunctionPointerTypeName(const std::string &name);

// Render source text as the compiler instantiated it: every template
// parameter name in `genericMap` is replaced by its concrete type.
// Replacement is textual and word-boundary based (longest parameter
// names first, so `T` cannot clobber `T2`); it deliberately does not
// re-print the AST, so the user's own formatting is preserved. Used
// only for diagnostic rendering — never for code generation.
std::string substituteTemplateTypes(
    const std::string &text,
    const std::unordered_map<std::string, std::string> &genericMap);

// "template `Name` with types `A, B`" (or just "template `Name`" when
// the type list is empty): the human-readable description of one
// instantiation, shared by every diagnostic that reports one.
std::string describeInstantiation(const std::string &name,
                                  const std::vector<std::string> &types);

template <typename T> std::string toString(const T &value) {
  std::stringstream ss;
  ss << value;
  return ss.str();
}

template <typename... Args> std::string format(std::string fmt, Args... args) {
  std::array<std::string, sizeof...(Args)> argStrings = {toString(args)...};
  std::stringstream result;
  std::size_t argIndex = 0;

  for (std::size_t i = 0; i < fmt.size(); ++i) {
    if (fmt[i] == '{' && i + 1 < fmt.size() && fmt[i + 1] == '}') {
      if (argIndex >= argStrings.size()) {
        throw std::runtime_error(
            "Not enough arguments provided to format string");
      }
      result << argStrings[argIndex++];
      i++; // Skip the '}' character
    } else {
      result << fmt[i];
    }
  }

  if (argIndex < argStrings.size()) {
    throw std::runtime_error("Too many arguments provided to format string");
  }

  return result.str();
}
}; // namespace gen::utils
