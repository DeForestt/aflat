#include "CodeGenerator/Utils.hpp"

#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <unordered_map>

#include "CodeGenerator/CodeGenerator.hpp"
#include "CodeGenerator/IntTypes.hpp"
#include "CodeGenerator/TargetInfo.hpp"
#include "ModuleId.hpp"

using namespace gen::utils;

void gen::utils::shellStatement(ast::Statement *stmt) {
  if (dynamic_cast<ast::Sequence *>(stmt)) {
    ast::Sequence *seq = dynamic_cast<ast::Sequence *>(stmt);
    shellStatement(seq->Statement1);
    shellStatement(seq->Statement2);
  } else if (dynamic_cast<ast::Function *>(stmt)) {
    ast::Function *func = dynamic_cast<ast::Function *>(stmt);
    // delete func->statement;
    // func->statement = nullptr;
    func->hidden = true;
  }
}

std::string gen::utils::integerTypeAlias(const std::string &name) {
  if (name == "char" || name == "i8")
    return "i8";
  if (name == "short" || name == "i16")
    return "i16";
  if (name == "int" || name == "i32")
    return "i32";
  if (name == "long" || name == "i64")
    return "i64";
  if (name == "byte" || name == "u8")
    return "u8";
  if (name == "u16")
    return "u16";
  if (name == "u32")
    return "u32";
  if (name == "u64")
    return "u64";
  if (name == "adr" || name == "usize")
    return "usize";
  if (name == "isize")
    return "isize";
  return "";
}

namespace {

gen::utils::IntTypeInfo makeIntTypeInfo(const std::string &canonical,
                                        int widthBytes, bool isSigned) {
  gen::utils::IntTypeInfo info;
  info.canonical = canonical;
  info.widthBytes = widthBytes;
  info.isSigned = isSigned;
  info.minSigned = 0;
  info.maxUnsigned = 0;
  if (isSigned) {
    info.minSigned = widthBytes >= 8
                         ? INT64_MIN
                         : -(std::int64_t(1) << (widthBytes * 8 - 1));
  } else {
    info.maxUnsigned = widthBytes >= 8
                           ? UINT64_MAX
                           : ((std::uint64_t(1) << (widthBytes * 8)) - 1);
  }
  return info;
}

const std::unordered_map<std::string, gen::utils::IntTypeInfo> &intTypeTable() {
  static const std::unordered_map<std::string, gen::utils::IntTypeInfo> table =
      [] {
        const int pointerWidth = gen::currentTarget().pointerWidthBytes;
        std::unordered_map<std::string, gen::utils::IntTypeInfo> entries;
        entries.emplace("i8", makeIntTypeInfo("i8", 1, true));
        entries.emplace("i16", makeIntTypeInfo("i16", 2, true));
        entries.emplace("i32", makeIntTypeInfo("i32", 4, true));
        entries.emplace("i64", makeIntTypeInfo("i64", 8, true));
        entries.emplace("isize", makeIntTypeInfo("isize", pointerWidth, true));
        entries.emplace("u8", makeIntTypeInfo("u8", 1, false));
        entries.emplace("u16", makeIntTypeInfo("u16", 2, false));
        entries.emplace("u32", makeIntTypeInfo("u32", 4, false));
        entries.emplace("u64", makeIntTypeInfo("u64", 8, false));
        entries.emplace("usize", makeIntTypeInfo("usize", pointerWidth, false));
        return entries;
      }();
  return table;
}

} // namespace

const gen::utils::IntTypeInfo *
gen::utils::intTypeInfo(const std::string &name) {
  const std::string canonical = integerTypeAlias(name);
  if (canonical.empty())
    return nullptr;
  const auto &table = intTypeTable();
  const auto it = table.find(canonical);
  return it == table.end() ? nullptr : &it->second;
}

std::int64_t gen::utils::intTypeMin(const IntTypeInfo &info) {
  return info.isSigned ? info.minSigned : 0;
}

