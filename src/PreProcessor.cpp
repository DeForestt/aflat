#include "PreProcessor.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <numeric>
#include <sstream>

#include "Exceptions.hpp"

// helper functons

std::string slice(std::string &str) {
  bool inDoubleQuote = false;
  bool inSingleQuote = false;
  bool escaped = false;

  for (size_t i = 0; i + 1 < str.size(); ++i) {
    char c = str[i];

    if (escaped) {
      escaped = false;
      continue;
    }

    if (c == '\\') {
      escaped = true;
      continue;
    }

    if (!inSingleQuote && c == '"') {
      inDoubleQuote = !inDoubleQuote;
      continue;
    }

    if (!inDoubleQuote && c == '\'') {
      inSingleQuote = !inSingleQuote;
      continue;
    }

    if (!inDoubleQuote && !inSingleQuote && c == '/' && str[i + 1] == '/') {
      str = str.substr(0, i);
      break;
    }
  }
  return str;
}

std::string trim(std::string str) {
  // remove trailing white space
  while (!str.empty() && std::isspace(str.back()))
    str.pop_back();

  // return residue after leading white space
  std::size_t pos = 0;
  while (pos < str.size() && std::isspace(str[pos]))
    ++pos;
  return str.substr(pos);
}

static bool findBlockCommentStart(const std::string &line, size_t &index) {
  bool inDoubleQuote = false;
  bool inSingleQuote = false;
  bool escaped = false;

  for (size_t i = 0; i + 1 < line.size(); ++i) {
    char c = line[i];

    if (escaped) {
      escaped = false;
      continue;
    }

    if (c == '\\') {
      escaped = true;
      continue;
    }

    if (!inSingleQuote && c == '"') {
      inDoubleQuote = !inDoubleQuote;
      continue;
    }

    if (!inDoubleQuote && c == '\'') {
      inSingleQuote = !inSingleQuote;
      continue;
    }

    if (!inDoubleQuote && !inSingleQuote && c == '/' && line[i + 1] == '*') {
      index = i;
      return true;
    }
  }

  return false;
}

// Definition
bool Definition::compair(const Definition &def, const std::string &str) {
  return def.name == str;
};

// PreProcessor

PreProcessor::PreProcessor() {
  auto cwd = std::filesystem::current_path();
  this->root = cwd.string();
  this->definitions.foo = Definition::compair;
}

PreProcessor::~PreProcessor() {
  // dtor
}

const std::vector<std::string> &PreProcessor::getIncludes() const {
  return includes;
}

const std::vector<std::string> &PreProcessor::getEmbeds() const {
  return embeds;
}

std::string PreProcessor::LoadEmbed(const std::string &path) {
  namespace fs = std::filesystem;
  fs::path resolved = fs::path(path);
  if (resolved.is_relative())
    resolved = fs::path(this->root) / resolved;
  resolved = fs::absolute(resolved).lexically_normal();

  std::ifstream input(resolved, std::ios::binary);
  if (!input.is_open())
    throw err::Exception(".embed file does not exist: " + resolved.string() +
                         " (from \"" + path + "\")");
  std::string content((std::istreambuf_iterator<char>(input)),
                      std::istreambuf_iterator<char>());
  if (input.bad())
    throw err::Exception(".embed file could not be read: " + resolved.string() +
                         " (from \"" + path + "\")");
  if (content.find('\0') != std::string::npos)
    throw err::Exception(".embed file contains a NUL byte: " +
                         resolved.string() + " (from \"" + path + "\")");

  if (std::find(this->embeds.begin(), this->embeds.end(), resolved.string()) ==
      this->embeds.end())
    this->embeds.push_back(resolved.string());

  // Form the literal's source text. The scanner stores escape sequences
  // pre-escaped and the assembler emitter copies a backslash and the
  // character after it verbatim, so the file bytes are escaped here, in
  // a single pass: backslashes first (each becomes a doubled pair, so
  // inserted escapes are never re-processed), then CR and LF become the
  // two-character sequences \r and \n -- a real newline in the spliced
  // text would break the line the literal sits on. Quotes must be
  // escaped or they would terminate the literal early, and tabs must be
  // escaped because the scanner drops raw tab characters from strings.
  std::string literal = "\"";
  for (char raw : content) {
    switch (raw) {
    case '\\':
      literal += "\\\\";
      break;
    case '\r':
      literal += "\\r";
      break;
    case '\n':
      literal += "\\n";
      break;
    case '"':
      literal += "\\\"";
      break;
    case '\t':
      literal += "\\t";
      break;
    default:
      literal += raw;
      break;
    }
  }
  literal += '"';
  return literal;
}

