#if !defined(ASM)
#define ASM

#include <cstddef>
#include <string>

#include "LinkedList.hpp"

namespace asmc {

class InstructionAllocationScope {
public:
  InstructionAllocationScope();
  ~InstructionAllocationScope();
  InstructionAllocationScope(const InstructionAllocationScope &) = delete;
  InstructionAllocationScope &
  operator=(const InstructionAllocationScope &) = delete;

private:
  std::size_t checkpoint = 0;
};

enum OpType {
  Float,
  Hard,
};
enum Size { Byte, Word, DWord, QWord, AUTO };

class Instruction {
public:
  Instruction();
  Instruction(const Instruction &other);
  virtual ~Instruction();
  static void *operator new(std::size_t size);
  static void operator delete(void *ptr) noexcept;
  static void operator delete(void *ptr, std::size_t) noexcept;
  virtual std::string toString();
  int logicalLine = 0;
};

// A zero-width marker emitted from executable AST statements. Coverage uses
// this instead of inferring executability from instruction debug locations.
class CoveragePoint : public Instruction {
public:
  std::string toString() override { return ""; }
};

class Label : public Instruction {
public:
  std::string label;
  std::string toString();
};

class LinkTask : public Instruction {
public:
  std::string command;
  std::string operand;
  std::string toString();
};

class Mov : public Instruction {
public:
  std::string to;
  std::string from;
  Size size;
  OpType op = Hard;
  std::string toString();
};

class nop : public Instruction {
public:
  std::string toString() { return ""; };
};

class Movzbl : public Instruction {
public:
  std::string to;
  std::string from;
  std::string toString();
};

class Cmp : public Instruction {
public:
  std::string to;
  std::string from;
  Size size;
  OpType op = Hard;
  std::string toString();
};

class Jmp : public Instruction {
public:
  std::string to;
  std::string toString();
};

class Jne : public Instruction {
public:
  std::string to;
  std::string toString();
};

class Je : public Instruction {
public:
  std::string to;
  std::string toString();
};

class Jl : public Instruction {
public:
  std::string to;
  std::string toString();
};

class Jle : public Instruction {
public:
  std::string to;
  std::string toString();
};

class Jg : public Instruction {
public:
  std::string to;
  std::string toString();
};

class Jge : public Instruction {
public:
  std::string to;
  std::string toString();
};

class StringLiteral : public Instruction {
public:
  std::string value;
  std::string toString();
};

class FloatLiteral : public Instruction {
public:
  std::string value;
  std::string toString();
};

class Lea : public Instruction {
public:
  std::string to;
  std::string from;
  std::string toString();
};

class Movl : public Instruction {
public:
  std::string to;
  std::string from;
  std::string toString();
};

class Movq : public Instruction {
public:
  std::string to;
  std::string from;
  std::string toString();
};

class Movdqu : public Instruction {
public:
  std::string to;
  std::string from;
  std::string toString();
};

class Call : public Instruction {
public:
  std::string function;
  std::string toString();
};

// Emitted only by the tail-call pass: prints "leave" then an
// unconditional jump to `to`, transferring control to the target with
// the caller's frame already torn down (the target returns directly
// to this function's caller).
class TailJmp : public Instruction {
public:
  std::string to;
  std::string toString();
};

// Emitted only by the branch-to-cmov pass. Prints
// "cmov<cc>\tfrom, to"; the size is inferred from the register
// operands, matching the codebase's suffix-less Mov AUTO style.
class Cmov : public Instruction {
public:
  std::string cc;
  std::string from;
  std::string to;
  std::string toString();
};

class Sete : public Instruction {
public:
  std::string op;
  std::string toString();
};

class Setne : public Instruction {
public:
  std::string op;
  std::string toString();
};

class Setl : public Instruction {
public:
  std::string op;
  std::string toString();
};

class Setle : public Instruction {
public:
  std::string op;
  std::string toString();
};

class Setg : public Instruction {
public:
  std::string op;
  std::string toString();
};

class Setge : public Instruction {
public:
  std::string op;
  std::string toString();
};

// ucomiss sets the unsigned condition flags. These instructions are used for
// ordered floating-point relational comparisons.
class Setb : public Instruction {
public:
  std::string op;
  std::string toString();
};

class Setbe : public Instruction {
public:
  std::string op;
  std::string toString();
};

class Seta : public Instruction {
public:
  std::string op;
  std::string toString();
};

class Setae : public Instruction {
public:
  std::string op;
  std::string toString();
};

class Push : public Instruction {
public:
  std::string op;
  asmc::Size size = asmc::QWord;
  std::string toString();
};

class Pop : public Instruction {
public:
  std::string op;
  asmc::Size size = asmc::QWord;
  std::string toString();
};

class SysCall : public Instruction {
public:
  std::string toString();
};

class Return : public Instruction {
public:
  std::string toString();
};

class Define : public Instruction {
public:
  std::string name;
  std::string value;
  int type;
  std::string toString();
};

class ArithInst : public Instruction {
public:
  std::string op1;
  std::string op2;
  asmc::Size size;
  asmc::OpType opType = asmc::Hard;
};

class Add : public ArithInst {
public:
  std::string toString();
};

class Sub : public ArithInst {
public:
  std::string toString();
};

class Mul : public ArithInst {
public:
  std::string toString();
};

class Div : public ArithInst {
public:
  // Unsigned division zeroes the high half of the dividend pair and uses
  // div; signed division sign-extends it and uses idiv.
  bool isUnsigned = false;
  std::string toString();
};

class Subq : public Instruction {
public:
  std::string op1;
  std::string op2;
  std::string toString();
};

class And : public ArithInst {
public:
  std::string toString();
};

class Or : public ArithInst {
public:
  std::string toString();
};

class Xor : public ArithInst {
public:
  std::string toString();
};

class Sal : public ArithInst {
public:
  std::string toString();
};

class Sar : public ArithInst {
public:
  std::string toString();
};

class Shr : public ArithInst {
public:
  std::string toString();
};

// Enables/disables the peephole rules in File::optimize() beyond the
// original nop/self-move cleanup. Defaults to enabled; the driver can
// turn it off with --no-opt-asm.
void setPeepholeEnabled(bool enabled);
bool peepholeEnabled();

// Enables/disables the asm-level function inliner in File::optimize().
// Layered on the peephole pass: it only runs when peephole optimization
// is also enabled. Defaults to enabled; the driver can turn it off with
// --no-opt-inline.
void setInlineEnabled(bool enabled);
bool inlineEnabled();

// Enables/disables the function-level asm passes in File::optimize()
// (copy/register propagation, dead block elimination, tail calls,
// branch-to-cmov, loop-invariant motion). Layered on the peephole
// pass like the inliner. The driver toggles it with --opt-func /
// --no-opt-func.
void setFuncEnabled(bool enabled);
bool funcEnabled();

// Enables/disables the function-local IR pass in File::optimize()
// (liveness + register allocation promoting hot loop-carried frame
// slots to callee-saved registers). Shipped default ON, matching the
// other asm passes; the driver can turn it off with --no-opt-ir.
void setIREnabled(bool enabled);
bool irEnabled();

class File {
public:
  links::LinkedList<Instruction *> text = links::LinkedList<Instruction *>();
  links::LinkedList<Instruction *> bss = links::LinkedList<Instruction *>();
  links::LinkedList<Instruction *> data = links::LinkedList<Instruction *>();
  links::LinkedList<Instruction *> linker = links::LinkedList<Instruction *>();
  bool hasLambda = false;
  File *lambdas;
  void operator<<(asmc::File file);
  void operator>>(asmc::File file);
  void cstitch(asmc::File file);
  void optimize();
  void collect();
  File();
  File(const File &other) = default;
  File &operator=(const File &other) = default;
  File(File &&other) noexcept;
  File &operator=(File &&other) noexcept;
};

class Register {
private:
  std::string qWord;
  std::string dWord;
  std::string word;
  std::string byte;

public:
  Register(std::string _qWord, std::string _dWord, std::string _word,
           std::string _byte);
  Register() {}
  bool inuse = false;
  // a linked list of int process id's that are using this register
  links::LinkedList<int> users;
  std::string get(asmc::Size wants);
  static bool compare(const Register &R, const std::string &input) {
    if (input == R.qWord || input == R.dWord || input == R.word ||
        input == R.byte) {
      return true;
    }
    return false;
  }
};

} // namespace asmc
#endif // ASM