std::uint64_t gen::utils::intTypeMax(const IntTypeInfo &info) {
  if (!info.isSigned)
    return info.maxUnsigned;
  if (info.widthBytes >= 8)
    return static_cast<std::uint64_t>(INT64_MAX);
  return static_cast<std::uint64_t>(
      (std::int64_t(1) << (info.widthBytes * 8 - 1)) - 1);
}

bool gen::utils::isIntegerTypeName(const std::string &name) {
  return intTypeInfo(name) != nullptr;
}

bool gen::utils::isUnsignedIntegerTypeName(const std::string &name) {
  const IntTypeInfo *info = intTypeInfo(name);
  return info != nullptr && !info->isSigned;
}

int gen::utils::sizeToInt(asmc::Size size) {
  switch (size) {
  case asmc::Size::Byte:
    return 1;
  case asmc::Size::Word:
    return 2;
  case asmc::Size::DWord:
    return 4;
  case asmc::Size::QWord:
    return 8;
  default:
    return 0;
  }
}

int gen::utils::alignTo(int value, int alignment) {
  if (alignment <= 1)
    return value;
  return ((value + alignment - 1) / alignment) * alignment;
}

asmc::Size gen::utils::toSize(size_t size) {
  switch (size) {
  case 1:
    return asmc::Size::Byte;
  case 2:
    return asmc::Size::Word;
  case 4:
    return asmc::Size::DWord;
  case 8:
    return asmc::Size::QWord;
  default:
    return asmc::Size::AUTO;
  }
}

bool gen::utils::searchSymbol(gen::Symbol sym, std::string str) {
  if (sym.symbol == str)
    return true;
  else
    return false;
}

bool gen::utils::compareFunc(const ast::Function &F, const std::string &input) {
  if (input == F.ident.ident) {
    return true;
  }
  return false;
}

ast::Statement *gen::utils::extract(std::string ident, ast::Statement *stmt) {
  return extract(ident, stmt, "");
}

ast::Statement *gen::utils::extract(std::string ident, ast::Statement *stmt,
                                    std::string id) {
  // traverse the statement tree and return the statement with the ident
  if (stmt == nullptr)
    return nullptr;
  if (dynamic_cast<ast::Sequence *>(stmt) != nullptr) {
    ast::Sequence *seq = dynamic_cast<ast::Sequence *>(stmt);
    ast::Statement *temp = extract(ident, seq->Statement1, id);
    if (ident != "*" && temp != nullptr) {
      return temp;
    } else if (ident != "*") {
      return extract(ident, seq->Statement2, id);
    } else {
      extract(ident, seq->Statement2, id);
    }
  } else if (dynamic_cast<ast::Class *>(stmt)) {
    ast::Class *cls = dynamic_cast<ast::Class *>(stmt);
    if (cls->ident.ident == ident) {
      auto *copy = dynamic_cast<ast::Class *>(ast::deepCopy(cls));
      if (copy == nullptr)
        return nullptr;
      if (copy->genericTypes.size() == 0) {
        shellStatement(copy->statement);
        copy->includer = true;
      }
      return copy;
    }
  } else if (dynamic_cast<ast::Enum *>(stmt)) {
    ast::Enum *enm = dynamic_cast<ast::Enum *>(stmt);
    if (enm->Ident == ident) {
      return stmt;
    }
  } else if (dynamic_cast<ast::Transform *>(stmt)) {
    ast::Transform *trans = dynamic_cast<ast::Transform *>(stmt);
    ast::Transform *t = dynamic_cast<ast::Transform *>(ast::deepCopy(trans));
    if (t == nullptr)
      return nullptr;
    t->locked = false;
    if (t->ident == ident) {
      return t;
    }
  } else if (dynamic_cast<ast::Function *>(stmt)) {
    ast::Function *func = dynamic_cast<ast::Function *>(stmt);
    if (func->ident.ident == ident || ident == "*") {
      auto *copy =
          new ast::Function(*func, func->locked, !func->genericTypes.empty());
      copy->ident.ident = id + '.' + copy->ident.ident;
      if (copy->scope != ast::Export)
        copy->locked = true;
      return copy;
    }
  } else
    stmt->locked = true;
  if (ident == "*") {
    return stmt;
  };
  return nullptr;
}