std::string PreProcessor::ExpandEmbeds(const std::string &code) {
  enum class State {
    Normal,
    DoubleQuote,
    SingleQuote,
    Backtick,
    RawString,
    LineComment,
    BlockComment
  };

  std::string output;
  output.reserve(code.size());
  State state = State::Normal;
  bool escaped = false;

  for (size_t i = 0; i < code.size(); ++i) {
    char c = code[i];
    char next = (i + 1 < code.size()) ? code[i + 1] : '\0';

    switch (state) {
    case State::Normal: {
      if (c == '/' && next == '/') {
        output += c;
        output += next;
        ++i;
        state = State::LineComment;
        continue;
      }
      if (c == '/' && next == '*') {
        output += c;
        output += next;
        ++i;
        state = State::BlockComment;
        continue;
      }
      if (c == '"') {
        state = State::DoubleQuote;
        output += c;
        continue;
      }
      if (c == '\'') {
        state = State::SingleQuote;
        output += c;
        continue;
      }
      if (c == '`') {
        state = State::Backtick;
        output += c;
        continue;
      }
      if (c == '~') {
        state = State::RawString;
        output += c;
        continue;
      }
      // A directive is `.embed` at a token boundary, followed by
      // whitespace and a quoted path. Anything else that merely starts
      // with the same characters (a member named `embed`, say) is left
      // for the parser.
      if (c == '.' && code.compare(i, 6, ".embed") == 0 &&
          (i == 0 || !(std::isalnum(static_cast<unsigned char>(code[i - 1])) ||
                       code[i - 1] == '_' || code[i - 1] == '.'))) {
        size_t pathStart = i + 6;
        if (pathStart < code.size() &&
            !(std::isalnum(static_cast<unsigned char>(code[pathStart])) ||
              code[pathStart] == '_')) {
          while (pathStart < code.size() &&
                 (code[pathStart] == ' ' || code[pathStart] == '\t'))
            ++pathStart;
          if (pathStart < code.size() && code[pathStart] == '"') {
            std::string path;
            size_t pathEnd = pathStart + 1;
            bool closed = false;
            for (; pathEnd < code.size() && code[pathEnd] != '\n'; ++pathEnd) {
              char pc = code[pathEnd];
              if (pc == '\\' && pathEnd + 1 < code.size() &&
                  code[pathEnd + 1] != '\n') {
                char escapedChar = code[++pathEnd];
                if (escapedChar == '"' || escapedChar == '\\')
                  path += escapedChar;
                else {
                  path += '\\';
                  path += escapedChar;
                }
                continue;
              }
              if (pc == '"') {
                closed = true;
                break;
              }
              path += pc;
            }
            if (!closed)
              throw err::Exception(
                  ".embed requires a terminated quoted file path");
            output += this->LoadEmbed(path);
            i = pathEnd;
            continue;
          }
        }
      }
      output += c;
      continue;
    }
    case State::DoubleQuote:
    case State::SingleQuote:
    case State::Backtick: {
      output += c;
      char terminator = state == State::DoubleQuote   ? '"'
                        : state == State::SingleQuote ? '\''
                                                      : '`';
      if (escaped)
        escaped = false;
      else if (c == '\\')
        escaped = true;
      else if (c == terminator)
        state = State::Normal;
      continue;
    }
    case State::RawString:
      output += c;
      if (c == '~')
        state = State::Normal;
      continue;
    case State::LineComment:
      output += c;
      if (c == '\n')
        state = State::Normal;
      continue;
    case State::BlockComment:
      output += c;
      if (c == '*' && next == '/') {
        output += next;
        ++i;
        state = State::Normal;
      }
      continue;
    }
  }
  return output;
}

