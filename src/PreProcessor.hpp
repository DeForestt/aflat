#ifndef PrePro
#define PrePro

#include <string>
#include <vector>

#include "LinkedListS.hpp"

/*A class to PreProcess The input Code*/

/* A class to store a Definition */
class Definition {
public:
  std::string name;
  std::string value;

  // Compair a definition and a string
  static bool compair(const Definition &def, const std::string &str);
};

class PreProcessor {
public:
  PreProcessor();
  ~PreProcessor();
  std::string PreProcess(std::string code, std::string exePath,
                         const std::string &currDir = "");
  bool debug = false;

  const std::vector<std::string> &getIncludes() const;
  const std::vector<std::string> &getEmbeds() const;

private:
  std::string root;
  links::SLinkedList<Definition, std::string> definitions;
  std::vector<std::string> includes;
  std::vector<std::string> embeds;

  /* incluse an external file */
  std::string Include(std::string line, std::string exePath);

  /* Expand `.embed "path"` directives outside strings and comments into
   * string literals holding the referenced files' contents. */
  std::string ExpandEmbeds(const std::string &code);

  /* Read the file named by an `.embed` directive and return its contents
   * as a quoted, escaped string literal. Records the resolved path in
   * embeds so build caching can track it as a dependency. */
  std::string LoadEmbed(const std::string &path);

  /*Define a value*/
  void Define(std::string line);

  /*Replaced defined value with value*/
  void ReplaceDefined(std::string &code);
};

#endif