std::vector<ast::Statement *> gen::utils::extractAll(std::string ident,
                                                     ast::Statement *stmt,
                                                     std::string id) {
  std::vector<ast::Statement *> results;
  // traverse the statement tree and return all statements with the ident
  if (stmt == nullptr)
    return results;
  if (dynamic_cast<ast::Sequence *>(stmt) != nullptr) {
    ast::Sequence *seq = dynamic_cast<ast::Sequence *>(stmt);
    auto temp1 = extractAll(ident, seq->Statement1, id);
    results.insert(results.end(), temp1.begin(), temp1.end());
    auto temp2 = extractAll(ident, seq->Statement2, id);
    results.insert(results.end(), temp2.begin(), temp2.end());
  } else if (dynamic_cast<ast::Function *>(stmt)) {
    ast::Function *func = dynamic_cast<ast::Function *>(stmt);
    if (func->ident.ident == ident) {
      auto *copy =
          new ast::Function(*func, func->locked, !func->genericTypes.empty());
      copy->ident.ident = id + '.' + copy->ident.ident;
      if (copy->scope != ast::Export)
        copy->locked = true;
      results.push_back(copy);
    }
  } else if (dynamic_cast<ast::Class *>(stmt)) {
    ast::Class *cls = dynamic_cast<ast::Class *>(stmt);
    if (cls->ident.ident == ident) {
      auto *copy = dynamic_cast<ast::Class *>(ast::deepCopy(cls));
      if (copy == nullptr)
        return results;
      if (copy->genericTypes.size() == 0) {
        shellStatement(copy->statement);
        copy->includer = true;
      }
      results.push_back(copy);
    }
  } else if (dynamic_cast<ast::Enum *>(stmt)) {
    ast::Enum *enm = dynamic_cast<ast::Enum *>(stmt);
    if (enm->Ident == ident) {
      results.push_back(stmt);
    }
  } else if (dynamic_cast<ast::Transform *>(stmt)) {
    ast::Transform *trans = dynamic_cast<ast::Transform *>(stmt);
    ast::Transform *t = dynamic_cast<ast::Transform *>(ast::deepCopy(trans));
    if (t == nullptr)
      return results;
    t->locked = false;
    if (t->ident == ident) {
      results.push_back(t);
    }
  }
  return results;
}

ast::Sequence *gen::utils::extractAllFunctions(ast::Statement *stmt) {
  return extractAllFunctions(stmt, "");
}

ast::Sequence *gen::utils::extractAllFunctions(ast::Statement *stmt,
                                               const std::string &prefix) {
  // recursively traverse the statement tree and return a new tree with all the
  // functions
  if (stmt == nullptr)
    return nullptr;
  if (dynamic_cast<ast::Sequence *>(stmt) != nullptr) {
    ast::Sequence *seq = dynamic_cast<ast::Sequence *>(stmt);
    ast::Statement *temp = extractAllFunctions(seq->Statement1, prefix);
    if (temp != nullptr) {
      auto sequence = new ast::Sequence();
      sequence->Statement1 = temp;
      sequence->Statement2 = extractAllFunctions(seq->Statement2, prefix);
      return sequence;
    } else {
      return extractAllFunctions(seq->Statement2, prefix);
    }
  } else if (dynamic_cast<ast::Function *>(stmt)) {
    ast::Function *func = dynamic_cast<ast::Function *>(stmt);
    auto f = new ast::Function(*func, false);
    f->locked = false;
    f->useType = f->type;
    f->hidden = false;
    if (!prefix.empty())
      f->ident.ident = prefix + '.' + f->ident.ident;
    auto sequence = new ast::Sequence();
    sequence->Statement1 = f;
    sequence->Statement2 = nullptr;
    return sequence;
  }
  return nullptr;
}

