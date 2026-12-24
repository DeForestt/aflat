#include "Parser/AST/Statements/Match.hpp"

#include <algorithm>
#include <boost/uuid/random_generator.hpp>
#include <boost/uuid/uuid.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <iostream>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "ASM.hpp"
#include "CodeGenerator/CodeGenerator.hpp"
#include "CodeGenerator/Scope/ScopeManager.hpp"
#include "CodeGenerator/Types.hpp"
#include "Parser/Parser.hpp"
#include "Scanner.hpp"

namespace ast {

namespace {

ast::Var *matchedOwner(ast::Expr *expr) {
  if (auto *buy = dynamic_cast<ast::Buy *>(expr))
    return matchedOwner(buy->expr);
  if (auto *paren = dynamic_cast<ast::ParenExpr *>(expr))
    return matchedOwner(paren->expr);
  return dynamic_cast<ast::Var *>(expr);
}

void invalidateMatchedUnion(gen::CodeGenerator &generator, asmc::File &file,
                            const gen::Symbol &owner,
                            const gen::Union &unionType, int logicalLine) {
  const auto pointer = generator.registers()["%rax"]->get(asmc::QWord);

  auto *load = new asmc::Mov();
  load->logicalLine = logicalLine;
  load->size = asmc::QWord;
  load->from = "-" + std::to_string(owner.byteMod) + "(%rbp)";
  load->to = pointer;
  file.text << load;

  auto *invalidate = new asmc::Mov();
  invalidate->logicalLine = logicalLine;
  invalidate->size = asmc::DWord;
  invalidate->from = "$-1";
  invalidate->to = std::to_string(unionType.largestSize) + "(" + pointer + ")";
  file.text << invalidate;
}

} // namespace

Match::Pattern::Pattern(links::LinkedList<lex::Token *> &tokens,
                        parse::Parser &parser) {
  auto name = dynamic_cast<lex::LObj *>(tokens.pop());
  if (name == nullptr) {
    throw err::Exception(
        "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
        " Match pattern must have an alias name.");
  }
  aliasName = name->meta;
  veriableName = std::nullopt;
  if (auto openParen = dynamic_cast<lex::OpSym *>(tokens.peek());
      openParen != nullptr && openParen->Sym == '(') {
    tokens.pop();
    takesOwnership = parser.consumeDoubleAmpersandIfPresent(
        tokens, "when binding an owned match payload");
    auto veriableToken = dynamic_cast<lex::LObj *>(tokens.peek());
    if (veriableToken) {
      tokens.pop();
      veriableName = veriableToken->meta;
      bindingLogicalLine = veriableToken->lineCount;
    }
    auto closeParen = dynamic_cast<lex::OpSym *>(tokens.pop());
    if (closeParen == nullptr || closeParen->Sym != ')') {
      throw err::Exception(
          "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
          " Match pattern must have a closing parenthesis.");
    }
  }
}

Match::Case::Case(links::LinkedList<lex::Token *> &tokens,
                  parse::Parser &parser) {
  pattern = Match::Pattern(tokens, parser);
  auto token = tokens.pop();
  if (token == nullptr) {
    throw err::Exception("Unexpected end of tokens while parsing match case.");
  }
  const auto equalsSym = dynamic_cast<lex::OpSym *>(token);
  if (equalsSym == nullptr || equalsSym->Sym != '=') {
    throw err::Exception("Match case must have a `=>` symbol.");
  }
  const auto carrot = dynamic_cast<lex::Symbol *>(tokens.pop());
  if (carrot == nullptr || carrot->meta != ">") {
    throw err::Exception("Match case must have a `=>` symbol.");
  }

  auto openBrace = dynamic_cast<lex::OpSym *>(tokens.peek());
  if (openBrace && openBrace->Sym == '{') {
    tokens.pop();
    statement = parser.parseStmt(tokens);
  } else {
    statement = parser.parseStmt(tokens, true);
  }
}

std::vector<Match::Case> const
Match::parseCases(links::LinkedList<lex::Token *> &tokens,
                  parse::Parser &parser) {
  std::vector<Match::Case> cases;
  bool firstCase = true;

  do {
    if (!firstCase) {
      tokens.pop();
    } else {
      firstCase = false;
    }
    // if we have a close brace, there is a trailing comma (Which we want to
    // allow so we can break)
    auto closeBrace = dynamic_cast<lex::OpSym *>(tokens.peek());
    if (closeBrace && closeBrace->Sym == '}') {
      break;
    }
    // Now we can parse the case
    cases.push_back(Match::Case(tokens, parser));
  } while (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr &&
           dynamic_cast<lex::OpSym *>(tokens.peek())->Sym == ',');
  return cases;
}

Match::Match(links::LinkedList<lex::Token *> &tokens, parse::Parser &parser) {
  expr = parser.parseExpr(tokens);
  auto openBrace = dynamic_cast<lex::OpSym *>(tokens.pop());
  if (openBrace == nullptr || openBrace->Sym != '{') {
    throw err::Exception(
        "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
        " Match statement must start with an opening brace.");
  }
  cases = parseCases(tokens, parser);
  auto closeBrace = dynamic_cast<lex::OpSym *>(tokens.pop());
  if (closeBrace == nullptr || closeBrace->Sym != '}') {
    throw err::Exception(
        "Line: " + std::to_string(lex::tokenLine(tokens.peek())) +
        " Match statement must end with a closing brace.");
  }
}

gen::GenerationResult const Match::generate(gen::CodeGenerator &generator) {
  asmc::File file;

  auto exprResult = generator.GenExpr(expr, file);
  auto t = generator.getType(exprResult.type, file);

  if (!t) {
    generator.alert("Match expression type not found: " + exprResult.type, true,
                    __FILE__, __LINE__);
    return {.file = file, .expr = std::nullopt};
  }

  auto type = *t;
  auto unionType = dynamic_cast<gen::Union *>(type);
  if (!unionType) {
    generator.alert("Match expression type is not a union: " + exprResult.type,
                    true, __FILE__, __LINE__);
    return {.file = file, .expr = std::nullopt};
  }

  const bool consumesUnion =
      exprResult.transferExplicit ||
      std::any_of(cases.begin(), cases.end(), [](const Match::Case &matchCase) {
        return matchCase.pattern.takesOwnership;
      });
  auto *ownerVar = matchedOwner(expr);
  std::string ownerName = ownerVar == nullptr ? "" : ownerVar->Ident;
  auto getOwner = [&]() -> gen::Symbol * {
    return ownerName.empty()
               ? nullptr
               : gen::scope::ScopeManager::getInstance()->get(ownerName);
  };
  auto *ownerSymbol = getOwner();
  // Consumable means the arms may sink the payloads: an owned heap value,
  // or a caller-owned local value whose ownership lives in its stack
  // cleanup record rather than the owned flag.
  const bool consumable =
      exprResult.owned ||
      (exprResult.storageOrigin == gen::StorageOrigin::Stack &&
       exprResult.needsDrop && exprResult.transferable);
  // A non-consuming match over an owned temporary (a call result, an
  // `await` result, a union constructor, ...) has no named owner whose
  // scope exit would destroy the scrutinee, and the match itself does
  // not consume it: without an owner the value leaks. Materialize it
  // into the same synthetic owner symbol the consuming path uses so
  // ordinary scope cleanup destroys it exactly once, on every exit
  // path, with the lifetime a bound local would have had. Stack-origin
  // values are excluded (their registered cleanup nodes already own
  // their destruction), as are loans (the scrutinee is borrowed).
  const bool temporaryScrutinee =
      !consumesUnion && ownerVar == nullptr && consumable &&
      exprResult.storageOrigin != gen::StorageOrigin::Stack &&
      exprResult.loanProvenance == gen::LoanProvenance::None;
  if ((consumesUnion || temporaryScrutinee) && ownerSymbol == nullptr &&
      consumable) {
    // Consuming matches need a symbol whose sold state can select exactly one
    // cleanup path. Give an owned temporary (including `await` results) the
    // same addressable lifetime as an explicitly named receiver.
    ownerName = "$" + std::to_string(generator.tempCount()++) + "_match_owner";
    ast::Type ownerType(exprResult.type, exprResult.size);
    ownerType.opType = exprResult.op;
    const int ownerSlot = gen::scope::ScopeManager::getInstance()->assign(
        ownerName, ownerType, false, false);
    ownerSymbol = getOwner();
    ownerSymbol->owned = true;
    ownerSymbol->storageOrigin = exprResult.storageOrigin;
    ownerSymbol->stackObjectOffset = exprResult.stackObjectOffset;
    ownerSymbol->stackCleanupNodeOffset = exprResult.stackCleanupNodeOffset;
    ownerSymbol->loanProvenance = exprResult.loanProvenance;
    ownerSymbol->loanScope = exprResult.loanScope;

    auto *storeOwner = new asmc::Mov();
    storeOwner->logicalLine = expr->logicalLine;
    storeOwner->size = exprResult.size;
    storeOwner->op = exprResult.op;
    storeOwner->from = exprResult.access;
    storeOwner->to = "-" + std::to_string(ownerSlot) + "(%rbp)";
    file.text << storeOwner;
    exprResult.access = storeOwner->to;
  }
  if (consumesUnion && ownerSymbol == nullptr) {
    generator.alert(
        "A consuming match requires an addressable owned union receiver", true,
        __FILE__, __LINE__);
  }
  const int ownerSoldBeforeMatch =
      ownerSymbol == nullptr ? -1 : ownerSymbol->sold;

  auto saveMatchScope = generator.matchScope();
  generator.matchScope() = this;

  auto matchID = boost::uuids::to_string(boost::uuids::random_generator()());
  matchID.erase(std::remove(matchID.begin(), matchID.end(), '-'),
                matchID.end());

  std::vector<std::string> nextCaseLabels;
  std::transform(unionType->aliases.begin(), unionType->aliases.end(),
                 std::back_inserter(nextCaseLabels), [&](const auto &alias) {
                   return ".match_next_" + matchID + "_" + alias.name;
                 });
  std::string matchEndLabel = ".match_end_" + matchID;

  // push rdx
  auto pushRdx = new asmc::Push();
  pushRdx->logicalLine = expr->logicalLine;
  pushRdx->size = asmc::QWord;
  pushRdx->op = generator.registers()["%rdx"]->get(asmc::QWord);
  file.text << pushRdx;

  // move the output to eax;
  auto move = new asmc::Mov();
  move->logicalLine = expr->logicalLine;
  move->size = asmc::QWord;
  move->to = generator.registers()["%rdx"]->get(asmc::QWord);
  move->from = exprResult.access;
  file.text << move;

  // move to int at the address of the union + offset into eax
  auto moveTypeTag = new asmc::Mov();
  moveTypeTag->logicalLine = expr->logicalLine;
  moveTypeTag->size = asmc::DWord;
  moveTypeTag->to = generator.registers()["%rax"]->get(asmc::DWord);
  moveTypeTag->from = std::to_string(unionType->largestSize) + "(" +
                      generator.registers()["%rdx"]->get(asmc::QWord) + ")";
  file.text << moveTypeTag;

  // make sure that each case name is an actual alias of the union type
  for (const auto &c : cases) {
    if (std::find_if(unionType->aliases.begin(), unionType->aliases.end(),
                     [&](const auto &alias) {
                       return alias.name == c.pattern.aliasName;
                     }) == unionType->aliases.end() &&
        c.pattern.aliasName != "_") {
      generator.alert("Match case alias name '" + c.pattern.aliasName +
                          "' is not an alias of the union type '" +
                          unionType->Ident + "'.",
                      true, __FILE__, __LINE__);
      return {.file = file, .expr = std::nullopt};
    }
  }

  for (auto i = 0; i < nextCaseLabels.size(); i++) {
    auto &alias = unionType->aliases[i];
    // find the case
    auto caseIt =
        std::find_if(cases.begin(), cases.end(), [&](const Match::Case &c) {
          return c.pattern.aliasName == alias.name;
        });
    if (caseIt == cases.end()) {
      continue;
    }
    auto cmp = new asmc::Cmp();
    cmp->logicalLine = expr->logicalLine;
    cmp->to = generator.registers()["%rax"]->get(asmc::DWord);
    cmp->size = asmc::DWord;
    cmp->from = "$" + std::to_string(i);
    file.text << cmp;
    auto jne = new asmc::Jne();
    jne->to = nextCaseLabels[i];
    jne->logicalLine = expr->logicalLine;
    file.text << jne;

    // push the scope for the case
    gen::scope::ScopeManager::getInstance()->pushScope(true);
    generator.beginStackCleanupFrame();
    file << generator.emitStackCleanupHeadReset();
    auto &_case = *caseIt;
    if (_case.pattern.veriableName.has_value()) {
      if (std::holds_alternative<ast::Type *>(alias.value)) {
        // if the alias value is a type, we need to declare a variable of that
        // type

        auto &type = std::get<ast::Type *>(alias.value);

        auto byteMod = gen::scope::ScopeManager::getInstance()->assign(
            *_case.pattern.veriableName, *type, false, false);
        generator.reportInferredType(*_case.pattern.veriableName, *type,
                                     _case.pattern.bindingLogicalLine);
        auto sym = gen::scope::ScopeManager::getInstance()->get(
            *_case.pattern.veriableName);

        if (_case.pattern.takesOwnership && !consumable) {
          generator.alert(
              "Cannot take ownership of union payload from an unowned value",
              true, __FILE__, __LINE__);
        }
        if (_case.pattern.takesOwnership && type->isLoan) {
          generator.alert("Cannot take ownership of loaned union payload `" +
                              type->typeName + "`",
                          true, __FILE__, __LINE__);
        }
        if (_case.pattern.takesOwnership &&
            parse::PRIMITIVE_TYPES.find(type->typeName) !=
                parse::PRIMITIVE_TYPES.end()) {
          generator.alert("Primitive union payload `" + type->typeName +
                              "` cannot carry ownership; bind it by value",
                          true, __FILE__, __LINE__);
        }
        sym->owned =
            _case.pattern.takesOwnership && !loanBindings && !type->isLoan;
        if ((!_case.pattern.takesOwnership || type->isLoan) &&
            exprResult.loanProvenance != gen::LoanProvenance::None) {
          sym->loanProvenance = exprResult.loanProvenance;
          sym->loanScope = exprResult.loanScope;
        }

        if (type->isLoan) {
          auto loadLoan = new asmc::Mov();
          loadLoan->logicalLine = expr->logicalLine;
          loadLoan->size = asmc::QWord;
          loadLoan->from =
              "(" + generator.registers()["%rdx"]->get(asmc::QWord) + ")";
          loadLoan->to = generator.registers()["%rax"]->get(asmc::QWord);
          file.text << loadLoan;

          auto storeLoan = new asmc::Mov();
          storeLoan->logicalLine = expr->logicalLine;
          storeLoan->size = asmc::QWord;
          storeLoan->from = loadLoan->to;
          storeLoan->to = "-" + std::to_string(byteMod) + "(%rbp)";
          file.text << storeLoan;
        } else if (parse::PRIMITIVE_TYPES.find(type->typeName) !=
                   parse::PRIMITIVE_TYPES.end()) {
          // primitives will need to be dereferenced
          const auto isFloat = type->opType == asmc::Float;
          const auto loadSize = isFloat ? type->size : asmc::QWord;
          const auto loadRegister =
              isFloat ? generator.registers()["%xmm0"]->get(type->size)
                      : generator.registers()["%rax"]->get(asmc::QWord);
          const auto valueRegister =
              isFloat ? generator.registers()["%xmm0"]->get(type->size)
                      : generator.registers()["%rax"]->get(type->size);

          auto mov = new asmc::Mov();
          mov->logicalLine = expr->logicalLine;
          mov->size = loadSize;
          mov->op = type->opType;
          mov->from =
              "(" + generator.registers()["%rdx"]->get(asmc::QWord) + ")";
          mov->to = loadRegister;
          file.text << mov;

          auto mov2 = new asmc::Mov();
          mov2->logicalLine = expr->logicalLine;
          mov2->size = type->size;
          mov2->op = type->opType;
          mov2->from = valueRegister;
          mov2->to = "-" + std::to_string(byteMod) + "(%rbp)";
          file.text << mov2;
        } else {
          // Keep the payload's object address and declared type together.
          // Ordinary reads apply its class accessor, whose result may have a
          // completely different type (and must not be accessed a second time).
          auto mov = new asmc::Mov();
          mov->logicalLine = expr->logicalLine;
          mov->size = asmc::QWord;
          mov->from = generator.registers()["%rdx"]->get(asmc::QWord);
          mov->to = "-" + std::to_string(byteMod) + "(%rbp)";
          file.text << mov;
        }
      } else if (std::holds_alternative<ast::Expr *>(alias.value)) {
        auto &expr = std::get<ast::Expr *>(alias.value);
        // if the alias value is an expression, we need to declare a variable of
        // that Type
        auto decAssign = new ast::DecAssign();
        decAssign->logicalLine = expr->logicalLine;
        decAssign->declare = new ast::Declare();
        decAssign->declare->type = ast::Type("let", asmc::AUTO);
        decAssign->declare->ident = _case.pattern.veriableName.value();
        decAssign->declare->mut = false;
        decAssign->mute = false;
        decAssign->expr = expr;
        file << decAssign->generate(generator).file;
        generator.reportInferredType(*_case.pattern.veriableName,
                                     decAssign->declare->type,
                                     _case.pattern.bindingLogicalLine);
      }
    }

    ownerSymbol = getOwner();
    if (consumesUnion && ownerSymbol != nullptr) {
      if (_case.pattern.takesOwnership) {
        invalidateMatchedUnion(generator, file, *ownerSymbol, *unionType,
                               expr->logicalLine);
        ownerSymbol->sold = expr->logicalLine;
      } else {
        // A non-moving arm still consumes the wrapper. Keep it live while the
        // arm executes so borrowed payloads remain valid and returns can use
        // the ordinary function-scope cleanup path.
        ownerSymbol->sold = -1;
      }
    }
    file << generator.GenSTMT(_case.statement);
    // pop the scope for the cases
    file << generator.emitStackCleanups();
    generator.endStackCleanupFrame();
    gen::scope::ScopeManager::getInstance()->popScope(&generator, file);
    ownerSymbol = getOwner();
    if (consumesUnion && ownerSymbol != nullptr &&
        !_case.pattern.takesOwnership) {
      if (auto *cleanup = generator.deScope(*ownerSymbol)) {
        file << *cleanup;
        delete cleanup;
      }
      ownerSymbol->sold = expr->logicalLine;
    }
    auto jmp = new asmc::Jmp();
    jmp->logicalLine = expr->logicalLine;
    jmp->to = matchEndLabel;
    file.text << jmp;
    ownerSymbol = getOwner();
    if (ownerSymbol != nullptr)
      ownerSymbol->sold = ownerSoldBeforeMatch;
    auto lable = new asmc::Label();
    lable->logicalLine = expr->logicalLine;
    lable->label = nextCaseLabels[i];
    file.text << lable;
  }

  // check for a default cases
  auto defaultCaseIt =
      std::find_if(cases.begin(), cases.end(), [&](const Match::Case &c) {
        return c.pattern.aliasName == "_";
      });
  if (defaultCaseIt != cases.end()) {
    // push the scope for the default case
    gen::scope::ScopeManager::getInstance()->pushScope(true);
    generator.beginStackCleanupFrame();
    file << generator.emitStackCleanupHeadReset();
    auto &_case = *defaultCaseIt;

    if (_case.pattern.veriableName.has_value()) {
      generator.alert("Match default case cannot have a bind variable name: " +
                          _case.pattern.veriableName.value(),
                      true, __FILE__, __LINE__);
    }
    ownerSymbol = getOwner();
    if (consumesUnion && ownerSymbol != nullptr)
      ownerSymbol->sold = -1;
    file << generator.GenSTMT(_case.statement);
    // pop the scope for the default case
    file << generator.emitStackCleanups();
    generator.endStackCleanupFrame();
    gen::scope::ScopeManager::getInstance()->popScope(&generator, file);
    ownerSymbol = getOwner();
    if (consumesUnion && ownerSymbol != nullptr) {
      if (auto *cleanup = generator.deScope(*ownerSymbol)) {
        file << *cleanup;
        delete cleanup;
      }
      ownerSymbol->sold = expr->logicalLine;
    }
    auto jmp = new asmc::Jmp();
    jmp->logicalLine = expr->logicalLine;
    jmp->to = matchEndLabel;
    file.text << jmp;
    ownerSymbol = getOwner();
    if (ownerSymbol != nullptr)
      ownerSymbol->sold = ownerSoldBeforeMatch;
    auto lable = new asmc::Label();
    lable->logicalLine = expr->logicalLine;
    lable->label = ".match_arm_" + matchID + "_default";
    file.text << lable;
  } else {
    if (this->cases.size() != unionType->aliases.size()) {
      generator.alert(
          "Match statement does not have a default case, but not all cases "
          "are covered.",
          true, __FILE__, __LINE__);
    }
  }

  ownerSymbol = getOwner();
  if (temporaryScrutinee && ownerSymbol != nullptr) {
    // When an arm resolves to a non-primitive, non-loan value, the match
    // result may adopt the scrutinee's box: a payload binding aliases
    // the box and the result claims the scrutinee's ownership. The
    // result's consumer then owns the box, so disarm the synthetic
    // owner. Every other result shape (void, primitive, loan) leaves
    // the scrutinee with no other owner, and the armed owner symbol
    // destroys it at scope exit.
    const bool resultAdoptsScrutinee =
        returns.typeName != "void" && !returns.isLoan &&
        parse::PRIMITIVE_TYPES.find(returns.typeName) ==
            parse::PRIMITIVE_TYPES.end();
    if (resultAdoptsScrutinee)
      ownerSymbol->sold = expr->logicalLine;
  }

  // add the end Label
  auto endLabel = new asmc::Label();
  endLabel->logicalLine = expr->logicalLine;
  endLabel->label = matchEndLabel;
  file.text << endLabel;

  // pop popRdx
  auto popRdx = new asmc::Pop();
  popRdx->logicalLine = expr->logicalLine;
  popRdx->size = asmc::QWord;
  popRdx->op = generator.registers()["%rdx"]->get(asmc::QWord);
  file.text << popRdx;

  ownerSymbol = getOwner();
  if (consumesUnion && ownerSymbol != nullptr)
    ownerSymbol->sold = expr->logicalLine;

  gen::Expr result = {
      .access = generator.registers()["%rax"]->get(returns.size),
      .type = returns.typeName,
      .size = returns.size,
      .passable = true,
      .owned = exprResult.owned && !returns.isLoan,
  };
  if (returns.isLoan) {
    result.loanProvenance = exprResult.loanProvenance;
    result.loanScope = exprResult.loanScope;
  }
  generator.matchScope() = saveMatchScope;
  return {file, result};
}

} // namespace ast
