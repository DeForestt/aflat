#include <boost/uuid/random_generator.hpp>
#include <boost/uuid/uuid.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <chrono>
#include <iostream>

#include "CodeGenerator/CodeGenerator.hpp"
#include "CodeGenerator/Conversions.hpp"
#include "CodeGenerator/GenerationResult.hpp"
#include "CodeGenerator/Scope/ScopeManager.hpp"
#include "CodeGenerator/Utils.hpp"

using namespace gen::utils;

namespace gen {

gen::Expr gen::CodeGenerator::prepareCompound(ast::Compound compound,
                                              asmc::File &OutputFile,
                                              bool isDiv) {
  asmc::Mov *mov1 = new asmc::Mov();
  asmc::Mov *mov2 = new asmc::Mov();
  std::string r1 = "%edx", r2 = "%rdi";
  // if expr1 op is Float set to the float registers

  gen::Expr expr2 = this->GenExpr(compound.expr2, OutputFile);

  if (expr2.op == asmc::Float) {
    r1 = "%xmm1";
    r2 = "%xmm0";
  }

  mov1->op = expr2.op;
  mov1->to = registers()[r1]->get(expr2.size);
  mov1->from = expr2.access;
  mov1->size = expr2.size;
  mov1->logicalLine = logicalLine();

  // Generating the left side of a compound float expression reuses xmm0-xmm2.
  // Do not leave the already-generated right side in xmm1: nested operations
  // on the left would overwrite it.  Spill it to an aligned stack slot and
  // restore it only after the left side has finished generating.
  const bool spillFloatRight = !isDiv && expr2.op == asmc::Float;
  if (spillFloatRight) {
    auto *pushRax = new asmc::Push();
    pushRax->logicalLine = logicalLine();
    pushRax->op = registers()["%rax"]->get(asmc::QWord);
    OutputFile.text << pushRax;
    auto *pushRcx = new asmc::Push();
    pushRcx->logicalLine = logicalLine();
    pushRcx->op = registers()["%rcx"]->get(asmc::QWord);
    OutputFile.text << pushRcx;

    mov1->to = "(%rsp)";
    OutputFile.text << mov1;
  } else if (!isDiv) {
    OutputFile.text << mov1;
  }

  gen::Expr expr1 = this->GenExpr(compound.expr1, OutputFile);

  // A union value (a result<T> from a checked `as` conversion, an
  // option<T>, or a user union) is a tagged heap object: its access
  // is the object pointer, and staging it as a number reads the
  // address as the value -- silently wrong results, varying run to
  // run with the allocator. Union operands must be unwrapped or
  // matched before they can take part in an arithmetic, bitwise, or
  // comparison expression. Every other consumer of a checked cast
  // (declaration, assignment, argument, return) already rejects it
  // through the conversion machinery; compound expressions were the
  // one path that never looked at the operand type. Class operands
  // keep their legacy behavior here (an operator overload, when one
  // exists, is dispatched before this point; a class without one
  // compares by identity), as do enums, whose values are
  // integer-backed. The one union comparison that stays legal is
  // the NULL test (== / != against NULL): it reads no payload, it
  // asks whether the slot itself is empty, and the stdlib's own
  // union-typed fields are checked exactly that way.
  auto isNullLiteral = [](ast::Expr *expr) {
    while (auto *paren = dynamic_cast<ast::ParenExpr *>(expr))
      expr = paren->expr;
    auto *var = dynamic_cast<ast::Var *>(expr);
    return var != nullptr && var->Ident == "NULL";
  };
  auto rejectUnionOperand = [&](const gen::Expr &operand, ast::Expr *other) {
    if (operand.type.empty())
      return;
    if ((compound.op == ast::CompEqu || compound.op == ast::NotEqu) &&
        isNullLiteral(other))
      return;
    gen::Type **resolved = typeList()[operand.type];
    if (resolved == nullptr && operand.type.find('<') != std::string::npos)
      resolved = findType(operand.type, OutputFile);
    if (resolved == nullptr || dynamic_cast<gen::Union *>(*resolved) == nullptr)
      return;
    std::string guidance =
        "union values must be unwrapped or matched before use";
    if (operand.type.find("result<") != std::string::npos)
      guidance = "a checked `as` conversion produces a result, which must be "
                 "unwrapped (with expect or unwrap) or matched before its "
                 "value can be used as a number";
    else if (operand.type.find("option<") != std::string::npos)
      guidance = "an option must be unwrapped (with expect) or matched "
                 "before its value can be used as a number";
    alert("cannot use a value of type " + operand.type +
              " as an operand in an arithmetic or comparison "
              "expression: " +
              guidance,
          true, __FILE__, __LINE__);
  };
  rejectUnionOperand(expr1, compound.expr2);
  rejectUnionOperand(expr2, compound.expr1);

  // Immediate integer literals can be widened directly. In particular, a
  // negative int compared with a long must be moved as a signed 64-bit
  // immediate; writing it through %edx would zero-extend -1 to 0xffffffff.
  if (expr1.op != asmc::Float && expr2.op != asmc::Float &&
      expr2.access.rfind("$", 0) == 0 && expr2.size < expr1.size) {
    mov1->size = expr1.size;
    mov1->to = registers()[r1]->get(expr1.size);
  }
  mov2->op = expr1.op;
  mov2->to = registers()[r2]->get(expr1.size);
  mov2->from = expr1.access;
  mov2->size = expr1.size;
  mov2->logicalLine = logicalLine();
  OutputFile.text << mov2;

  if (spillFloatRight) {
    auto *restore = new asmc::Mov();
    restore->logicalLine = logicalLine();
    restore->from = "(%rsp)";
    restore->to = registers()["%xmm1"]->get(expr2.size);
    restore->size = expr2.size;
    restore->op = asmc::Float;
    OutputFile.text << restore;

    auto *popRcx = new asmc::Pop();
    popRcx->logicalLine = logicalLine();
    popRcx->op = registers()["%rcx"]->get(asmc::QWord);
    OutputFile.text << popRcx;
    auto *popRax = new asmc::Pop();
    popRax->logicalLine = logicalLine();
    popRax->op = registers()["%rax"]->get(asmc::QWord);
    OutputFile.text << popRax;
  }

  // Convert one staged operand (held in %rdi or %rdx at its own
  // width) to the common width. A literal is re-materialized at the
  // common width when it was staged narrower, because the staged
  // copy may have been truncated; a typed value is extended in
  // place, which also cleans the register's stale upper bits.
  auto convertStagedOperand = [&](const std::string &reg,
                                  const gen::Expr &value,
                                  const gen::utils::OperandInfo &info,
                                  const gen::utils::IntTypeInfo &common) {
    if (info.isLiteral) {
      if (common.widthBytes > gen::utils::sizeToInt(value.size)) {
        auto *mov = new asmc::Mov();
        mov->logicalLine = logicalLine();
        mov->size = gen::utils::toSize(common.widthBytes);
        mov->from = "$" + std::to_string(info.literalValue);
        mov->to = registers()[reg]->get(mov->size);
        OutputFile.text << mov;
      }
      return;
    }
    if (info.typeInfo != nullptr &&
        info.typeInfo->widthBytes < common.widthBytes)
      emitIntegerExtension(OutputFile, reg, *info.typeInfo, common);
  };

  // Common-type rule for mixed integer expressions (design section
  // 6): when both operands participate in the integer lattice, the
  // operation runs at the smallest type covering both ranges, with
  // both staged operands converted to that width, and the result
  // carries the common type -- independent of operand order. Shifts
  // are the documented exception (the left operand's type rules) and
  // keep the legacy staging below, as do pointer arithmetic (an
  // adr-typed operand), NULL, floats, and class operands.
  const bool isShift = compound.op == ast::Less || compound.op == ast::Great;
  if (!isDiv && !isShift && expr1.op != asmc::Float &&
      expr2.op != asmc::Float) {
    gen::utils::OperandInfo leftInfo, rightInfo;
    const bool leftOk =
        gen::utils::integerOperandInfo(compound.expr1, expr1.type, leftInfo);
    const bool rightOk =
        gen::utils::integerOperandInfo(compound.expr2, expr2.type, rightInfo);
    if (leftOk && rightOk && !(leftInfo.isLiteral && rightInfo.isLiteral)) {
      const gen::utils::IntTypeInfo *common =
          gen::utils::commonIntType(leftInfo, rightInfo);
      if (common == nullptr)
        alert(gen::utils::noCommonTypeDiagnostic(
                  gen::utils::operandDisplayName(leftInfo, expr1.type),
                  gen::utils::operandDisplayName(rightInfo, expr2.type)),
              true, __FILE__, __LINE__);
      convertStagedOperand("%rdi", expr1, leftInfo, *common);
      convertStagedOperand("%rdx", expr2, rightInfo, *common);
      gen::Expr result = expr1;
      result.size = gen::utils::toSize(common->widthBytes);
      result.type = gen::utils::commonResultName(
          leftInfo, expr1.type, rightInfo, expr2.type, *common);
      return result;
    }
  }

  // A narrower integer right operand was staged into %rdx at its own
  // width, which leaves the bits above that width untouched. Consumers
  // read %rdx at the left operand's width, so extend the staged value to
  // that width first: sign-extend signed types, zero-extend unsigned
  // ones. A DWord stage already zeroed the upper half of %rdx (a 32-bit
  // register write clears bits 32-63), so an unsigned DWord right
  // operand needs no fixup.
  if (!isDiv && expr1.op != asmc::Float && expr2.op != asmc::Float &&
      gen::utils::isIntegerTypeName(expr2.type) &&
      gen::utils::sizeToInt(expr2.size) > 0 && expr2.size < expr1.size) {
    const bool unsignedRight =
        gen::utils::isUnsignedIntegerTypeName(expr2.type);
    const std::string staged = registers()[r1]->get(expr1.size);
    if (unsignedRight && expr2.size == asmc::DWord) {
      // The movl stage already zero-extended into %rdx.
    } else if (unsignedRight) {
      auto *mask = new asmc::And();
      mask->logicalLine = logicalLine();
      mask->size = expr1.size;
      mask->op1 =
          "$" + std::to_string(expr2.size == asmc::Byte ? 0xff : 0xffff);
      mask->op2 = staged;
      OutputFile.text << mask;
    } else {
      const int shift = (gen::utils::sizeToInt(expr1.size) -
                         gen::utils::sizeToInt(expr2.size)) *
                        8;
      auto *sal = new asmc::Sal();
      sal->logicalLine = logicalLine();
      sal->size = expr1.size;
      sal->op1 = "$" + std::to_string(shift);
      sal->op2 = staged;
      OutputFile.text << sal;
      auto *sar = new asmc::Sar();
      sar->logicalLine = logicalLine();
      sar->size = expr1.size;
      sar->op1 = "$" + std::to_string(shift);
      sar->op2 = staged;
      OutputFile.text << sar;
    }
  }

  return expr1;
}

gen::Expr gen::CodeGenerator::genArithmetic(asmc::ArithInst *inst,
                                            ast::Compound compound,
                                            asmc::File &OutputFile) {
  gen::Expr expr = this->prepareCompound(compound, OutputFile);
  gen::Expr output;

  inst->opType = expr.op;
  inst->size = expr.size;

  std::string to1 = registers()["%rdx"]->get(expr.size);
  std::string to2 = registers()["%rdi"]->get(expr.size);

  output.access = registers()["%rax"]->get(expr.size);

  if (expr.op == asmc::Float) {
    to1 = registers()["%xmm1"]->get(asmc::DWord);
    to2 = registers()["%xmm0"]->get(asmc::DWord);
    output.access = "%xmm2";
    output.op = asmc::Float;
  }

  asmc::Mov *mov = new asmc::Mov();
  mov->from = to2;
  mov->to = output.access;
  mov->op = output.op;
  mov->size = expr.size;
  mov->logicalLine = logicalLine();

  asmc::Pop *pop1 = new asmc::Pop();
  pop1->op = registers()[to1]->get(asmc::QWord);
  pop1->logicalLine = logicalLine();

  asmc::Pop *pop2 = new asmc::Pop();
  pop2->op = registers()[to2]->get(asmc::QWord);
  pop2->logicalLine = logicalLine();

  inst->op2 = to2;
  inst->op1 = to1;
  inst->logicalLine = logicalLine();
  OutputFile.text << inst;
  OutputFile.text << mov;
  output.size = expr.size;
  output.type = expr.type;
  output.loanProvenance = expr.loanProvenance;
  output.loanScope = expr.loanScope;
  return output;
}
} // namespace gen
