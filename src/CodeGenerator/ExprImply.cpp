#include <boost/uuid/random_generator.hpp>
#include <boost/uuid/uuid.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <chrono>
#include <iostream>

#include "CodeGenerator/CodeGenerator.hpp"
#include "CodeGenerator/GenerationResult.hpp"
#include "CodeGenerator/Scope/ScopeManager.hpp"
#include "CodeGenerator/Utils.hpp"

using namespace gen::utils;

namespace gen {
ast::Expr *gen::CodeGenerator::imply(ast::Expr *expr, std::string typeName,
                                     bool panic) {
  // find the type
  // find the type of the expression
  asmc::File file;
  auto exprResult = this->GenExpr(expr, file, asmc::AUTO, "");
  std::string exprType = exprResult.type;

  auto type = typeList()[typeName];
  if (type != nullptr) {
    auto cl = dynamic_cast<gen::Class *>(*type);
    if (cl != nullptr) {
      // check if the class has a function called "__from__"
      std::string fromFuncName = "__from__";
      // Implicit conversions stay infallible: a `__from__` overload that
      // returns a result (`-> Self!`) is explicit-only, so skip fallible
      // candidates and use the first infallible overload, if one exists.
      // With no infallible candidate the NewExpr below keeps the default
      // "init" conversion path, exactly as when no `__from__` is defined.
      ast::Function *fromFunc = nullptr;
      for (int ovl = 0; ovl <= 9; ovl++) {
        const std::string candidateName =
            ovl == 0 ? fromFuncName
                     : fromFuncName + "_ovl" + std::to_string(ovl);
        ast::Function *candidate = cl->nameTable[candidateName];
        if (candidate == nullptr)
          break;
        if (!candidate->error && candidate->argTypes.size() == 1 &&
            candidate->argTypes[0].typeName == exprType) {
          fromFunc = candidate;
          break;
        }
      }
      if (fromFunc) {
        ast::Call *init = new ast::Call();
        init->logicalLine = logicalLine();
        init->ident = fromFunc->ident.ident;
        init->Args.push(expr);
        ast::CallExpr *call = new ast::CallExpr;
        call->logicalLine = logicalLine();
        call->call = init;
        return call;
      }
    }
  }
  if (panic) {
    this->alert("Cannot imply type " + typeName +
                    " from expression of type at line " +
                    std::to_string(expr->logicalLine),
                true, __FILE__, __LINE__);
  }
  return nullptr;
}
} // namespace gen