ast::Sequence *gen::utils::copyAllFunctionShells(ast::Statement *stmt) {
  if (stmt == nullptr)
    return nullptr;
  if (dynamic_cast<ast::Sequence *>(stmt) != nullptr) {
    ast::Sequence *seq = dynamic_cast<ast::Sequence *>(stmt);
    ast::Statement *temp = copyAllFunctionShells(seq->Statement1);
    if (temp != nullptr) {
      auto sequence = new ast::Sequence();
      sequence->Statement1 = temp;
      sequence->Statement2 = copyAllFunctionShells(seq->Statement2);
      return sequence;
    } else {
      return copyAllFunctionShells(seq->Statement2);
    }
  } else if (dynamic_cast<ast::Function *>(stmt)) {
    ast::Function *func = dynamic_cast<ast::Function *>(stmt);
    auto sequence = new ast::Sequence();
    auto f = new ast::Function(*func, false, false);
    f->locked = false;
    f->useType = f->type;
    sequence->Statement1 = f;
    sequence->Statement2 = nullptr;
    return sequence;
  }
  return nullptr;
}

ast::Sequence *gen::utils::extractAllDeclarations(ast::Statement *stmt) {
  // recursively traverse the statement tree and return a new tree with all the
  // declarations
  if (stmt == nullptr)
    return nullptr;
  if (dynamic_cast<ast::Sequence *>(stmt) != nullptr) {
    ast::Sequence *seq = dynamic_cast<ast::Sequence *>(stmt);
    ast::Statement *temp = extractAllDeclarations(seq->Statement1);
    if (temp != nullptr) {
      auto sequence = new ast::Sequence();
      sequence->Statement1 = temp;
      sequence->Statement2 = extractAllDeclarations(seq->Statement2);
      return sequence;
    } else {
      return extractAllDeclarations(seq->Statement2);
    }
  } else if (dynamic_cast<ast::DecAssign *>(stmt)) {
    ast::DecAssign *dec = dynamic_cast<ast::DecAssign *>(stmt);
    auto dec2 = new ast::DecAssign(*dec);
    dec2->locked = false;
    auto sequence = new ast::Sequence();
    sequence->Statement1 = dec2;
    sequence->Statement2 = nullptr;
    return sequence;
  } else if (dynamic_cast<ast::Declare *>(stmt)) {
    ast::Declare *dec = dynamic_cast<ast::Declare *>(stmt);
    ast::Declare *dec2 = new ast::Declare(*dec);
    dec2->locked = false;
    auto sequence = new ast::Sequence();
    sequence->Statement1 = dec2;
    sequence->Statement2 = nullptr;
    return sequence;
  }
  return nullptr;
}

std::string gen::utils::getLibPath(std::string lib) {
  char result[200];
  ssize_t count = readlink("/proc/self/exe", result, 200);
  std::string filename = std::string(result, (count > 0) ? count : 0);
  std::string exepath = filename.substr(0, filename.find_last_of("/"));
  std::string libPath = exepath.substr(0, exepath.find_last_of("/")) +
                        "/libraries/std/" + lib + "/";
  return libPath;
}

std::string gen::utils::generateUUID() {
  std::string uuid;
  for (int i = 0; i < 16; i++) {
    uuid += std::to_string(rand() % 10);
  }
  return uuid;
}

bool gen::utils::isEncodedFunctionPointerTypeName(const std::string &name) {
  int genericDepth = 0;
  int separatorCount = 0;
  for (const char c : name) {
    if (c == '<') {
      ++genericDepth;
    } else if (c == '>' && genericDepth > 0) {
      --genericDepth;
    } else if (c == '~' && genericDepth == 0) {
      ++separatorCount;
    }
  }
  return separatorCount >= 2;
}

