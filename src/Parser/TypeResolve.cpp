/**
 * @file TypeResolve.cpp
 * @brief Post-parse type-name resolution for one parsed file.
 *
 * The parser records every class reference under the name as written
 * (bare, or "alias.Name" for a namespaced import). After a file has been
 * parsed and lowered, this pass rewrites each embedded type name to the
 * class's qualified identity (module$Name) through the parser's
 * bindings, so code generation only ever sees qualified identities.
 * A bare name that maps to two visible classes is a compile error here
 * -- and only here, when the name is actually used (lazy ambiguity).
 */

#include <string>
#include <vector>

#include "Parser/AST.hpp"
#include "Parser/AST/Expressions/List.hpp"
#include "Parser/AST/Statements.hpp"
#include "Parser/Parser.hpp"

namespace parse {
namespace {

struct TypeResolver {
  Parser &parser;

  explicit TypeResolver(Parser &p) : parser(p) {}

  void type(ast::Type &t, int line) {
    t.typeName = parser.resolveWrittenType(t.typeName, line);
    if (t.typeHint != nullptr)
      type(*t.typeHint, line);
    if (t.fPointerArgs.returnType != nullptr)
      type(*t.fPointerArgs.returnType, line);
    for (auto &arg : t.fPointerArgs.argTypes)
      type(arg, line);
  }

  void typeNames(std::vector<std::string> &names, int line) {
    for (auto &name : names)
      name = parser.resolveWrittenType(name, line);
  }

  template <typename T> void exprList(links::LinkedList<T *> &list) {
    for (auto *item : list)
      expr(item);
  }

  void call(ast::Call *call) {
    if (call == nullptr)
      return;
    const int line = call->logicalLine;
    typeNames(call->genericTypes, line);
    // Constructor-style calls: `Name(...)` / `Name::<T>(...)` with no
    // member path name a class directly. Rewrite to its identity.
    // Receiver and static calls (non-empty modList) are left alone --
    // code generation resolves the receiver first, and bare class
    // names there fall back to a unique-bare-name lookup.
    if (call->modList.count == 0)
      call->ident = parser.resolveWrittenType(call->ident, line);
    exprList(call->Args);
  }

  void expr(ast::Expr *e) {
    if (e == nullptr)
      return;
    const int line = e->logicalLine;
    if (auto *paren = dynamic_cast<ast::ParenExpr *>(e)) {
      expr(paren->expr);
    } else if (auto *paren2 = dynamic_cast<ast::parenExpr *>(e)) {
      expr(paren2->expr);
    } else if (auto *compound = dynamic_cast<ast::Compound *>(e)) {
      expr(compound->expr1);
      expr(compound->expr2);
    } else if (auto *var = dynamic_cast<ast::Var *>(e)) {
      // `alias.Name.rest...`: a namespaced class used in an expression
      // position (static member / enum value access). The alias form
      // is unambiguous, so it is resolved here; the bare form is left
      // for code generation's variable-first resolution.
      if (var->modList.count > 0) {
        var->modList.reset();
        std::string first = var->modList.get(0);
        const std::string written = var->Ident + "." + first;
        if (parser.isImportAlias(var->Ident)) {
          const std::string resolved = parser.resolveWrittenType(written, line);
          if (resolved != written) {
            var->Ident = resolved;
            var->modList.shift();
          }
        }
        var->modList.reset();
      }
      exprList(var->indices);
    } else if (auto *deref = dynamic_cast<ast::DeReference *>(e)) {
      type(deref->type, line);
    } else if (auto *cast = dynamic_cast<ast::ExplicitCast *>(e)) {
      cast->targetType = parser.resolveWrittenType(cast->targetType, line);
      expr(cast->expr);
    } else if (auto *callExpr = dynamic_cast<ast::CallExpr *>(e)) {
      typeNames(callExpr->templateTypes, line);
      call(callExpr->call);
    } else if (auto *newExpr = dynamic_cast<ast::NewExpr *>(e)) {
      type(newExpr->type, line);
      typeNames(newExpr->templateTypes, line);
      exprList(newExpr->args);
    } else if (auto *lambda = dynamic_cast<ast::Lambda *>(e)) {
      stmt(lambda->function);
    } else if (auto *ifExpr = dynamic_cast<ast::IfExpr *>(e)) {
      expr(ifExpr->expr);
      expr(ifExpr->trueExpr);
      expr(ifExpr->falseExpr);
    } else if (auto *notExpr = dynamic_cast<ast::Not *>(e)) {
      expr(notExpr->expr);
    } else if (auto *buy = dynamic_cast<ast::Buy *>(e)) {
      expr(buy->expr);
    } else if (auto *list = dynamic_cast<ast::List *>(e)) {
      for (auto *item : list->items)
        expr(item);
    } else if (auto *structList = dynamic_cast<ast::StructList *>(e)) {
      exprList(structList->args);
    } else if (auto *uni = dynamic_cast<ast::UnionConstructor *>(e)) {
      type(uni->unionType, line);
      typeNames(uni->templateTypes, line);
      expr(uni->expr);
    } else if (auto *async = dynamic_cast<ast::AsyncExpression *>(e)) {
      expr(async->expr);
    } else if (auto *bubble = dynamic_cast<ast::Bubble *>(e)) {
      expr(bubble->expr);
    } else if (auto *fstring = dynamic_cast<ast::FStringLiteral *>(e)) {
      for (auto *arg : fstring->args)
        expr(arg);
    } else if (auto *match = dynamic_cast<ast::Match *>(e)) {
      type(match->returns, line);
      expr(match->expr);
      for (auto &c : match->cases)
        stmt(c.statement);
    }
    if (e->extention != nullptr)
      expr(e->extention);
  }