std::string PreProcessor::PreProcess(std::string code, std::string libPath,
                                     const std::string &currDir) {
  std::string output;
  std::string prevRoot = this->root;
  if (!currDir.empty())
    this->root = currDir;

  // `.embed` directives are expanded before the line-oriented passes:
  // the expansion needs whole-source string/comment state, and the
  // passes below only ever see the ordinary literal it produces.
  code = this->ExpandEmbeds(code);

  // loop through each line of code
  std::stringstream input_stringstream(code);
  std::string line;

  while (getline(input_stringstream, line, '\n')) {
    // Ignore multiline comments
    size_t blockStart = 0;
    if (findBlockCommentStart(line, blockStart)) {
      std::string prefix = line.substr(0, blockStart);
      std::string commentTail = line.substr(blockStart + 2);

      while (commentTail.find("*/") == std::string::npos) {
        getline(input_stringstream, line, '\n');
        output += '\n';
        commentTail = line;
      }
      line = prefix + commentTail.substr(commentTail.find("*/") + 2);
    }

    line = trim(line);

    // Removes comments
    slice(line);

    this->ReplaceDefined(line);

    if (line.substr(0, 6) == ".needs") {
      // include a file
      output += this->Include(line, libPath);
    } else if (line.substr(0, 5) == ".root") {
      // changes the root directory
      auto startPos = line.find_first_of('\"') + 1;
      auto endPos = line.find_last_of('\"');
      root = line.substr(startPos, endPos - startPos);
    } else if (line.substr(0, 4) == ".def") {
      // create a definition
      this->Define(line);
    } else {
      line = line + '\n';
      output += line;
    };
  }

  // write the output to a file
  if (this->debug) {
    std::ofstream outfile;
    outfile.open("output.af");
    outfile << output;
    outfile.close();
  }
  if (!currDir.empty())
    this->root = prevRoot;
  return output;
}

/* includes an external file */
std::string PreProcessor::Include(std::string line, std::string libPath) {
  std::string output;
  std::string path;
  // check if the line has quotes
  if (line.find("\"") != std::string::npos) {
    // get the file name
    auto startPos = line.find_first_of('\"') + 1;
    auto endPos = line.find_last_of('\"');
    auto relpath = line.substr(startPos, endPos - startPos);
    // check if relative path starts with a '/'
    if (relpath[0] != '/') {
      relpath = "/" + relpath;
    }
    if (relpath.find(".gs") == std::string::npos) {
      relpath += ".gs";
    }
    path = (std::filesystem::path(this->root) / relpath)
               .lexically_normal()
               .string();
  } else if (line.find("<") != std::string::npos) {
    // get the file name
    auto startPos = line.find_first_of('<') + 1;
    auto endPos = line.find_last_of('>');
    auto relpath = line.substr(startPos, endPos - startPos);
    // check if the file ends with .gs
    if (relpath.find(".gs") == std::string::npos) {
      relpath += ".gs";
    }
    path =
        (std::filesystem::path(libPath) / relpath).lexically_normal().string();
  }
  // check if the file exists
  if (std::filesystem::exists(path)) {
    std::fstream f(path, std::fstream::in);
    std::string content;
    std::getline(f, content, '\0');
    output += content;
    // remove all new lines from output
    std::string cleanPut;
    if (std::find(this->includes.begin(), this->includes.end(), path) ==
        this->includes.end()) {
      this->includes.push_back(path);
      if (this->debug) {
        auto included = this->PreProcess(
            output, libPath,
            std::filesystem::path(path).parent_path().string());
        return '\x1e' + included + '\x1f';
      }
      output = this->PreProcess(
          output, libPath, std::filesystem::path(path).parent_path().string());
      output.reserve(output.size());
      cleanPut = std::accumulate(output.begin(), output.end(), std::string(),
                                 [](std::string &a, char b) {
                                   if (b != '\n')
                                     a += b;
                                   return a;
                                 });
      auto included =
          this->PreProcess(cleanPut, libPath,
                           std::filesystem::path(path).parent_path().string());
      return '\x1e' + included + '\x1f';
    }
    return "";
  } else {
    throw err::Exception("File name: " + path + "does not exist");
  }
};

/*Replaced defined value with value*/
void PreProcessor::ReplaceDefined(std::string &code) {
  // loop through line by spaces
  std::stringstream input_stringstream(code);
  std::string word;
  while (getline(input_stringstream, word, ' ')) {
    // check if word is defined
    if (this->definitions[word] != nullptr) {
      // replace word with defined value
      code = code.replace(code.find(word), word.length(),
                          this->definitions[word]->value);
    }
  }
};

/*Define a value*/
void PreProcessor::Define(std::string line) {
  // remove the .def
  line = line.substr(4);

  // split line into two strings with the =
  auto equalsPos = line.find_first_of('=');
  auto name = trim(line.substr(0, equalsPos));
  auto value = trim(line.substr(equalsPos + 1));

  // Store in a Deffinition struct
  Definition def;
  def.name = name;
  def.value = value;

  // Add to the list of definitions
  this->definitions << def;
  return;
};