std::tuple<std::string, std::vector<std::string>>
gen::utils::parseGenericName(const std::string &name,
                             CodeGenerator &generator) {
  std::string base;
  std::vector<std::string> actualTypes;

  auto lt_pos = name.find('<');
  if (lt_pos == std::string::npos) {
    // No generics
    return {name, actualTypes};
  }

  base = name.substr(0, lt_pos);

  auto gt_pos = name.rfind('>');
  if (gt_pos == std::string::npos || gt_pos <= lt_pos) {
    generator.alert("Invalid generic type syntax in " + name, true, __FILE__,
                    __LINE__);
    return {base, actualTypes};
  }

  // Extract substring between < and >
  std::string inner = name.substr(lt_pos + 1, gt_pos - lt_pos - 1);

  // Parse inner parameters respecting nesting
  int depth = 0;
  bool inFunctionPointer = false;
  std::string current;

  for (char c : inner) {
    if (c == '~') {
      inFunctionPointer = !inFunctionPointer;
      current += c;
    } else if (c == '<') {
      depth++;
      current += c;
    } else if (c == '>') {
      if (depth == 0) {
        generator.alert("Mismatched '>' in " + name, true, __FILE__, __LINE__);
        return {base, actualTypes};
      }
      depth--;
      current += c;
    } else if (c == ',' && depth == 0 && !inFunctionPointer) {
      // Split at top-level commas
      size_t start = current.find_first_not_of(" \t");
      size_t end = current.find_last_not_of(" \t");
      if (start != std::string::npos) {
        actualTypes.push_back(current.substr(start, end - start + 1));
      }
      current.clear();
    } else {
      current += c;
    }
  }

  // Add last type
  size_t start = current.find_first_not_of(" \t");
  size_t end = current.find_last_not_of(" \t");
  if (start != std::string::npos) {
    actualTypes.push_back(current.substr(start, end - start + 1));
  }

  if (depth != 0) {
    generator.alert("Unbalanced '<' and '>' in " + name, true, __FILE__,
                    __LINE__);
    return {base, actualTypes};
  }

  return {base, actualTypes};
}

std::string gen::utils::substituteTemplateTypes(
    const std::string &text,
    const std::unordered_map<std::string, std::string> &genericMap) {
  if (text.empty() || genericMap.empty())
    return text;
  std::vector<std::pair<std::string, std::string>> subs(genericMap.begin(),
                                                        genericMap.end());
  std::sort(subs.begin(), subs.end(), [](const auto &a, const auto &b) {
    return a.first.size() > b.first.size();
  });
  auto isWordChar = [](char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
  };
  std::string out;
  out.reserve(text.size());
  size_t i = 0;
  while (i < text.size()) {
    bool replaced = false;
    if (isWordChar(text[i]) && (i == 0 || !isWordChar(text[i - 1]))) {
      for (const auto &[param, concrete] : subs) {
        if (param.empty())
          continue;
        if (text.compare(i, param.size(), param) == 0 &&
            (i + param.size() >= text.size() ||
             !isWordChar(text[i + param.size()]))) {
          out += concrete;
          i += param.size();
          replaced = true;
          break;
        }
      }
    }
    if (!replaced) {
      out += text[i];
      ++i;
    }
  }
  return out;
}

std::string
gen::utils::describeInstantiation(const std::string &name,
                                  const std::vector<std::string> &types) {
  // Diagnostics display bare names; the qualified identity is an
  // internal spelling.
  std::string description = "template `" + moduleid::bareClassName(name) + "`";
  if (!types.empty()) {
    description += " with types `";
    for (size_t i = 0; i < types.size(); ++i) {
      if (i > 0)
        description += ", ";
      description += moduleid::bareTypeName(types[i]);
    }
    description += "`";
  }
  return description;
}