  void stmt(ast::Statement *s) {
    if (s == nullptr)
      return;
    const int line = s->logicalLine;
    // `when` predicates name classes too (`E is not string`): the
    // constraint ident is compared against the substituted type at
    // call sites, so it must carry the same qualified identity.
    // HAS predicates name a member, not a class; the IS keywords
    // `primitive`/`unique` are not class names either.
    if (s->when.has_value()) {
      for (auto &pred : s->when.value().predicates) {
        if (pred.op == ast::WhenOperator::SIGNS ||
            (pred.op == ast::WhenOperator::IS && pred.ident != "primitive" &&
             pred.ident != "unique"))
          pred.ident = parser.resolveWrittenType(pred.ident, line);
      }
    }
    if (auto *seq = dynamic_cast<ast::Sequence *>(s)) {
      stmt(seq->Statement1);
      stmt(seq->Statement2);
    } else if (auto *fn = dynamic_cast<ast::Function *>(s)) {
      type(fn->type, line);
      // useType mirrors type at construction and is what most
      // generation paths read; it needs the same resolution (return
      // types are often parse-time placeholders for classes defined
      // later in the file).
      type(fn->useType, line);
      // An explicit `@Class` scope is a written class reference too.
      if (!fn->scopeName.empty() && fn->scopeName != "global")
        fn->scopeName = parser.resolveWrittenType(fn->scopeName, line);
      for (auto &arg : fn->argTypes)
        type(arg, line);
      typeNames(fn->decoratorTemplateTypes, line);
      exprList(fn->decoratorArgs);
      stmt(fn->args);
      stmt(fn->statement);
    } else if (auto *cls = dynamic_cast<ast::Class *>(s)) {
      if (!cls->base.empty())
        cls->base = parser.resolveWrittenType(cls->base, line);
      for (auto &annotation : cls->annotations) {
        // `@Apply(SomeClass)` names a class in its first argument.
        if (annotation.name == "Apply" && !annotation.args.empty())
          annotation.args[0] =
              parser.resolveWrittenType(annotation.args[0], line);
      }
      if (auto *uni = dynamic_cast<ast::Union *>(cls)) {
        for (auto *alias : uni->aliases) {
          if (alias != nullptr && alias->isType()) {
            ast::Type aliasType = alias->getType();
            type(aliasType, line);
            alias->value = aliasType;
          } else if (alias != nullptr && alias->isConstExpr()) {
            expr(alias->getConstExpr());
          }
        }
        // A union's body lives in its own `statement` member; the
        // inherited Class::statement is never set for unions.
        stmt(uni->statement);
      } else {
        stmt(cls->contract);
        stmt(cls->statement);
      }
    } else if (auto *declare = dynamic_cast<ast::Declare *>(s)) {
      type(declare->type, line);
      if (!declare->requestType.empty())
        declare->requestType =
            parser.resolveWrittenType(declare->requestType, line);
    } else if (auto *decArr = dynamic_cast<ast::DecArr *>(s)) {
      type(decArr->type, line);
      exprList(decArr->indices);
    } else if (auto *decAssign = dynamic_cast<ast::DecAssign *>(s)) {
      stmt(decAssign->declare);
      expr(decAssign->expr);
    } else if (auto *argument = dynamic_cast<ast::Argument *>(s)) {
      type(argument->type, line);
    } else if (auto *ifStmt = dynamic_cast<ast::If *>(s)) {
      expr(ifStmt->expr);
      stmt(ifStmt->statement);
      stmt(ifStmt->elseStatement);
      stmt(ifStmt->elseIf);
    } else if (auto *whileStmt = dynamic_cast<ast::While *>(s)) {
      expr(whileStmt->expr);
      stmt(whileStmt->stmt);
    } else if (auto *forStmt = dynamic_cast<ast::For *>(s)) {
      stmt(forStmt->declare);
      expr(forStmt->expr);
      stmt(forStmt->increment);
      stmt(forStmt->Run);
    } else if (auto *forEach = dynamic_cast<ast::ForEach *>(s)) {
      expr(forEach->iterator);
      stmt(forEach->implementation);
    } else if (auto *ret = dynamic_cast<ast::Return *>(s)) {
      expr(ret->expr);
    } else if (auto *callStmt = dynamic_cast<ast::Call *>(s)) {
      call(callStmt);
    } else if (auto *assign = dynamic_cast<ast::Assign *>(s)) {
      expr(assign->expr);
      exprList(assign->indices);
    } else if (auto *cwrite = dynamic_cast<ast::CWrite *>(s)) {
      expr(cwrite->expr);
    } else if (auto *push = dynamic_cast<ast::Push *>(s)) {
      expr(push->expr);
    } else if (auto *pull = dynamic_cast<ast::Pull *>(s)) {
      expr(pull->expr);
    } else if (auto *pause = dynamic_cast<ast::Pause *>(s)) {
      expr(pause->expr);
    } else if (auto *task = dynamic_cast<ast::TaskControl *>(s)) {
      expr(task->expr);
    } else if (auto *matchStmt = dynamic_cast<ast::Match *>(s)) {
      expr(matchStmt);
    }
  }
};

} // namespace

void resolveFileTypesWalk(Parser &parser, ast::Statement *root) {
  TypeResolver resolver(parser);
  resolver.stmt(root);
}

} // namespace parse
