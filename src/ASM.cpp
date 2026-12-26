#include "ASM.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <unordered_map>
#include <vector>

namespace {

struct InstructionAllocations {
  std::vector<asmc::Instruction *> objects;
  void *pending = nullptr;
  std::size_t pendingSize = 0;
  unsigned int activeScopes = 0;
};

thread_local InstructionAllocations instructionAllocations;

void trackInstruction(asmc::Instruction *instruction) {
  if (instructionAllocations.pending == nullptr)
    return;
  const auto address = reinterpret_cast<std::uintptr_t>(instruction);
  const auto begin =
      reinterpret_cast<std::uintptr_t>(instructionAllocations.pending);
  if (address >= begin && address < begin + instructionAllocations.pendingSize)
    instructionAllocations.objects.push_back(instruction);
  instructionAllocations.pending = nullptr;
  instructionAllocations.pendingSize = 0;
}

void untrackInstruction(asmc::Instruction *instruction) {
  if (instructionAllocations.objects.empty())
    return;
  if (instructionAllocations.objects.back() == instruction) {
    instructionAllocations.objects.pop_back();
    return;
  }
  auto found = std::find(instructionAllocations.objects.begin(),
                         instructionAllocations.objects.end(), instruction);
  if (found != instructionAllocations.objects.end())
    instructionAllocations.objects.erase(found);
}

} // namespace

asmc::InstructionAllocationScope::InstructionAllocationScope()
    : checkpoint(instructionAllocations.objects.size()) {
  ++instructionAllocations.activeScopes;
}

asmc::InstructionAllocationScope::~InstructionAllocationScope() {
  while (instructionAllocations.objects.size() > checkpoint)
    delete instructionAllocations.objects.back();
  --instructionAllocations.activeScopes;
}

void *asmc::Instruction::operator new(std::size_t size) {
  void *allocation = ::operator new(size);
  if (instructionAllocations.activeScopes > 0) {
    instructionAllocations.pending = allocation;
    instructionAllocations.pendingSize = size;
  }
  return allocation;
}

void asmc::Instruction::operator delete(void *ptr) noexcept {
  ::operator delete(ptr);
}

void asmc::Instruction::operator delete(void *ptr, std::size_t) noexcept {
  ::operator delete(ptr);
}

asmc::Instruction::Instruction() { trackInstruction(this); }

asmc::Instruction::Instruction(const Instruction &other)
    : logicalLine(other.logicalLine) {
  trackInstruction(this);
}

asmc::Instruction::~Instruction() { untrackInstruction(this); }

std::string asmc::Instruction::toString() { return (""); }

std::string asmc::SysCall::toString() { return "\tsyscall\t\n"; }

std::string asmc::Label::toString() { return this->label + ":\n"; }

std::string asmc::Sete::toString() { return "\tsete\t" + this->op + "\n"; }

std::string asmc::Setne::toString() { return "\tsetne\t" + this->op + "\n"; }

std::string asmc::Setg::toString() { return "\tsetg\t" + this->op + "\n"; }

std::string asmc::Setge::toString() { return "\tsetge\t" + this->op + "\n"; }

std::string asmc::Setl::toString() { return "\tsetl\t" + this->op + "\n"; }

std::string asmc::Setle::toString() { return "\tsetle\t" + this->op + "\n"; }

std::string asmc::Setb::toString() { return "\tsetb\t" + this->op + "\n"; }

std::string asmc::Setbe::toString() { return "\tsetbe\t" + this->op + "\n"; }

std::string asmc::Seta::toString() { return "\tseta\t" + this->op + "\n"; }

std::string asmc::Setae::toString() { return "\tsetae\t" + this->op + "\n"; }

std::string asmc::LinkTask::toString() {
  return "." + this->command + "\t" + this->operand + "\n";
}

std::string asmc::Call::toString() {
  return "\tcall\t" + this->function + "\n";
}

std::string asmc::TailJmp::toString() {
  return "\tleave\n\tjmp\t" + this->to + "\n";
}

std::string asmc::Cmov::toString() {
  return "\tcmov" + this->cc + "\t" + this->from + ", " + this->to + "\n";
}

std::string asmc::Mov::toString() {
  std::string size = "";
  switch (this->size) {
  case asmc::Byte:
    size = "b";
    break;
  case asmc::Word:
    size = "w";
    break;
  case asmc::DWord:
    size = "l";
    break;
  case asmc::QWord:
    size = "q";
    break;
  case asmc::AUTO:
    size = "";
    break;
  default:
    size = "";
    break;
  }
  if (this->op == asmc::Float)
    return "\tmovss"
           "\t" +
           this->from + ", " + this->to + "\n";
  return "\tmov" + size + "\t" + this->from + ", " + this->to + "\n";
}

std::string asmc::Xor::toString() {
  std::string size = "";
  switch (this->size) {
  case asmc::Byte:
    size = "b";
    break;
  case asmc::Word:
    size = "w";
    break;
  case asmc::DWord:
    size = "l";
    break;
  case asmc::QWord:
    size = "q";
    break;
  case asmc::AUTO:
    size = "";
    break;
  default:
    size = "";
    break;
  }
  return "\txor" + size + "\t" + this->op1 + ", " + this->op2 + "\n";
}

std::string asmc::Movzbl::toString() {
  return "\tmovzbl\t" + this->from + ", " + this->to + "\n";
}

std::string asmc::Cmp::toString() {
  std::string size = "";
  switch (this->size) {
  case asmc::Byte:
    size = "b";
    break;
  case asmc::Word:
    size = "w";
    break;
  case asmc::DWord:
    size = "l";
    break;
  case asmc::QWord:
    size = "q";
    break;
  case asmc::AUTO:
    size = "";
    break;
  default:
    size = "";
    break;
  }

  std::string command = "\tcmp";
  if (this->op == asmc::Float) {
    command = "\tucomiss";
    size = "";
  };
  return command + size + "\t" + this->from + ", " + this->to + "\n";
}

std::string asmc::Lea::toString() {
  return "\tlea\t" + this->from + ", " + this->to + "\n";
}

std::string asmc::Movq::toString() {
  return "\tmovq\t" + this->from + ", " + this->to + "\n";
}

std::string asmc::Movdqu::toString() {
  return "\tmovdqu\t" + this->from + ", " + this->to + "\n";
}

std::string asmc::Jmp::toString() { return "\tjmp\t" + this->to + "\n"; }

std::string asmc::Jne::toString() { return "\tjne\t" + this->to + "\n"; }

std::string asmc::Je::toString() { return "\tje\t" + this->to + "\n"; }

std::string asmc::Jl::toString() { return "\tjl\t" + this->to + "\n"; }

std::string asmc::Jle::toString() { return "\tjle\t" + this->to + "\n"; }

std::string asmc::Jg::toString() { return "\tjg\t" + this->to + "\n"; }

std::string asmc::Jge::toString() { return "\tjge\t" + this->to + "\n"; }

std::string asmc::Movl::toString() {
  return "\tmovl\t" + this->from + ", " + this->to + "\n";
}

std::string asmc::StringLiteral::toString() {
  // The scanner stores escape sequences pre-escaped (a source `\n` is the
  // two characters backslash+n and a source `\"` is backslash+quote), so a
  // backslash and the character after it are copied verbatim and keep
  // working as assembler escapes. A bare `"` in the value, which is legal
  // inside a backtick string, must be escaped or it terminates the .asciz
  // early (and flips the quote tracking in the output sanitizer, which
  // then eats spaces that are actually inside the string). Raw control
  // bytes stored from escapes like \t or \0 must be re-escaped as well, or
  // the directive the assembler reads is truncated or invalid.
  std::string escaped;
  for (std::size_t i = 0; i < this->value.size(); ++i) {
    const char c = this->value[i];
    if (c == '\\' && i + 1 < this->value.size()) {
      escaped += c;
      escaped += this->value[++i];
    } else if (c == '\\') {
      escaped += "\\\\";
    } else if (c == '"') {
      escaped += "\\\"";
    } else if (c == '\t') {
      escaped += "\\t";
    } else if (c == '\r') {
      escaped += "\\r";
    } else if (c == '\0') {
      escaped += "\\000";
    } else if (static_cast<unsigned char>(c) < 0x20 ||
               static_cast<unsigned char>(c) == 0x7f) {
      const char digits[] = "01234567";
      const auto byte = static_cast<unsigned char>(c);
      escaped += '\\';
      escaped += digits[(byte >> 6) & 0x3];
      escaped += digits[(byte >> 3) & 0x7];
      escaped += digits[byte & 0x7];
    } else {
      escaped += c;
    }
  }
  return "\t.asciz\t \"" + escaped + "\"\n";
}

std::string asmc::FloatLiteral::toString() {
  return "\t.float\t" + this->value + "\n";
}

std::string asmc::Add::toString() {
  std::string size = "";
  switch (this->size) {
  case asmc::Byte:
    size = "b";
    break;
  case asmc::Word:
    size = "w";
    break;
  case asmc::DWord:
    size = "l";
    break;
  case asmc::QWord:
    size = "q";
    break;
  case asmc::AUTO:
    size = "q";
    break;
  default:
    size = "";
    break;
  }

  if (this->opType == asmc::Float)
    return "\taddss\t" + this->op1 + ", " + this->op2 + "\n";
  return "\tadd" + size + "\t" + this->op1 + ", " + this->op2 + "\n";
}

std::string asmc::Sub::toString() {
  std::string size = "";
  switch (this->size) {
  case asmc::Byte:
    size = "b";
    break;
  case asmc::Word:
    size = "w";
    break;
  case asmc::DWord:
    size = "l";
    break;
  case asmc::QWord:
    size = "q";
    break;
  case asmc::AUTO:
    size = "q";
    break;
  default:
    size = "";
    break;
  }
  if (this->opType == asmc::Float)
    return "\tsubss\t" + this->op1 + ", " + this->op2 + "\n";
  return "\tsub" + size + "\t" + this->op1 + ", " + this->op2 + "\n";
}

std::string asmc::Mul::toString() {
  if (this->opType == asmc::Float)
    return "\tmulss\t" + this->op1 + ", " + this->op2 + "\n";
  return "\timul\t" + this->op1 + ", " + this->op2 + "\n";
}

std::string asmc::And::toString() {
  std::string size = "";
  switch (this->size) {
  case asmc::Byte:
    size = "b";
    break;
  case asmc::Word:
    size = "w";
    break;
  case asmc::DWord:
    size = "l";
    break;
  case asmc::QWord:
    size = "q";
    break;
  case asmc::AUTO:
    size = "q";
    break;
  default:
    size = "l";
    break;
  }
  return "\tand" + size + "\t" + this->op1 + ", " + this->op2 + "\n";
}

std::string asmc::Or::toString() {
  std::string size = "";
  switch (this->size) {
  case asmc::Byte:
    size = "b";
    break;
  case asmc::Word:
    size = "w";
    break;
  case asmc::DWord:
    size = "l";
    break;
  case asmc::QWord:
    size = "q";
    break;
  case asmc::AUTO:
    size = "q";
    break;
  default:
    size = "l";
    break;
  }
  return "\tor" + size + "\t" + this->op1 + ", " + this->op2 + "\n";
}

std::string asmc::Sal::toString() {
  std::string size = "";
  switch (this->size) {
  case asmc::Byte:
    size = "b";
    break;
  case asmc::Word:
    size = "w";
    break;
  case asmc::DWord:
    size = "l";
    break;
  case asmc::QWord:
    size = "q";
    break;
  case asmc::AUTO:
    size = "q";
    break;
  default:
    size = "l";
    break;
  }
  return "\tsal" + size + "\t" + this->op1 + ", " + this->op2 + "\n";
}

std::string asmc::Sar::toString() {
  std::string size = "";
  switch (this->size) {
  case asmc::Byte:
    size = "b";
    break;
  case asmc::Word:
    size = "w";
    break;
  case asmc::DWord:
    size = "l";
    break;
  case asmc::QWord:
    size = "q";
    break;
  case asmc::AUTO:
    size = "q";
    break;
  default:
    size = "l";
    break;
  }
  return "\tsar" + size + "\t" + this->op1 + ", " + this->op2 + "\n";
}

std::string asmc::Div::toString() {
  if (this->opType == asmc::Float)
    return "\tdivss\t" + this->op1 + ", " + this->op2 + "\n";

  // The dividend lives in the accumulator pair (ax, dx:ax, edx:eax or
  // rdx:rax, by size). Signed division sign-extends the accumulator into
  // the high half; unsigned division zeroes the high half instead.
  if (this->isUnsigned) {
    std::string extend = "";
    switch (this->size) {
    case asmc::Byte:
      extend = "\txor\t%ah, %ah\n";
      break;
    case asmc::Word:
      extend = "\txor\t%dx, %dx\n";
      break;
    default:
      extend = "\txor\t%rdx, %rdx\n";
      break;
    }
    return extend + "\tdiv\t" + this->op1 + "\n";
  }

  std::string extend = "";
  switch (this->size) {
  case asmc::Byte:
    extend = "\tcbw\n";
    break;
  case asmc::Word:
    extend = "\tcwd\n";
    break;
  case asmc::QWord:
    extend = "\tcqto\n";
    break;
  default:
    extend = "\tcltd\n";
    break;
  }
  return extend + "\tidiv\t" + this->op1 + "\n";
}

std::string asmc::Shr::toString() {
  std::string size = "";
  switch (this->size) {
  case asmc::Byte:
    size = "b";
    break;
  case asmc::Word:
    size = "w";
    break;
  case asmc::DWord:
    size = "l";
    break;
  case asmc::QWord:
    size = "q";
    break;
  case asmc::AUTO:
    size = "q";
    break;
  default:
    size = "l";
    break;
  }
  return "\tshr" + size + "\t" + this->op1 + ", " + this->op2 + "\n";
}

std::string asmc::Subq::toString() {
  return "\tsubq\t" + this->op1 + ", " + this->op2 + "\n";
}

std::string asmc::Push::toString() {
  std::string size = "q";
  switch (this->size) {
  case asmc::Byte:
    size = "b";
    break;
  case asmc::Word:
    size = "w";
    break;
  case asmc::DWord:
    size = "l";
    break;
  case asmc::QWord:
    size = "q";
    break;
  case asmc::AUTO:
    size = "q";
    break;
  default:
    size = "q";
    break;
  }
  return "\tpushq\t" + this->op + "\n";
}

std::string asmc::Pop::toString() {
  std::string size = "q";
  switch (this->size) {
  case asmc::Byte:
    size = "b";
    break;
  case asmc::Word:
    size = "w";
    break;
  case asmc::DWord:
    size = "l";
    break;
  case asmc::QWord:
    size = "q";
    break;
  case asmc::AUTO:
    size = "q";
    break;
  default:
    size = "q";
    break;
  }
  return "\tpopq\t" + this->op + "\n";
}

std::string asmc::Return::toString() { return "\tleave\n\tret\n"; }

std::string asmc::Define::toString() {
  return ".def\t" + this->name + "; .scl\t 2; .type\t" +
         std::to_string(this->type) + ".val\t" + this->value + "; .endef\n";
}

void asmc::File::operator<<(asmc::File file) {
  this->linker.stitchMove(std::move(file.linker));
  this->text.istitchMove(std::move(file.text));
  this->bss.stitchMove(std::move(file.bss));
  this->data.stitchMove(std::move(file.data));
  if (!this->hasLambda && file.hasLambda) {
    this->hasLambda = true;
    this->lambdas = new asmc::File;
  }
  if (file.hasLambda) {
    this->hasLambda = true;
    *this->lambdas << *file.lambdas;
  }
}

void asmc::File::cstitch(asmc::File file) {
  this->linker.stitchMove(std::move(file.linker));
  this->text.istitchMove(std::move(file.text));
  this->bss.stitchMove(std::move(file.bss));
  this->data.stitchMove(std::move(file.data));
}

void asmc::File::operator>>(asmc::File file) {
  this->linker.stitchMove(std::move(file.linker));
  this->text.stitchMove(std::move(file.text));
  this->bss.stitchMove(std::move(file.bss));
  this->data.stitchMove(std::move(file.data));
  if (!this->hasLambda && file.hasLambda) {
    this->hasLambda = true;
    this->lambdas = new asmc::File();
  }
  if (file.hasLambda && file.lambdas != nullptr) {
    this->hasLambda = true;
    this->lambdas->operator<<(*file.lambdas);
  }
}

void asmc::File::collect() {
  if (this->hasLambda && this->lambdas != nullptr) {
    this->lambdas->collect();
    this->cstitch(*this->lambdas);
    delete this->lambdas;
  }
  this->optimize();
}

namespace {

bool peepholeEnabledFlag = true;

// Canonical identity for a register token ("%rax", "%eax", "%r15d", ...).
// Sub-registers map to their 64-bit register; the high-byte registers
// (%ah/%bh/%ch/%dh) keep their own identity because writing one does not
// overwrite the full register. Returns "" for non-register text.
std::string canonRegister(const std::string &token) {
  if (token.size() < 2 || token[0] != '%')
    return "";
  const std::string r = token.substr(1);
  if (r.rfind("xmm", 0) == 0)
    return r;
  static const std::unordered_map<std::string, std::string> table = {
      {"rax", "rax"}, {"eax", "rax"},  {"ax", "rax"},   {"al", "rax"},
      {"rbx", "rbx"}, {"ebx", "rbx"},  {"bx", "rbx"},   {"bl", "rbx"},
      {"rcx", "rcx"}, {"ecx", "rcx"},  {"cx", "rcx"},   {"cl", "rcx"},
      {"rdx", "rdx"}, {"edx", "rdx"},  {"dx", "rdx"},   {"dl", "rdx"},
      {"rsi", "rsi"}, {"esi", "rsi"},  {"si", "rsi"},   {"sil", "rsi"},
      {"rdi", "rdi"}, {"edi", "rdi"},  {"di", "rdi"},   {"dil", "rdi"},
      {"rbp", "rbp"}, {"ebp", "rbp"},  {"bp", "rbp"},   {"bpl", "rbp"},
      {"rsp", "rsp"}, {"esp", "rsp"},  {"sp", "rsp"},   {"spl", "rsp"},
      {"r8", "r8"},   {"r8d", "r8"},   {"r8w", "r8"},   {"r8b", "r8"},
      {"r9", "r9"},   {"r9d", "r9"},   {"r9w", "r9"},   {"r9b", "r9"},
      {"r10", "r10"}, {"r10d", "r10"}, {"r10w", "r10"}, {"r10b", "r10"},
      {"r11", "r11"}, {"r11d", "r11"}, {"r11w", "r11"}, {"r11b", "r11"},
      {"r12", "r12"}, {"r12d", "r12"}, {"r12w", "r12"}, {"r12b", "r12"},
      {"r13", "r13"}, {"r13d", "r13"}, {"r13w", "r13"}, {"r13b", "r13"},
      {"r14", "r14"}, {"r14d", "r14"}, {"r14w", "r14"}, {"r14b", "r14"},
      {"r15", "r15"}, {"r15d", "r15"}, {"r15w", "r15"}, {"r15b", "r15"}};
  const auto it = table.find(r);
  return it == table.end() ? r : it->second;
}

// Every register an operand string mentions (address registers included).
std::set<std::string> registersIn(const std::string &operand) {
  std::set<std::string> result;
  for (std::size_t i = 0; i < operand.size(); ++i) {
    if (operand[i] != '%')
      continue;
    std::size_t j = i + 1;
    while (j < operand.size() &&
           (std::isalnum(static_cast<unsigned char>(operand[j]))))
      ++j;
    const std::string canon = canonRegister(operand.substr(i, j - i));
    if (!canon.empty())
      result.insert(canon);
    i = j;
  }
  return result;
}

// True when the operand is exactly one register ("%rax", "%r15d", ...).
bool plainRegister(const std::string &operand, std::string &canon) {
  if (operand.size() < 2 || operand[0] != '%')
    return false;
  for (std::size_t i = 1; i < operand.size(); ++i)
    if (!std::isalnum(static_cast<unsigned char>(operand[i])))
      return false;
  canon = canonRegister(operand);
  return !canon.empty();
}

struct Effects {
  std::set<std::string> reads;
  std::set<std::string> writes;
  bool barrier = false;     // ends a basic block / unmodeled side effects
  bool transparent = false; // no effect at all (coverage points)
};

Effects effectsOf(asmc::Instruction *inst) {
  Effects fx;
  std::string canon;
  if (dynamic_cast<asmc::CoveragePoint *>(inst) != nullptr) {
    fx.transparent = true;
    return fx;
  }
  if (dynamic_cast<asmc::Label *>(inst) != nullptr ||
      dynamic_cast<asmc::Jmp *>(inst) != nullptr ||
      dynamic_cast<asmc::Je *>(inst) != nullptr ||
      dynamic_cast<asmc::Jne *>(inst) != nullptr ||
      dynamic_cast<asmc::Jl *>(inst) != nullptr ||
      dynamic_cast<asmc::Jle *>(inst) != nullptr ||
      dynamic_cast<asmc::Jg *>(inst) != nullptr ||
      dynamic_cast<asmc::Jge *>(inst) != nullptr ||
      dynamic_cast<asmc::Call *>(inst) != nullptr ||
      dynamic_cast<asmc::TailJmp *>(inst) != nullptr ||
      dynamic_cast<asmc::Return *>(inst) != nullptr ||
      dynamic_cast<asmc::SysCall *>(inst) != nullptr ||
      dynamic_cast<asmc::Div *>(inst) != nullptr) {
    fx.barrier = true;
    return fx;
  }
  if (auto *cmov = dynamic_cast<asmc::Cmov *>(inst)) {
    // cmov reads its source and (conditionally) overwrites its
    // destination, whose old value survives when the condition is
    // false: model the destination as read AND written so no earlier
    // write to it is treated as dead and no later read loses it.
    fx.reads = registersIn(cmov->from);
    for (const auto &r : registersIn(cmov->to))
      fx.reads.insert(r);
    if (plainRegister(cmov->to, canon))
      fx.writes.insert(canon);
    return fx;
  }
  if (auto *mov = dynamic_cast<asmc::Mov *>(inst)) {
    fx.reads = registersIn(mov->from);
    if (plainRegister(mov->to, canon))
      fx.writes.insert(canon);
    else
      for (const auto &r : registersIn(mov->to))
        fx.reads.insert(r);
    return fx;
  }
  if (auto *mov = dynamic_cast<asmc::Movl *>(inst)) {
    fx.reads = registersIn(mov->from);
    if (plainRegister(mov->to, canon))
      fx.writes.insert(canon);
    else
      for (const auto &r : registersIn(mov->to))
        fx.reads.insert(r);
    return fx;
  }
  if (auto *mov = dynamic_cast<asmc::Movq *>(inst)) {
    fx.reads = registersIn(mov->from);
    if (plainRegister(mov->to, canon))
      fx.writes.insert(canon);
    else
      for (const auto &r : registersIn(mov->to))
        fx.reads.insert(r);
    return fx;
  }
  if (auto *mov = dynamic_cast<asmc::Movzbl *>(inst)) {
    fx.reads = registersIn(mov->from);
    if (plainRegister(mov->to, canon))
      fx.writes.insert(canon);
    else
      for (const auto &r : registersIn(mov->to))
        fx.reads.insert(r);
    return fx;
  }
  if (auto *lea = dynamic_cast<asmc::Lea *>(inst)) {
    fx.reads = registersIn(lea->from);
    if (plainRegister(lea->to, canon))
      fx.writes.insert(canon);
    else
      for (const auto &r : registersIn(lea->to))
        fx.reads.insert(r);
    return fx;
  }
  if (auto *arith = dynamic_cast<asmc::ArithInst *>(inst)) {
    fx.reads = registersIn(arith->op1);
    for (const auto &r : registersIn(arith->op2))
      fx.reads.insert(r);
    if (plainRegister(arith->op2, canon))
      fx.writes.insert(canon);
    return fx;
  }
  if (auto *sub = dynamic_cast<asmc::Subq *>(inst)) {
    fx.reads = registersIn(sub->op1);
    for (const auto &r : registersIn(sub->op2))
      fx.reads.insert(r);
    if (plainRegister(sub->op2, canon))
      fx.writes.insert(canon);
    return fx;
  }
  if (auto *cmp = dynamic_cast<asmc::Cmp *>(inst)) {
    fx.reads = registersIn(cmp->from);
    for (const auto &r : registersIn(cmp->to))
      fx.reads.insert(r);
    return fx;
  }
  if (auto *push = dynamic_cast<asmc::Push *>(inst)) {
    fx.reads = registersIn(push->op);
    return fx;
  }
  if (auto *pop = dynamic_cast<asmc::Pop *>(inst)) {
    if (plainRegister(pop->op, canon))
      fx.writes.insert(canon);
    else
      fx.reads = registersIn(pop->op);
    return fx;
  }
  // Setcc writes only the low byte of its operand and depends on flags:
  // model it as reading and writing the register so it blocks elimination
  // in both directions.
  if (dynamic_cast<asmc::Sete *>(inst) != nullptr ||
      dynamic_cast<asmc::Setne *>(inst) != nullptr ||
      dynamic_cast<asmc::Setl *>(inst) != nullptr ||
      dynamic_cast<asmc::Setle *>(inst) != nullptr ||
      dynamic_cast<asmc::Setg *>(inst) != nullptr ||
      dynamic_cast<asmc::Setge *>(inst) != nullptr ||
      dynamic_cast<asmc::Setb *>(inst) != nullptr ||
      dynamic_cast<asmc::Setbe *>(inst) != nullptr ||
      dynamic_cast<asmc::Seta *>(inst) != nullptr ||
      dynamic_cast<asmc::Setae *>(inst) != nullptr) {
    const std::string op = inst->toString();
    fx.reads = registersIn(op);
    fx.writes = fx.reads;
    return fx;
  }
  fx.barrier = true; // anything unmodeled is treated conservatively
  return fx;
}

bool isMovFamily(asmc::Instruction *inst) {
  return dynamic_cast<asmc::Mov *>(inst) != nullptr ||
         dynamic_cast<asmc::Movl *>(inst) != nullptr ||
         dynamic_cast<asmc::Movq *>(inst) != nullptr;
}

bool movOperands(asmc::Instruction *inst, std::string &from, std::string &to,
                 asmc::Size &size) {
  if (auto *mov = dynamic_cast<asmc::Mov *>(inst)) {
    from = mov->from;
    to = mov->to;
    size = mov->size;
    return true;
  }
  if (auto *mov = dynamic_cast<asmc::Movl *>(inst)) {
    from = mov->from;
    to = mov->to;
    size = asmc::DWord;
    return true;
  }
  if (auto *mov = dynamic_cast<asmc::Movq *>(inst)) {
    from = mov->from;
    to = mov->to;
    size = asmc::QWord;
    return true;
  }
  return false;
}

void setMovFrom(asmc::Instruction *inst, const std::string &from) {
  if (auto *mov = dynamic_cast<asmc::Mov *>(inst))
    mov->from = from;
  else if (auto *mov = dynamic_cast<asmc::Movl *>(inst))
    mov->from = from;
  else if (auto *mov = dynamic_cast<asmc::Movq *>(inst))
    mov->from = from;
}

bool isSelfMov(asmc::Instruction *inst) {
  std::string from, to;
  asmc::Size size;
  return movOperands(inst, from, to, size) && from == to;
}

} // namespace

void asmc::setPeepholeEnabled(bool enabled) { peepholeEnabledFlag = enabled; }

bool asmc::peepholeEnabled() { return peepholeEnabledFlag; }

// ---------------------------------------------------------------------------
// Asm-level function inlining (frame merging over the structured
// instruction list). See OPT-DESIGN.md for the full design.
//
// The pass runs inside File::optimize(), before the peephole rules, so
// the peephole set re-runs over every merged body. Visibility is
// limited to the module being collected: build() compiles one module
// per File and project modules are cached independently, so no
// whole-program collection point exists. That is less limiting than it
// sounds — generic instantiations are materialized into the importing
// module's File, so the hot generic chains (unordered_map / Vector /
// option for a concrete instantiation) are same-module here. The
// callees that stay out of reach are non-generic functions defined in
// other modules (e.g. concurrency's Lock_guard, which contains calls
// and would not be a leaf anyway).
//
// A callee is eligible when, over its REACHABLE instructions:
//   - it is a leaf (no Call / SysCall),
//   - its prologue is the exact codegen shape
//     (push %rbp; mov %rsp,%rbp; push %rbx; subq $N,%rsp),
//   - every %rbp operand is a plain -N(%rbp) frame slot, %rbp/%rsp are
//     never used as values or written, and no lea takes the address of
//     a frame slot (its result could escape),
//   - every jump target is a label defined inside the body, and no
//     body label is referenced from outside the function,
//   - a stack-depth abstract interpretation over the body CFG finds a
//     unique push/pop depth at every instruction and depth 0 at every
//     Return (so the merged body is stack-neutral at the call site),
//   - the body is at most kInlineMaxBodyInsts instructions.
// Frame merging: the caller keeps its own frame; its prologue subq is
// grown by a 16-byte-rounded reservation per inline site, and every
// callee -N(%rbp) operand is rebased by (caller frame extent + the
// site's reservation base). The callee's prologue is dropped (its
// argument spills stay — they read the same argument registers the
// caller set up for the call), its saved-%rbx slot becomes part of the
// reserved region, each Return becomes a jump to a fresh continuation
// label, and all callee labels are renamed unique per site. Two sweeps
// run, so a function that becomes a leaf because its own callee was
// inlined (mixHash after mix64) can itself be inlined in sweep 2.
// ---------------------------------------------------------------------------

namespace {

// Default ON. The inliner is verified sound (full runtime suites,
// MALLOC_PERTURB_ checks, bench checksums, behavioral unit tests). The
// ownership/lifecycle regression tests that once asserted on the
// emitted `call` instructions for del/endScope and other small leaf
// calls — which inlining legitimately splices away — now assert
// behavior instead of codegen shape, so the pass ships enabled; the
// driver can turn it off with --no-opt-inline.
bool inlineEnabledFlag = true;

constexpr std::size_t kInlineMaxBodyInsts = 256;
constexpr std::size_t kInlineMaxCallerGrowth = 1024;
constexpr long kInlineMaxFrameReserve = 4096;
constexpr int kInlineSweeps = 2;

std::map<std::string, long> inlineStatsCounts;
long inlineStatsPrintedSites = 0;

bool inlineStatsRequested() {
  static const bool requested = std::getenv("AFLAT_INLINE_STATS") != nullptr;
  return requested;
}

void printInlineStatsDelta() {
  if (!inlineStatsRequested())
    return;
  long total = 0;
  for (const auto &entry : inlineStatsCounts)
    total += entry.second;
  if (total == inlineStatsPrintedSites)
    return;
  inlineStatsPrintedSites = total;
  std::fprintf(stderr, "[inline-stats] cumulative inlined sites: %ld\n", total);
  for (const auto &entry : inlineStatsCounts)
    std::fprintf(stderr, "[inline-stats]   %s x%ld\n", entry.first.c_str(),
                 entry.second);
}

// --- operand helpers -------------------------------------------------------

// Matches exactly "-<digits>(%rbp)" and returns the offset magnitude.
bool parseFrameOperand(const std::string &s, long &n) {
  if (s.size() < 8 || s[0] != '-')
    return false;
  if (s.compare(s.size() - 6, 6, "(%rbp)") != 0)
    return false;
  const std::string digits = s.substr(1, s.size() - 7);
  if (digits.empty())
    return false;
  for (char c : digits)
    if (!std::isdigit(static_cast<unsigned char>(c)))
      return false;
  n = std::stol(digits);
  return true;
}

std::string rebaseOperand(const std::string &s, long delta) {
  long n = 0;
  if (!parseFrameOperand(s, n))
    return s;
  return "-" + std::to_string(delta + n) + "(%rbp)";
}

// Pointers to every operand string field of an instruction (jump
// targets and label names are NOT operands and are handled separately).
std::vector<const std::string *> operandFields(const asmc::Instruction *inst) {
  std::vector<const std::string *> fields;
  auto two = [&fields](const std::string *a, const std::string *b) {
    fields.push_back(a);
    fields.push_back(b);
  };
  if (auto *p = dynamic_cast<const asmc::Mov *>(inst))
    two(&p->from, &p->to);
  else if (auto *p = dynamic_cast<const asmc::Movl *>(inst))
    two(&p->from, &p->to);
  else if (auto *p = dynamic_cast<const asmc::Movq *>(inst))
    two(&p->from, &p->to);
  else if (auto *p = dynamic_cast<const asmc::Movzbl *>(inst))
    two(&p->from, &p->to);
  else if (auto *p = dynamic_cast<const asmc::Movdqu *>(inst))
    two(&p->from, &p->to);
  else if (auto *p = dynamic_cast<const asmc::Lea *>(inst))
    two(&p->from, &p->to);
  else if (auto *p = dynamic_cast<const asmc::Cmp *>(inst))
    two(&p->from, &p->to);
  else if (auto *p = dynamic_cast<const asmc::Push *>(inst))
    fields.push_back(&p->op);
  else if (auto *p = dynamic_cast<const asmc::Pop *>(inst))
    fields.push_back(&p->op);
  else if (auto *p = dynamic_cast<const asmc::Subq *>(inst))
    two(&p->op1, &p->op2);
  else if (auto *p = dynamic_cast<const asmc::ArithInst *>(inst))
    two(&p->op1, &p->op2);
  else if (dynamic_cast<const asmc::Sete *>(inst) != nullptr ||
           dynamic_cast<const asmc::Setne *>(inst) != nullptr ||
           dynamic_cast<const asmc::Setl *>(inst) != nullptr ||
           dynamic_cast<const asmc::Setle *>(inst) != nullptr ||
           dynamic_cast<const asmc::Setg *>(inst) != nullptr ||
           dynamic_cast<const asmc::Setge *>(inst) != nullptr ||
           dynamic_cast<const asmc::Setb *>(inst) != nullptr ||
           dynamic_cast<const asmc::Setbe *>(inst) != nullptr ||
           dynamic_cast<const asmc::Seta *>(inst) != nullptr ||
           dynamic_cast<const asmc::Setae *>(inst) != nullptr) {
    // Setcc stores its operand only in the printed text; recover it by
    // re-reading the field through the concrete classes below.
    if (auto *q = dynamic_cast<const asmc::Sete *>(inst))
      fields.push_back(&q->op);
    else if (auto *q = dynamic_cast<const asmc::Setne *>(inst))
      fields.push_back(&q->op);
    else if (auto *q = dynamic_cast<const asmc::Setl *>(inst))
      fields.push_back(&q->op);
    else if (auto *q = dynamic_cast<const asmc::Setle *>(inst))
      fields.push_back(&q->op);
    else if (auto *q = dynamic_cast<const asmc::Setg *>(inst))
      fields.push_back(&q->op);
    else if (auto *q = dynamic_cast<const asmc::Setge *>(inst))
      fields.push_back(&q->op);
    else if (auto *q = dynamic_cast<const asmc::Setb *>(inst))
      fields.push_back(&q->op);
    else if (auto *q = dynamic_cast<const asmc::Setbe *>(inst))
      fields.push_back(&q->op);
    else if (auto *q = dynamic_cast<const asmc::Seta *>(inst))
      fields.push_back(&q->op);
    else if (auto *q = dynamic_cast<const asmc::Setae *>(inst))
      fields.push_back(&q->op);
  }
  return fields;
}

std::vector<std::string *> operandFieldsMut(asmc::Instruction *inst) {
  std::vector<const std::string *> constFields = operandFields(inst);
  std::vector<std::string *> fields;
  fields.reserve(constFields.size());
  for (const std::string *f : constFields)
    fields.push_back(const_cast<std::string *>(f));
  return fields;
}

std::string *jumpTargetOf(asmc::Instruction *inst) {
  if (auto *j = dynamic_cast<asmc::Jmp *>(inst))
    return &j->to;
  if (auto *j = dynamic_cast<asmc::Je *>(inst))
    return &j->to;
  if (auto *j = dynamic_cast<asmc::Jne *>(inst))
    return &j->to;
  if (auto *j = dynamic_cast<asmc::Jl *>(inst))
    return &j->to;
  if (auto *j = dynamic_cast<asmc::Jle *>(inst))
    return &j->to;
  if (auto *j = dynamic_cast<asmc::Jg *>(inst))
    return &j->to;
  if (auto *j = dynamic_cast<asmc::Jge *>(inst))
    return &j->to;
  return nullptr;
}

// Deep copy for the instruction types the inliner may move. Returns
// nullptr for anything else; a callee containing one is ineligible.
asmc::Instruction *cloneForInline(asmc::Instruction *inst) {
  if (auto *p = dynamic_cast<asmc::Mov *>(inst))
    return new asmc::Mov(*p);
  if (auto *p = dynamic_cast<asmc::Movl *>(inst))
    return new asmc::Movl(*p);
  if (auto *p = dynamic_cast<asmc::Movq *>(inst))
    return new asmc::Movq(*p);
  if (auto *p = dynamic_cast<asmc::Movzbl *>(inst))
    return new asmc::Movzbl(*p);
  if (auto *p = dynamic_cast<asmc::Movdqu *>(inst))
    return new asmc::Movdqu(*p);
  if (auto *p = dynamic_cast<asmc::Lea *>(inst))
    return new asmc::Lea(*p);
  if (auto *p = dynamic_cast<asmc::Cmp *>(inst))
    return new asmc::Cmp(*p);
  if (auto *p = dynamic_cast<asmc::Jmp *>(inst))
    return new asmc::Jmp(*p);
  if (auto *p = dynamic_cast<asmc::Je *>(inst))
    return new asmc::Je(*p);
  if (auto *p = dynamic_cast<asmc::Jne *>(inst))
    return new asmc::Jne(*p);
  if (auto *p = dynamic_cast<asmc::Jl *>(inst))
    return new asmc::Jl(*p);
  if (auto *p = dynamic_cast<asmc::Jle *>(inst))
    return new asmc::Jle(*p);
  if (auto *p = dynamic_cast<asmc::Jg *>(inst))
    return new asmc::Jg(*p);
  if (auto *p = dynamic_cast<asmc::Jge *>(inst))
    return new asmc::Jge(*p);
  if (auto *p = dynamic_cast<asmc::Sete *>(inst))
    return new asmc::Sete(*p);
  if (auto *p = dynamic_cast<asmc::Setne *>(inst))
    return new asmc::Setne(*p);
  if (auto *p = dynamic_cast<asmc::Setl *>(inst))
    return new asmc::Setl(*p);
  if (auto *p = dynamic_cast<asmc::Setle *>(inst))
    return new asmc::Setle(*p);
  if (auto *p = dynamic_cast<asmc::Setg *>(inst))
    return new asmc::Setg(*p);
  if (auto *p = dynamic_cast<asmc::Setge *>(inst))
    return new asmc::Setge(*p);
  if (auto *p = dynamic_cast<asmc::Setb *>(inst))
    return new asmc::Setb(*p);
  if (auto *p = dynamic_cast<asmc::Setbe *>(inst))
    return new asmc::Setbe(*p);
  if (auto *p = dynamic_cast<asmc::Seta *>(inst))
    return new asmc::Seta(*p);
  if (auto *p = dynamic_cast<asmc::Setae *>(inst))
    return new asmc::Setae(*p);
  if (auto *p = dynamic_cast<asmc::Push *>(inst))
    return new asmc::Push(*p);
  if (auto *p = dynamic_cast<asmc::Pop *>(inst))
    return new asmc::Pop(*p);
  if (auto *p = dynamic_cast<asmc::Add *>(inst))
    return new asmc::Add(*p);
  if (auto *p = dynamic_cast<asmc::Sub *>(inst))
    return new asmc::Sub(*p);
  if (auto *p = dynamic_cast<asmc::Mul *>(inst))
    return new asmc::Mul(*p);
  if (auto *p = dynamic_cast<asmc::Div *>(inst))
    return new asmc::Div(*p);
  if (auto *p = dynamic_cast<asmc::And *>(inst))
    return new asmc::And(*p);
  if (auto *p = dynamic_cast<asmc::Or *>(inst))
    return new asmc::Or(*p);
  if (auto *p = dynamic_cast<asmc::Xor *>(inst))
    return new asmc::Xor(*p);
  if (auto *p = dynamic_cast<asmc::Sal *>(inst))
    return new asmc::Sal(*p);
  if (auto *p = dynamic_cast<asmc::Sar *>(inst))
    return new asmc::Sar(*p);
  if (auto *p = dynamic_cast<asmc::Shr *>(inst))
    return new asmc::Shr(*p);
  if (auto *p = dynamic_cast<asmc::Subq *>(inst))
    return new asmc::Subq(*p);
  if (auto *p = dynamic_cast<asmc::Label *>(inst))
    return new asmc::Label(*p);
  if (auto *p = dynamic_cast<asmc::Return *>(inst))
    return new asmc::Return(*p);
  if (auto *p = dynamic_cast<asmc::nop *>(inst))
    return new asmc::nop(*p);
  return nullptr;
}

bool isCloneable(asmc::Instruction *inst) {
  if (dynamic_cast<asmc::CoveragePoint *>(inst) != nullptr)
    return true; // dropped from the inlined copy, never cloned
  asmc::Instruction *probe = cloneForInline(inst);
  if (probe == nullptr)
    return false;
  delete probe;
  return true;
}

// --- function segmentation --------------------------------------------------

struct FuncSeg {
  std::string name;
  std::size_t labelIdx = 0;
  std::size_t prologueEnd = 0; // first index after the prologue
  std::size_t subqIdx = 0;     // index of the frame Subq instruction
  std::size_t segEnd = 0;      // one past the segment's last instruction
  long subq = -1;              // frame size from the prologue; -1 if unmatched
  long maxFrameRef = 0;        // largest -N(%rbp) offset referenced
  bool prologueOk = false;
};

std::size_t nextNonCoverage(const std::vector<asmc::Instruction *> &v,
                            std::size_t i, std::size_t limit) {
  while (i < limit && dynamic_cast<asmc::CoveragePoint *>(v[i]) != nullptr)
    ++i;
  return i;
}

// Matches the exact codegen prologue at a label:
//   Label; push %rbp; mov %rsp,%rbp; push %rbx; subq $N,%rsp
// On success fills seg's prologue fields (name excluded).
bool matchPrologue(const std::vector<asmc::Instruction *> &v, std::size_t i,
                   std::size_t limit, FuncSeg &seg) {
  auto *label = dynamic_cast<asmc::Label *>(v[i]);
  if (label == nullptr)
    return false;
  std::size_t j = nextNonCoverage(v, i + 1, limit);
  if (j >= limit)
    return false;
  auto *pushBp = dynamic_cast<asmc::Push *>(v[j]);
  if (pushBp == nullptr || pushBp->op != "%rbp")
    return false;
  j = nextNonCoverage(v, j + 1, limit);
  if (j >= limit)
    return false;
  bool movOk = false;
  if (auto *mov = dynamic_cast<asmc::Mov *>(v[j]))
    movOk = mov->from == "%rsp" && mov->to == "%rbp";
  else if (auto *mov = dynamic_cast<asmc::Movq *>(v[j]))
    movOk = mov->from == "%rsp" && mov->to == "%rbp";
  if (!movOk)
    return false;
  j = nextNonCoverage(v, j + 1, limit);
  if (j >= limit)
    return false;
  auto *pushBx = dynamic_cast<asmc::Push *>(v[j]);
  if (pushBx == nullptr || pushBx->op != "%rbx")
    return false;
  j = nextNonCoverage(v, j + 1, limit);
  if (j >= limit)
    return false;
  auto *subq = dynamic_cast<asmc::Subq *>(v[j]);
  if (subq == nullptr || subq->op2 != "%rsp")
    return false;
  if (subq->op1.size() < 2 || subq->op1[0] != '$')
    return false;
  try {
    std::size_t used = 0;
    const long value = std::stol(subq->op1.substr(1), &used);
    if (used != subq->op1.size() - 1)
      return false;
    seg.subq = value;
  } catch (...) {
    return false;
  }
  seg.labelIdx = i;
  seg.subqIdx = j;
  seg.prologueEnd = j + 1;
  seg.prologueOk = true;
  if (auto *entry = dynamic_cast<asmc::Label *>(v[i]))
    seg.name = entry->label;
  return true;
}

std::vector<FuncSeg>
segmentFunctions(const std::vector<asmc::Instruction *> &v) {
  std::vector<FuncSeg> segs;
  const std::size_t n = v.size();
  std::size_t i = 0;
  while (i < n) {
    FuncSeg seg;
    if (matchPrologue(v, i, n, seg)) {
      if (!segs.empty())
        segs.back().segEnd = i;
      seg.segEnd = n;
      segs.push_back(seg);
      i = seg.prologueEnd;
    } else {
      ++i;
    }
  }
  // Largest frame reference per segment (for the caller-side invariant
  // that all of a function's slots live within its declared frame).
  for (auto &seg : segs) {
    long maxRef = 0;
    for (std::size_t k = seg.labelIdx; k < seg.segEnd; ++k) {
      for (const std::string *field : operandFields(v[k])) {
        long off = 0;
        if (parseFrameOperand(*field, off))
          maxRef = std::max(maxRef, off);
      }
    }
    seg.maxFrameRef = maxRef;
  }
  return segs;
}

// --- callee analysis
// ----------------------------------------------------------

struct CalleeTemplate {
  std::string name;
  long subq = 0;
  std::size_t instCount = 0;             // reachable non-label instructions
  std::vector<asmc::Instruction *> body; // reachable, in order, no prologue
};

bool analyzeCallee(const std::vector<asmc::Instruction *> &v,
                   const FuncSeg &seg,
                   const std::set<std::string> &externallyReferenced,
                   CalleeTemplate &out) {
  if (!seg.prologueOk)
    return false;
  const std::size_t begin = seg.prologueEnd;
  const std::size_t end = seg.segEnd;
  if (begin >= end)
    return false;
  // Labels defined inside the body.
  std::unordered_map<std::string, std::size_t> labelAt;
  for (std::size_t k = begin; k < end; ++k) {
    if (auto *label = dynamic_cast<asmc::Label *>(v[k])) {
      if (labelAt.count(label->label))
        return false;
      labelAt[label->label] = k;
    }
  }
  // Reachability + stack-depth fixpoint over the body CFG. depth[k] is
  // the push/pop depth BEFORE instruction k; entry depth is 0.
  const long kUnset = -1;
  std::vector<long> depth(v.size(), kUnset);
  std::vector<std::size_t> worklist;
  depth[begin] = 0;
  worklist.push_back(begin);
  bool sawReturn = false;
  while (!worklist.empty()) {
    const std::size_t k = worklist.back();
    worklist.pop_back();
    const long d = depth[k];
    asmc::Instruction *inst = v[k];
    if (dynamic_cast<asmc::Call *>(inst) != nullptr ||
        dynamic_cast<asmc::SysCall *>(inst) != nullptr)
      return false; // reachable call: not a leaf
    long dAfter = d;
    if (dynamic_cast<asmc::Push *>(inst) != nullptr)
      dAfter = d + 1;
    else if (dynamic_cast<asmc::Pop *>(inst) != nullptr) {
      if (d == 0)
        return false; // pops below the body's own stack base
      dAfter = d - 1;
    }
    auto reach = [&](std::size_t target, long targetDepth) -> bool {
      if (depth[target] == kUnset) {
        depth[target] = targetDepth;
        worklist.push_back(target);
        return true;
      }
      return depth[target] == targetDepth;
    };
    if (dynamic_cast<asmc::Return *>(inst) != nullptr) {
      if (d != 0)
        return false; // the merged body must be stack-neutral
      sawReturn = true;
      continue;
    }
    if (std::string *target = jumpTargetOf(inst)) {
      const auto it = labelAt.find(*target);
      if (it == labelAt.end())
        return false; // jumps outside the body: not self-contained
      if (!reach(it->second, dAfter))
        return false; // same point reached with two stack depths
      if (dynamic_cast<asmc::Jmp *>(inst) != nullptr)
        continue;
      // conditional jump: fallthrough successor too
    }
    if (k + 1 < end) {
      if (!reach(k + 1, dAfter))
        return false;
    } else {
      return false; // control falls off the end of the function
    }
  }
  if (!sawReturn)
    return false;
  // Eligibility over the reachable instructions.
  std::size_t instCount = 0;
  long maxRef = 0;
  std::vector<asmc::Instruction *> body;
  for (std::size_t k = begin; k < end; ++k) {
    if (depth[k] == kUnset)
      continue; // unreachable in the original too: not cloned
    asmc::Instruction *inst = v[k];
    if (dynamic_cast<asmc::CoveragePoint *>(inst) != nullptr)
      continue; // coverage markers stay with the callee's own body
    if (auto *label = dynamic_cast<asmc::Label *>(inst)) {
      if (externallyReferenced.count(label->label))
        return false; // another function jumps into this body
      body.push_back(inst);
      continue;
    }
    if (!isCloneable(inst))
      return false;
    if (auto *lea = dynamic_cast<asmc::Lea *>(inst)) {
      if (lea->from.find("(%rbp)") != std::string::npos)
        return false; // address of a frame slot could escape
    }
    for (const std::string *field : operandFields(inst)) {
      const std::string &s = *field;
      if (s == "%rbp" || s == "%rsp")
        return false; // frame/stack pointer used as a value or written
      if (s.find("(%rsp)") != std::string::npos)
        return false;
      if (s.find("(%rbp)") != std::string::npos) {
        long off = 0;
        if (!parseFrameOperand(s, off))
          return false; // only plain -N(%rbp) slots may be rebased
        maxRef = std::max(maxRef, off);
      }
    }
    ++instCount;
    body.push_back(inst);
  }
  if (instCount == 0 || instCount > kInlineMaxBodyInsts)
    return false;
  if (maxRef > seg.subq + 8)
    return false; // a reference outside the declared frame: do not touch
  out.name = seg.name;
  out.subq = seg.subq;
  out.instCount = instCount;
  out.body = std::move(body);
  return true;
}

// --- one inlining sweep
// -------------------------------------------------------

bool inlineSweep(std::vector<asmc::Instruction *> &insts,
                 std::set<std::string> &usedLabels, long &siteCounter) {
  const std::vector<FuncSeg> segs = segmentFunctions(insts);
  if (segs.empty())
    return false;
  // Segment index per instruction (for the external-reference check).
  std::vector<long> segOf(insts.size(), -1);
  for (std::size_t s = 0; s < segs.size(); ++s)
    for (std::size_t k = segs[s].labelIdx; k < segs[s].segEnd; ++k)
      segOf[k] = static_cast<long>(s);
  // Labels referenced by jumps from a different segment (or preamble).
  std::set<std::string> externallyReferenced;
  {
    std::unordered_map<std::string, long> labelOwner;
    for (std::size_t s = 0; s < segs.size(); ++s)
      for (std::size_t k = segs[s].prologueEnd; k < segs[s].segEnd; ++k)
        if (auto *label = dynamic_cast<asmc::Label *>(insts[k]))
          labelOwner[label->label] = static_cast<long>(s);
    for (std::size_t k = 0; k < insts.size(); ++k) {
      std::string *target = jumpTargetOf(insts[k]);
      if (target == nullptr)
        continue;
      const auto it = labelOwner.find(*target);
      if (it != labelOwner.end() && it->second != segOf[k])
        externallyReferenced.insert(*target);
    }
  }
  // Freeze this sweep's eligible callees as templates.
  std::unordered_map<std::string, CalleeTemplate> templates;
  for (const auto &seg : segs) {
    CalleeTemplate t;
    if (analyzeCallee(insts, seg, externallyReferenced, t))
      templates[seg.name] = std::move(t);
  }
  if (templates.empty())
    return false;

  auto freshLabel = [&](const std::string &base) {
    std::string candidate;
    do {
      candidate = base + std::to_string(siteCounter++);
    } while (usedLabels.count(candidate));
    usedLabels.insert(candidate);
    return candidate;
  };

  bool changed = false;
  std::vector<asmc::Instruction *> out;
  out.reserve(insts.size());
  std::size_t cursor = 0;
  for (const auto &seg : segs) {
    // Copy anything between the previous segment and this one verbatim.
    while (cursor < seg.labelIdx)
      out.push_back(insts[cursor++]);
    const bool callerOk =
        seg.prologueOk && seg.subq % 16 == 0 && seg.maxFrameRef <= seg.subq + 8;
    const long extent = seg.subq + 8;
    long siteBase = 0;
    std::size_t growth = 0;
    asmc::Subq *callerSubq = nullptr;
    for (std::size_t k = seg.labelIdx; k < seg.segEnd; ++k) {
      asmc::Instruction *inst = insts[k];
      if (k == seg.subqIdx)
        callerSubq = dynamic_cast<asmc::Subq *>(inst);
      auto *call = dynamic_cast<asmc::Call *>(inst);
      if (!callerOk || call == nullptr || call->function == seg.name) {
        out.push_back(inst);
        continue;
      }
      const auto tit = templates.find(call->function);
      if (tit == templates.end()) {
        out.push_back(inst);
        continue;
      }
      const CalleeTemplate &t = tit->second;
      const long reserve = ((t.subq + 8) + 15) / 16 * 16;
      if (growth + t.instCount > kInlineMaxCallerGrowth ||
          siteBase + reserve > kInlineMaxFrameReserve) {
        out.push_back(inst);
        continue;
      }
      // Expand the call into the merged body.
      const long delta = extent + siteBase;
      const std::string siteId = std::to_string(siteCounter);
      const std::string continuation = freshLabel(".L__inl_end_");
      std::unordered_map<std::string, std::string> renamed;
      for (auto *binst : t.body)
        if (auto *label = dynamic_cast<asmc::Label *>(binst))
          renamed[label->label] =
              freshLabel(label->label + ".__inl" + siteId + "_");
      for (auto *binst : t.body) {
        if (auto *label = dynamic_cast<asmc::Label *>(binst)) {
          auto *clone = new asmc::Label(*label);
          clone->label = renamed[label->label];
          out.push_back(clone);
        } else if (dynamic_cast<asmc::Return *>(binst) != nullptr) {
          auto *jmp = new asmc::Jmp();
          jmp->to = continuation;
          out.push_back(jmp);
        } else if (std::string *target = jumpTargetOf(binst)) {
          asmc::Instruction *clone = cloneForInline(binst);
          *jumpTargetOf(clone) = renamed[*target];
          out.push_back(clone);
        } else {
          asmc::Instruction *clone = cloneForInline(binst);
          for (std::string *field : operandFieldsMut(clone))
            *field = rebaseOperand(*field, delta);
          out.push_back(clone);
        }
      }
      auto *endLabel = new asmc::Label();
      endLabel->label = continuation;
      out.push_back(endLabel);
      siteBase += reserve;
      growth += t.instCount;
      inlineStatsCounts[t.name] += 1;
      delete call;
      changed = true;
    }
    if (siteBase > 0 && callerSubq != nullptr)
      callerSubq->op1 = "$" + std::to_string(seg.subq + siteBase);
    cursor = seg.segEnd;
  }
  while (cursor < insts.size())
    out.push_back(insts[cursor++]);
  if (changed)
    insts = std::move(out);
  return changed;
}

void runInlinePasses(std::vector<asmc::Instruction *> &insts) {
  std::set<std::string> usedLabels;
  for (auto *inst : insts)
    if (auto *label = dynamic_cast<asmc::Label *>(inst))
      usedLabels.insert(label->label);
  long siteCounter = 0;
  for (int sweep = 0; sweep < kInlineSweeps; ++sweep)
    if (!inlineSweep(insts, usedLabels, siteCounter))
      break;
  printInlineStatsDelta();
}

} // namespace

void asmc::setInlineEnabled(bool enabled) { inlineEnabledFlag = enabled; }

bool asmc::inlineEnabled() { return inlineEnabledFlag; }

// ---------------------------------------------------------------------------
// Function-level asm passes (slice 3). These run inside File::optimize()
// after the inliner and before the peephole rules, over the same
// structured instruction lists, per function segment (the exact-prologue
// segmentation the inliner already uses). The passes, in run order:
//
//   1. Dead block elimination — CFG-unreachable blocks removed whole.
//   2. Copy/register propagation — value numbering over registers and
//      frame slots (-N(%rbp), provable within one function), with a
//      proper per-block dataflow: facts cross a block boundary only
//      along single-predecessor edges; merge blocks and alternate
//      entry blocks start from no facts. GPR and XMM never mix: only
//      full-width (64-bit) GPR values are tracked or substituted.
//   3. Tail calls — a Call at push/pop depth 0 immediately followed by
//      Return becomes a TailJmp (leave; jmp): the callee returns
//      directly to this function's caller.
//   4. Branch-to-cmov — the compare/select idiom collapses to cmov
//      when both select sources are safe to evaluate unconditionally
//      (register, immediate for the preloaded side, or a frame slot).
//   5. Dead block elimination again (tail calls orphan Returns).
//   6. Loop-invariant motion — Mov/Lea only (they set no flags and
//      cannot trap), from natural-loop headers to a dedicated
//      preheader, under the written-set rules in the pass.
//
// Stats: AFLAT_FUNC_STATS=1 prints cumulative per-pass counters.
// ---------------------------------------------------------------------------

namespace {

bool funcEnabledFlag = true;

struct FuncStats {
  long copyRewrites = 0;
  long deadBlocks = 0;
  long deadBlockInsts = 0;
  long tailCalls = 0;
  long cmovs = 0;
  long hoisted = 0;
};
FuncStats funcStats;
long funcStatsPrintedTotal = -1;

bool funcStatsRequested() {
  static const bool requested = std::getenv("AFLAT_FUNC_STATS") != nullptr;
  return requested;
}

void printFuncStatsDelta() {
  if (!funcStatsRequested())
    return;
  const long total = funcStats.copyRewrites + funcStats.deadBlocks +
                     funcStats.tailCalls + funcStats.cmovs + funcStats.hoisted;
  if (total == funcStatsPrintedTotal)
    return;
  funcStatsPrintedTotal = total;
  std::fprintf(stderr,
               "[func-stats] copy=%ld deadblocks=%ld deadinsts=%ld "
               "tailcalls=%ld cmovs=%ld hoisted=%ld\n",
               funcStats.copyRewrites, funcStats.deadBlocks,
               funcStats.deadBlockInsts, funcStats.tailCalls, funcStats.cmovs,
               funcStats.hoisted);
}

// --- register / operand helpers ---------------------------------------------

bool isGprCanon(const std::string &c) {
  static const std::set<std::string> gprs = {
      "rax", "rbx", "rcx", "rdx", "rsi", "rdi", "rbp", "rsp",
      "r8",  "r9",  "r10", "r11", "r12", "r13", "r14", "r15"};
  return gprs.count(c) != 0;
}

// True when the operand is exactly a 64-bit GPR token ("%rax", "%r15").
bool parseFullRegister(const std::string &s, std::string &canon) {
  if (!plainRegister(s, canon))
    return false;
  return isGprCanon(canon) && s == "%" + canon;
}

bool isFrameSlot(const std::string &s) {
  long n = 0;
  return parseFrameOperand(s, n);
}

std::string locOfReg(const std::string &canon) { return "r:" + canon; }
std::string locOfSlot(const std::string &slot) { return "m:" + slot; }

std::string *anyJumpTarget(asmc::Instruction *inst) {
  if (auto *j = dynamic_cast<asmc::TailJmp *>(inst))
    return &j->to;
  return jumpTargetOf(inst);
}

bool isUncondJump(asmc::Instruction *inst) {
  return dynamic_cast<asmc::Jmp *>(inst) != nullptr ||
         dynamic_cast<asmc::TailJmp *>(inst) != nullptr;
}

bool isCondJump(asmc::Instruction *inst) {
  return anyJumpTarget(inst) != nullptr && !isUncondJump(inst);
}

std::size_t nextSig(const std::vector<asmc::Instruction *> &v, std::size_t i,
                    std::size_t limit) {
  while (i < limit && dynamic_cast<asmc::CoveragePoint *>(v[i]) != nullptr)
    ++i;
  return i;
}

// --- per-segment CFG
// ----------------------------------------------------------

struct CFBlock {
  std::size_t start = 0, end = 0; // [start, end) into the instruction list
  std::vector<int> succ, pred;
};

struct SegCFG {
  std::vector<CFBlock> blocks;
  std::unordered_map<std::string, int> labelBlock; // label -> starting block
  std::vector<char> reachable;                     // from block 0
};

bool buildSegCFG(const std::vector<asmc::Instruction *> &insts,
                 const FuncSeg &seg, SegCFG &cfg) {
  const std::size_t begin = seg.labelIdx, end = seg.segEnd;
  if (begin >= end)
    return false;
  std::set<std::size_t> leaders{begin};
  for (std::size_t i = begin; i < end; ++i) {
    if (dynamic_cast<asmc::Label *>(insts[i]) != nullptr)
      leaders.insert(i);
    if (anyJumpTarget(insts[i]) != nullptr ||
        dynamic_cast<asmc::Return *>(insts[i]) != nullptr) {
      const std::size_t nxt = nextSig(insts, i + 1, end);
      if (nxt < end)
        leaders.insert(nxt);
    }
  }
  std::vector<std::size_t> starts(leaders.begin(), leaders.end());
  cfg.blocks.clear();
  for (std::size_t b = 0; b < starts.size(); ++b) {
    CFBlock blk;
    blk.start = starts[b];
    blk.end = (b + 1 < starts.size()) ? starts[b + 1] : end;
    cfg.blocks.push_back(blk);
    if (auto *label = dynamic_cast<asmc::Label *>(insts[blk.start]))
      cfg.labelBlock[label->label] = static_cast<int>(b);
  }
  const int nb = static_cast<int>(cfg.blocks.size());
  for (int b = 0; b < nb; ++b) {
    const CFBlock &blk = cfg.blocks[b];
    // Last non-coverage instruction decides the outgoing edges.
    std::size_t last = blk.end;
    while (last > blk.start &&
           dynamic_cast<asmc::CoveragePoint *>(insts[last - 1]) != nullptr)
      --last;
    auto addSucc = [&](int s) {
      if (s < 0 || s >= nb)
        return;
      if (std::find(cfg.blocks[b].succ.begin(), cfg.blocks[b].succ.end(), s) ==
          cfg.blocks[b].succ.end()) {
        cfg.blocks[b].succ.push_back(s);
        cfg.blocks[s].pred.push_back(b);
      }
    };
    if (last == blk.start) {
      addSucc(b + 1); // coverage-only block: fallthrough
      continue;
    }
    asmc::Instruction *term = insts[last - 1];
    if (dynamic_cast<asmc::Return *>(term) != nullptr) {
      // no successors
    } else if (isUncondJump(term)) {
      const auto it = cfg.labelBlock.find(*anyJumpTarget(term));
      if (it != cfg.labelBlock.end())
        addSucc(it->second);
    } else if (isCondJump(term)) {
      const auto it = cfg.labelBlock.find(*anyJumpTarget(term));
      if (it != cfg.labelBlock.end())
        addSucc(it->second);
      addSucc(b + 1);
    } else {
      addSucc(b + 1);
    }
  }
  cfg.reachable.assign(nb, 0);
  std::vector<int> work{0};
  cfg.reachable[0] = 1;
  while (!work.empty()) {
    const int b = work.back();
    work.pop_back();
    for (int s : cfg.blocks[b].succ)
      if (!cfg.reachable[s]) {
        cfg.reachable[s] = 1;
        work.push_back(s);
      }
  }
  return true;
}

// Labels inside a segment (other than its entry label) that can be
// entered from outside the segment's own control flow: call targets,
// labels whose address is materialized in an operand, and labels
// jump-referenced from a different segment. Such labels are alternate
// entry points: dead-block elimination must keep them, copy
// propagation must not flow facts into them, and the stack-depth /
// dominator reasoning of the tail-call and LICM passes is invalid for
// their segments.
struct ModuleInfo {
  // segment entry name -> interior root labels of that segment
  std::map<std::string, std::set<std::string>> interiorRoots;
  // Labels whose address is materialized in a non-call, non-jump
  // operand (stored function pointers: deleter/graft/cleanup
  // callbacks the compiler machinery invokes indirectly). Such
  // functions can follow private calling protocols beyond the plain
  // register convention.
  std::set<std::string> addrTaken;
};

ModuleInfo analyzeModule(const std::vector<asmc::Instruction *> &insts) {
  ModuleInfo info;
  const std::vector<FuncSeg> segs = segmentFunctions(insts);
  if (segs.empty())
    return info;
  std::set<std::string> callTargets;
  std::set<std::string> symbolOperands; // operand strings without % or (
  for (auto *inst : insts) {
    if (auto *call = dynamic_cast<asmc::Call *>(inst))
      callTargets.insert(call->function);
    for (const std::string *f : operandFields(inst)) {
      if (f->find('%') == std::string::npos &&
          f->find('(') == std::string::npos)
        symbolOperands.insert(*f);
      // A label whose address is materialized RIP-relative (the
      // descope cleanup continuations are entered exactly this way:
      // the address is stored and jumped to indirectly) is an entry
      // point even though no direct jump names it.
      const std::size_t rip = f->find("(%rip)");
      if (rip != std::string::npos && rip > 0)
        symbolOperands.insert(f->substr(0, rip));
    }
  }
  // Owner segment per defined label.
  std::unordered_map<std::string, std::string> labelOwner;
  for (const auto &seg : segs)
    for (std::size_t k = seg.labelIdx; k < seg.segEnd; ++k)
      if (auto *label = dynamic_cast<asmc::Label *>(insts[k]))
        labelOwner[label->label] = seg.name;
  for (auto *inst : insts) {
    if (dynamic_cast<asmc::Call *>(inst) != nullptr ||
        anyJumpTarget(inst) != nullptr)
      continue; // direct references are not address materialization
    for (const std::string *f : operandFields(inst)) {
      std::string s = *f;
      if (!s.empty() && s[0] == '$')
        s = s.substr(1);
      const std::size_t rip = s.find("(%rip)");
      if (rip != std::string::npos)
        s = s.substr(0, rip);
      if (labelOwner.count(s))
        info.addrTaken.insert(s);
    }
  }
  std::set<std::string> crossJumped;
  for (const auto &seg : segs)
    for (std::size_t k = seg.labelIdx; k < seg.segEnd; ++k) {
      std::string *target = anyJumpTarget(insts[k]);
      if (target == nullptr)
        continue;
      const auto it = labelOwner.find(*target);
      if (it != labelOwner.end() && it->second != seg.name)
        crossJumped.insert(*target);
    }
  for (const auto &seg : segs) {
    std::set<std::string> roots;
    for (std::size_t k = seg.prologueEnd; k < seg.segEnd; ++k) {
      auto *label = dynamic_cast<asmc::Label *>(insts[k]);
      if (label == nullptr)
        continue;
      const std::string &name = label->label;
      // Only .L<fn><n> labels are provably local branch targets.
      // Every other label is a named entry point: a function
      // (possibly called only from other modules, hence invisible to
      // this module's call graph), a lambda body, a thunk
      // segmentFunctions did not split out, or one of the codegen's
      // runtime-machinery entries (.stack_cleanup_* handlers are
      // entered through addresses registered outside the text list;
      // .descope_* continuations hang off them). All of them are
      // alternate entry points for this segment.
      if (name.rfind(".L", 0) != 0)
        roots.insert(name);
      if (callTargets.count(name) || crossJumped.count(name) ||
          symbolOperands.count(name) || symbolOperands.count("$" + name))
        roots.insert(name);
    }
    info.interiorRoots[seg.name] = std::move(roots);
  }
  return info;
}

bool segmentHasInteriorRoots(const ModuleInfo &info, const FuncSeg &seg) {
  const auto it = info.interiorRoots.find(seg.name);
  return it != info.interiorRoots.end() && !it->second.empty();
}

// --- pass 1/5: dead block elimination
// -----------------------------------------

void deadBlockPass(std::vector<asmc::Instruction *> &insts) {
  const ModuleInfo info = analyzeModule(insts);
  const std::vector<FuncSeg> segs = segmentFunctions(insts);
  if (segs.empty())
    return;
  std::vector<char> drop(insts.size(), 0);
  bool any = false;
  for (const auto &seg : segs) {
    SegCFG cfg;
    if (!buildSegCFG(insts, seg, cfg))
      continue;
    // Roots: block 0 plus blocks starting at an interior root label.
    std::vector<char> keep(cfg.blocks.size(), 0);
    std::vector<int> work;
    auto rootBlock = [&](int b) {
      if (b >= 0 && !keep[b]) {
        keep[b] = 1;
        work.push_back(b);
      }
    };
    rootBlock(0);
    const auto rit = info.interiorRoots.find(seg.name);
    if (rit != info.interiorRoots.end())
      for (const std::string &name : rit->second) {
        const auto it = cfg.labelBlock.find(name);
        if (it != cfg.labelBlock.end())
          rootBlock(it->second);
      }
    while (!work.empty()) {
      const int b = work.back();
      work.pop_back();
      for (int s : cfg.blocks[b].succ)
        if (!keep[s]) {
          keep[s] = 1;
          work.push_back(s);
        }
    }
    for (std::size_t b = 0; b < cfg.blocks.size(); ++b) {
      if (keep[b])
        continue;
      ++funcStats.deadBlocks;
      for (std::size_t k = cfg.blocks[b].start; k < cfg.blocks[b].end; ++k) {
        drop[k] = 1;
        ++funcStats.deadBlockInsts;
        any = true;
      }
    }
  }
  if (!any)
    return;
  std::vector<asmc::Instruction *> kept;
  kept.reserve(insts.size());
  for (std::size_t i = 0; i < insts.size(); ++i) {
    if (drop[i])
      delete insts[i];
    else
      kept.push_back(insts[i]);
  }
  insts = std::move(kept);
}

// --- pass 2: copy / register propagation
// ---------------------------------------
//
// Value numbering over two kinds of locations: full-width GPRs and
// exact frame slots. A location's value key names the value it
// currently holds (an entry value, an immediate, or the unique result
// of one instruction). A read of a location may be replaced by any
// other location holding the same key, or by the immediate the key
// names. Anything the model does not understand (partial-width
// writes, arbitrary memory, XMM) invalidates conservatively and is
// never substituted.

using ValueState = std::map<std::string, std::string>; // location -> key

std::string freshKey(std::size_t idx) { return "f:" + std::to_string(idx); }

void killSlots(ValueState &st) {
  for (auto it = st.begin(); it != st.end();) {
    if (it->first.rfind("m:", 0) == 0)
      it = st.erase(it);
    else
      ++it;
  }
}

std::string valueKeyOf(const std::string &operand, const ValueState &st) {
  if (!operand.empty() && operand[0] == '$')
    return "imm:" + operand;
  std::string canon;
  if (parseFullRegister(operand, canon)) {
    const auto it = st.find(locOfReg(canon));
    return it == st.end() ? "" : it->second;
  }
  if (isFrameSlot(operand)) {
    const auto it = st.find(locOfSlot(operand));
    return it == st.end() ? "" : it->second;
  }
  return "";
}

// True when an immediate operand ("$...") is a plain number that fits
// in a sign-extended 32-bit field — the only immediate form the
// explicit-suffix instructions (andq, cmpq, pushq, ...) accept.
// Symbolic immediates and 64-bit constants return false: they are
// only encodable where a suffix-less mov's movabs fallback applies.
bool immFits32(const std::string &imm) {
  if (imm.size() < 2 || imm[0] != '$')
    return false;
  const std::string num = imm.substr(1);
  char *endp = nullptr;
  const long long v = std::strtoll(num.c_str(), &endp, 0);
  if (endp == num.c_str() || *endp != '\0')
    return false;
  return v >= -2147483648LL && v <= 2147483647LL;
}

// Replace a read operand with an equal-valued register, frame slot,
// or immediate. Only full-width GPR / frame-slot reads are eligible.
// When the instruction's other operand is memory, a slot may NOT be
// substituted: x86 has no memory-to-memory form (a mov slot -> slot
// is exactly what an unguarded rewrite produces when a value lives in
// both a register and its home slot). Big/symbolic immediates may
// only be substituted where allowBigImm (a suffix-less mov).
bool copyRewrite(std::string &operand, const ValueState &st,
                 bool otherIsMem = false, bool allowBigImm = false) {
  std::string srcLoc, canon;
  if (parseFullRegister(operand, canon))
    srcLoc = locOfReg(canon);
  else if (isFrameSlot(operand))
    srcLoc = locOfSlot(operand);
  else
    return false;
  const auto it = st.find(srcLoc);
  if (it == st.end())
    return false;
  const std::string &key = it->second;
  for (const auto &kv : st) { // registers first (map order is stable)
    if (kv.second != key || kv.first == srcLoc)
      continue;
    if (kv.first.rfind("r:", 0) == 0) {
      const std::string c = kv.first.substr(2);
      if (c == "rsp" || c == "rbp")
        continue;
      operand = "%" + c;
      return true;
    }
  }
  if (!otherIsMem)
    for (const auto &kv : st) {
      if (kv.second != key || kv.first == srcLoc)
        continue;
      if (kv.first.rfind("m:", 0) == 0) {
        operand = kv.first.substr(2);
        return true;
      }
    }
  if (key.rfind("imm:", 0) == 0) {
    const std::string imm = key.substr(4);
    if (allowBigImm || immFits32(imm)) {
      operand = imm;
      return true;
    }
  }
  return false;
}

bool operandIsMem(const std::string &s) {
  if (s.find('(') != std::string::npos)
    return true;
  // A bare symbol (a global such as `drops`) is a memory operand too —
  // it just carries no parentheses. Missing it lets copyRewrite
  // substitute a frame slot for the register source of a store to the
  // global, producing a memory-to-memory movq with no encoding
  // (GAS: "operand size mismatch for 'movq'").
  return !s.empty() && s[0] != '%' && s[0] != '$';
}

// One transfer step. In rewrite mode, eligible read operands are
// substituted in place. Returns false on an unmodeled instruction:
// the caller then poisons the rest of the block (no rewrites, empty
// outgoing state).
bool copyStep(asmc::Instruction *inst, std::size_t idx, ValueState &st,
              bool rewrite, long &rewrites) {
  if (dynamic_cast<asmc::CoveragePoint *>(inst) != nullptr ||
      dynamic_cast<asmc::Label *>(inst) != nullptr ||
      dynamic_cast<asmc::nop *>(inst) != nullptr ||
      anyJumpTarget(inst) != nullptr ||
      dynamic_cast<asmc::Return *>(inst) != nullptr)
    return true;
  // Mov family.
  if (isMovFamily(inst)) {
    std::string from, to;
    asmc::Size size;
    movOperands(inst, from, to, size);
    bool isFloat = false;
    if (auto *m = dynamic_cast<asmc::Mov *>(inst))
      isFloat = m->op == asmc::Float;
    bool full = !isFloat && (dynamic_cast<asmc::Movq *>(inst) != nullptr ||
                             size == asmc::QWord);
    if (!full && !isFloat && size == asmc::AUTO) {
      // Suffix-less movs are pointer-width in this codegen unless an
      // operand is a sub-register token.
      std::string c;
      const bool fromOk = (!from.empty() && from[0] == '$') ||
                          isFrameSlot(from) || parseFullRegister(from, c) ||
                          from.find('(') != std::string::npos;
      const bool toOk = isFrameSlot(to) || parseFullRegister(to, c) ||
                        to.find('(') != std::string::npos;
      full = fromOk && toOk;
    }
    if (full && rewrite) {
      std::string src = from;
      // A suffix-less mov is the only form that may take a big or
      // symbolic immediate (the assembler's movabs fallback is what
      // let the value be materialized in the first place).
      const bool allowBigImm = size == asmc::AUTO &&
                               dynamic_cast<asmc::Movq *>(inst) == nullptr &&
                               dynamic_cast<asmc::Movl *>(inst) == nullptr;
      if (copyRewrite(src, st, operandIsMem(to), allowBigImm)) {
        setMovFrom(inst, src);
        ++rewrites;
        from = src;
      }
    }
    const std::string srcKey = full ? valueKeyOf(from, st) : "";
    std::string canon;
    if (parseFullRegister(to, canon)) {
      if (full && !srcKey.empty())
        st[locOfReg(canon)] = srcKey;
      else
        st.erase(locOfReg(canon));
    } else if (plainRegister(to, canon)) {
      st.erase(locOfReg(canon)); // partial-width write
    } else if (isFrameSlot(to)) {
      if (full && !srcKey.empty())
        st[locOfSlot(to)] = srcKey;
      else
        st.erase(locOfSlot(to));
    } else if (to.find('(') != std::string::npos) {
      killSlots(st); // a store through a computed address may alias any slot
    }
    return true;
  }
  if (auto *mz = dynamic_cast<asmc::Movzbl *>(inst)) {
    std::string canon;
    if (plainRegister(mz->to, canon))
      st[locOfReg(canon)] = freshKey(idx);
    return true;
  }
  if (auto *mdq = dynamic_cast<asmc::Movdqu *>(inst)) {
    if (mdq->to.find('(') != std::string::npos)
      killSlots(st);
    return true;
  }
  if (auto *lea = dynamic_cast<asmc::Lea *>(inst)) {
    std::string canon;
    if (plainRegister(lea->to, canon))
      st[locOfReg(canon)] = freshKey(idx);
    return true;
  }
  if (auto *cmp = dynamic_cast<asmc::Cmp *>(inst)) {
    if (cmp->op == asmc::Hard &&
        (cmp->size == asmc::QWord || cmp->size == asmc::AUTO) && rewrite) {
      std::string a = cmp->from, b = cmp->to;
      bool changed = false;
      if (copyRewrite(a, st, operandIsMem(b))) {
        cmp->from = a;
        changed = true;
      }
      if (copyRewrite(b, st, operandIsMem(a))) {
        cmp->to = b;
        changed = true;
      }
      if (changed)
        ++rewrites;
    }
    return true;
  }
  if (auto *div = dynamic_cast<asmc::Div *>(inst)) {
    (void)div; // writes the rdx:rax pair; cannot trap-and-continue
    // Quotient and remainder are DIFFERENT values: distinct keys.
    // (Sharing one key here once let a rewrite turn `movq %rdx,%rax`
    // after a div into a self-move, silently returning the quotient
    // as the bucket index.)
    st[locOfReg("rax")] = freshKey(idx) + ":q";
    st[locOfReg("rdx")] = freshKey(idx) + ":r";
    return true;
  }
  if (auto *arith = dynamic_cast<asmc::ArithInst *>(inst)) {
    const bool full = arith->opType == asmc::Hard &&
                      (arith->size == asmc::QWord || arith->size == asmc::AUTO);
    if (full && rewrite) {
      std::string src = arith->op1;
      if (copyRewrite(src, st, operandIsMem(arith->op2))) {
        arith->op1 = src;
        ++rewrites;
      }
    }
    const std::string &dest = arith->op2;
    std::string canon;
    if (parseFullRegister(dest, canon)) {
      if (full &&
          (dynamic_cast<asmc::Xor *>(inst) != nullptr ||
           dynamic_cast<asmc::Sub *>(inst) != nullptr) &&
          arith->op1 == dest)
        st[locOfReg(canon)] = "imm:$0"; // reg-reg zeroing idiom
      else
        st[locOfReg(canon)] = freshKey(idx);
    } else if (plainRegister(dest, canon)) {
      st.erase(locOfReg(canon));
    } else if (isFrameSlot(dest)) {
      st[locOfSlot(dest)] = freshKey(idx);
    } else if (dest.find('(') != std::string::npos) {
      killSlots(st);
    }
    return true;
  }
  if (auto *sub = dynamic_cast<asmc::Subq *>(inst)) {
    std::string canon;
    if (parseFullRegister(sub->op2, canon))
      st[locOfReg(canon)] = freshKey(idx);
    else if (isFrameSlot(sub->op2))
      st[locOfSlot(sub->op2)] = freshKey(idx);
    return true;
  }
  if (auto *push = dynamic_cast<asmc::Push *>(inst)) {
    if (rewrite) {
      std::string src = push->op;
      if (copyRewrite(src, st)) {
        push->op = src;
        ++rewrites;
      }
    }
    return true;
  }
  if (auto *pop = dynamic_cast<asmc::Pop *>(inst)) {
    std::string canon;
    if (parseFullRegister(pop->op, canon))
      st[locOfReg(canon)] = freshKey(idx);
    else if (plainRegister(pop->op, canon))
      st.erase(locOfReg(canon));
    else if (isFrameSlot(pop->op))
      st[locOfSlot(pop->op)] = freshKey(idx);
    else if (pop->op.find('(') != std::string::npos)
      killSlots(st);
    return true;
  }
  if (dynamic_cast<asmc::Sete *>(inst) != nullptr ||
      dynamic_cast<asmc::Setne *>(inst) != nullptr ||
      dynamic_cast<asmc::Setl *>(inst) != nullptr ||
      dynamic_cast<asmc::Setle *>(inst) != nullptr ||
      dynamic_cast<asmc::Setg *>(inst) != nullptr ||
      dynamic_cast<asmc::Setge *>(inst) != nullptr ||
      dynamic_cast<asmc::Setb *>(inst) != nullptr ||
      dynamic_cast<asmc::Setbe *>(inst) != nullptr ||
      dynamic_cast<asmc::Seta *>(inst) != nullptr ||
      dynamic_cast<asmc::Setae *>(inst) != nullptr) {
    const std::vector<const std::string *> fields = operandFields(inst);
    if (!fields.empty()) {
      const std::string &op = *fields[0];
      std::string canon;
      if (plainRegister(op, canon))
        st.erase(locOfReg(canon)); // low-byte write: full value changes
      else if (isFrameSlot(op))
        st.erase(locOfSlot(op));
      else if (op.find('(') != std::string::npos)
        killSlots(st);
    }
    return true;
  }
  if (dynamic_cast<asmc::Call *>(inst) != nullptr) {
    // SysV: caller-saved registers are clobbered; the callee may also
    // write any caller frame slot whose address escaped. Callee-saved
    // registers keep their values.
    static const char *callerSaved[] = {"rax", "rcx", "rdx", "rsi", "rdi",
                                        "r8",  "r9",  "r10", "r11"};
    for (const char *r : callerSaved)
      st.erase(locOfReg(r));
    killSlots(st);
    st[locOfReg("rax")] = freshKey(idx);
    return true;
  }
  if (dynamic_cast<asmc::SysCall *>(inst) != nullptr) {
    st.clear();
    st[locOfReg("rax")] = freshKey(idx);
    return true;
  }
  if (dynamic_cast<asmc::Cmov *>(inst) != nullptr) {
    auto *cmov = dynamic_cast<asmc::Cmov *>(inst);
    std::string canon;
    if (plainRegister(cmov->to, canon))
      st[locOfReg(canon)] = freshKey(idx);
    return true;
  }
  return false; // unmodeled: poison the block
}

void copyPropPass(std::vector<asmc::Instruction *> &insts) {
  const ModuleInfo info = analyzeModule(insts);
  const std::vector<FuncSeg> segs = segmentFunctions(insts);
  static const char *allGprs[] = {"rax", "rbx", "rcx", "rdx", "rsi", "rdi",
                                  "rbp", "rsp", "r8",  "r9",  "r10", "r11",
                                  "r12", "r13", "r14", "r15"};
  for (const auto &seg : segs) {
    // A jump back to the entry label would invalidate the seeded
    // entry state; skip such segments entirely.
    bool entryTargeted = false;
    for (std::size_t k = seg.labelIdx; k < seg.segEnd && !entryTargeted; ++k) {
      std::string *t = anyJumpTarget(insts[k]);
      if (t != nullptr && *t == seg.name)
        entryTargeted = true;
    }
    if (entryTargeted)
      continue;
    SegCFG cfg;
    if (!buildSegCFG(insts, seg, cfg))
      continue;
    const int nb = static_cast<int>(cfg.blocks.size());
    // Root blocks (alternate entries) start from no facts.
    std::set<int> rootBlocks;
    const auto rit = info.interiorRoots.find(seg.name);
    if (rit != info.interiorRoots.end())
      for (const std::string &name : rit->second) {
        const auto it = cfg.labelBlock.find(name);
        if (it != cfg.labelBlock.end())
          rootBlocks.insert(it->second);
      }
    ValueState entry;
    for (const char *r : allGprs)
      entry[locOfReg(r)] = "entry:" + locOfReg(r);
    for (std::size_t k = seg.labelIdx; k < seg.segEnd; ++k)
      for (const std::string *f : operandFields(insts[k]))
        if (isFrameSlot(*f))
          entry[locOfSlot(*f)] = "entry:" + locOfSlot(*f);
    auto inStateFor = [&](int b, const std::vector<ValueState> &out,
                          const std::vector<char> &hasOut) {
      ValueState in;
      if (b == 0)
        return entry;
      if (rootBlocks.count(b))
        return in;
      // Count ALL predecessors, reachable or not: a block that is
      // the fall-through continuation of a .stack_cleanup cluster
      // (an alternate entry the text CFG cannot see being entered)
      // or that sits behind any other unmodeled entry must be
      // treated as a merge. Inheriting one visible predecessor's
      // facts there once rewrote a compare against a frame slot
      // whose $0 store the real second path had overwritten
      // (deque ensure_room).
      if (cfg.blocks[b].pred.size() != 1)
        return in;
      const int single = cfg.blocks[b].pred[0];
      if (cfg.reachable[single] && hasOut[single])
        return out[single];
      return in; // predecessor not yet computed
    };
    std::vector<ValueState> out(nb), inStates(nb);
    std::vector<char> hasOut(nb, 0);
    long dummy = 0;
    for (int round = 0; round < nb + 2; ++round) {
      bool changed = false;
      for (int b = 0; b < nb; ++b) {
        ValueState in = inStateFor(b, out, hasOut);
        inStates[b] = in;
        ValueState cur = in;
        bool poisoned = false;
        for (std::size_t k = cfg.blocks[b].start; k < cfg.blocks[b].end; ++k)
          if (!copyStep(insts[k], k, cur, false, dummy)) {
            poisoned = true;
            break;
          }
        ValueState newOut = poisoned ? ValueState{} : cur;
        if (!hasOut[b] || newOut != out[b]) {
          out[b] = std::move(newOut);
          hasOut[b] = 1;
          changed = true;
        }
      }
      if (!changed)
        break;
    }
    // Rewrite walk with the converged incoming states.
    for (int b = 0; b < nb; ++b) {
      ValueState cur = inStates[b];
      for (std::size_t k = cfg.blocks[b].start; k < cfg.blocks[b].end; ++k)
        if (!copyStep(insts[k], k, cur, true, funcStats.copyRewrites))
          break;
    }
  }
}

void spliceRange(std::vector<asmc::Instruction *> &insts, std::size_t begin,
                 std::size_t end, std::vector<asmc::Instruction *> repl) {
  std::vector<asmc::Instruction *> next;
  next.reserve(insts.size() - (end - begin) + repl.size());
  next.insert(next.end(), insts.begin(), insts.begin() + begin);
  next.insert(next.end(), repl.begin(), repl.end());
  next.insert(next.end(), insts.begin() + end, insts.end());
  insts = std::move(next);
}

// Run fn(seg) once per function segment, recomputing the segmentation
// after each call (fn may splice the instruction list, shifting the
// indices of later segments; segment names are stable identifiers).
template <typename F>
void forEachSegmentFresh(std::vector<asmc::Instruction *> &insts, F &&fn) {
  std::set<std::string> done;
  while (true) {
    const std::vector<FuncSeg> segs = segmentFunctions(insts);
    bool progressed = false;
    for (const auto &seg : segs) {
      if (done.count(seg.name))
        continue;
      fn(seg);
      done.insert(seg.name);
      progressed = true;
      break;
    }
    if (!progressed)
      break;
  }
}

bool entryLabelTargeted(const std::vector<asmc::Instruction *> &insts,
                        const FuncSeg &seg) {
  for (std::size_t k = seg.labelIdx; k < seg.segEnd; ++k) {
    std::string *t = anyJumpTarget(insts[k]);
    if (t != nullptr && *t == seg.name)
      return true;
  }
  return false;
}

// --- pass 3: tail calls
// ---------------------------------------------------------
//
// A Call at push/pop depth 0 whose next significant instruction is a
// Return is replaced by a TailJmp (leave; jmp target): the frame is
// torn down exactly as Return would do it, and the target returns
// directly to this function's caller. Soundness rests on: the depth
// fixpoint proving a unique depth of 0 at the call (no outstanding
// saved registers the normal path would restore — a Call immediately
// before Return in this codegen has none, and the fixpoint proves
// it), the target being a plain symbol, and the segment having no
// alternate entry points (which would void the depth analysis).

void tailCallPass(std::vector<asmc::Instruction *> &insts) {
  const ModuleInfo info = analyzeModule(insts);
  forEachSegmentFresh(insts, [&](const FuncSeg &seg) {
    if (segmentHasInteriorRoots(info, seg) || entryLabelTargeted(insts, seg))
      return;
    // Address-taken functions are callbacks into the compiler's own
    // machinery (error grafts, deleters, cleanup handlers) and can
    // follow private result protocols (the DetailedError graft's
    // caller reads its result back through the frame the tail jump
    // would tear down). Never tail-convert inside them.
    if (info.addrTaken.count(seg.name))
      return;
    const std::size_t begin = seg.prologueEnd, end = seg.segEnd;
    if (begin >= end)
      return;
    std::unordered_map<std::string, std::size_t> labelAt;
    for (std::size_t k = seg.labelIdx; k < end; ++k)
      if (auto *label = dynamic_cast<asmc::Label *>(insts[k]))
        labelAt[label->label] = k;
    // Stack-depth fixpoint: depth[i] is the push/pop depth before
    // instruction i, relative to just after the prologue.
    std::vector<long> depth(insts.size(), -1);
    std::vector<char> amb(insts.size(), 0);
    std::vector<std::size_t> work;
    depth[begin] = 0;
    work.push_back(begin);
    bool bad = false;
    while (!work.empty() && !bad) {
      const std::size_t i = work.back();
      work.pop_back();
      long dAfter = depth[i];
      if (dynamic_cast<asmc::Push *>(insts[i]) != nullptr)
        dAfter = depth[i] + 1;
      else if (dynamic_cast<asmc::Pop *>(insts[i]) != nullptr)
        dAfter = depth[i] - 1;
      if (dAfter < 0) {
        bad = true;
        break;
      }
      std::vector<std::size_t> succs;
      if (dynamic_cast<asmc::Return *>(insts[i]) != nullptr ||
          dynamic_cast<asmc::TailJmp *>(insts[i]) != nullptr) {
        if (auto *tj = dynamic_cast<asmc::TailJmp *>(insts[i])) {
          const auto it = labelAt.find(tj->to);
          if (it != labelAt.end())
            succs.push_back(it->second);
        }
      } else if (std::string *t = anyJumpTarget(insts[i])) {
        const auto it = labelAt.find(*t);
        if (it != labelAt.end())
          succs.push_back(it->second);
        if (isCondJump(insts[i]) && i + 1 < end)
          succs.push_back(i + 1);
      } else if (i + 1 < end) {
        succs.push_back(i + 1);
      }
      for (std::size_t t : succs) {
        if (amb[i]) {
          if (!amb[t]) {
            amb[t] = 1;
            work.push_back(t);
          }
        } else if (depth[t] == -1) {
          depth[t] = dAfter;
          work.push_back(t);
        } else if (depth[t] != dAfter && !amb[t]) {
          amb[t] = 1;
          work.push_back(t);
        }
      }
    }
    if (bad)
      return;
    // Segment-level may-analysis: locations (registers / frame
    // slots) that may hold the address of a frame slot anywhere in
    // this segment. Union semantics over the whole segment (a
    // location marked once stays marked): a lea of a frame slot
    // seeds its destination; a mov propagates the mark from source
    // to destination; an instruction reading %rbp marks its writes.
    // Deliberately conservative — it forfeits tail conversion in
    // functions that pass frame addresses to SOME call, in exchange
    // for never tearing down a frame whose address is an argument.
    std::set<std::string> frameAddrEscaped;
    {
      auto locOfOperand = [](const std::string &op, std::string &loc) {
        std::string canon;
        if (parseFullRegister(op, canon)) {
          loc = locOfReg(canon);
          return true;
        }
        if (isFrameSlot(op)) {
          loc = locOfSlot(op);
          return true;
        }
        return false;
      };
      bool changed = true;
      while (changed) {
        changed = false;
        for (std::size_t k = begin; k < end; ++k) {
          asmc::Instruction *in = insts[k];
          if (auto *lea = dynamic_cast<asmc::Lea *>(in)) {
            std::string loc;
            if (isFrameSlot(lea->from) && locOfOperand(lea->to, loc) &&
                !frameAddrEscaped.count(loc)) {
              frameAddrEscaped.insert(loc);
              changed = true;
            }
            continue;
          }
          if (isMovFamily(in)) {
            std::string from, to;
            asmc::Size msize;
            if (!movOperands(in, from, to, msize))
              continue;
            std::string sloc, dloc;
            if (!locOfOperand(to, dloc))
              continue;
            if ((from == "%rbp" ||
                 (locOfOperand(from, sloc) && frameAddrEscaped.count(sloc))) &&
                !frameAddrEscaped.count(dloc)) {
              frameAddrEscaped.insert(dloc);
              changed = true;
            }
            continue;
          }
          bool readsRbp = false;
          for (const std::string *f : operandFields(in))
            if (*f == "%rbp")
              readsRbp = true;
          if (readsRbp) {
            const Effects fx = effectsOf(in);
            for (const std::string &w : fx.writes) {
              std::string canon;
              if (parseFullRegister("%" + w, canon) &&
                  !frameAddrEscaped.count(locOfReg(canon))) {
                frameAddrEscaped.insert(locOfReg(canon));
                changed = true;
              }
            }
          }
        }
      }
    }
    std::map<std::size_t, std::string> tailAt;
    std::set<std::size_t> dropReturns;
    std::set<std::size_t> dropMid; // pops / result store between call and ret
    // Registers a pre-return Pop may restore: caller-saved only
    // (rax holds the result; rsp/rbp are the frame; callee-saved
    // registers are ABI-visible to the caller and must be restored
    // exactly as the original code does).
    static const std::set<std::string> tailPopOk = {"rcx", "rdx", "rsi", "rdi",
                                                    "r8",  "r9",  "r10", "r11"};
    for (std::size_t i = begin; i < end; ++i) {
      auto *call = dynamic_cast<asmc::Call *>(insts[i]);
      if (call == nullptr || depth[i] < 0 || amb[i])
        continue;
      const std::string &fn = call->function;
      if (fn.empty() || fn.find_first_of("%*()") != std::string::npos)
        continue; // indirect or computed target: not a plain symbol
      // A tail jump tears the frame down BEFORE the target runs, so
      // the target's own frame lands on this frame's stack region.
      // If an argument register may hold the address of one of this
      // frame's slots at the call (the _fString varargs protocol
      // passes exactly that: rsi = lea of a frame slot, often via a
      // slot round-trip), the target reads its arguments from memory
      // its own prologue and locals overwrite. frameAddrEscaped is
      // a segment-level may-analysis (see below); refuse the
      // conversion when any argument register is in it.
      {
        bool argTainted = false;
        for (const char *r : {"rdi", "rsi", "rdx", "rcx", "r8", "r9"})
          if (frameAddrEscaped.count(locOfReg(r)))
            argTainted = true;
        if (argTainted)
          continue;
      }

      // The codegen's return shape: call; pop* (restoring registers
      // saved around the call — their values are dead once we
      // return); optionally movq %rax, <return slot>; return. The
      // TailJmp's leave resets rsp from rbp, so dropping the pops is
      // stack-neutral; the return-slot store dies with the frame.
      std::size_t j = nextSig(insts, i + 1, end);
      std::vector<std::size_t> mid;
      bool shapeOk = true;
      // Registers currently holding the call's result value (the
      // codegen shuffles it through scratch registers and into the
      // return slot before returning; all of that is dead once the
      // frame is torn down, and %rax itself is never overwritten).
      std::set<std::string> resultRegs{"rax"};
      std::set<std::string> resultSlots;
      while (j < end) {
        if (dynamic_cast<asmc::nop *>(insts[j]) != nullptr) {
          mid.push_back(j);
          j = nextSig(insts, j + 1, end);
          continue;
        }
        if (auto *pop = dynamic_cast<asmc::Pop *>(insts[j])) {
          std::string canon;
          if (!parseFullRegister(pop->op, canon) || !tailPopOk.count(canon)) {
            shapeOk = false;
            break;
          }
          mid.push_back(j);
          j = nextSig(insts, j + 1, end);
          continue;
        }
        if (isSelfMov(insts[j])) {
          mid.push_back(j); // identity move: a no-op in any position
          j = nextSig(insts, j + 1, end);
          continue;
        }
        if (isMovFamily(insts[j])) {
          std::string from, to;
          asmc::Size msize;
          std::string fromCanon;
          if (movOperands(insts[j], from, to, msize)) {
            if (parseFullRegister(from, fromCanon) &&
                resultRegs.count(fromCanon)) {
              std::string toCanon;
              if (isFrameSlot(to)) {
                resultSlots.insert(to);
                mid.push_back(j); // result store into the dying frame
                j = nextSig(insts, j + 1, end);
                continue;
              }
              if (parseFullRegister(to, toCanon) && toCanon != "rax" &&
                  toCanon != "rsp" && toCanon != "rbp") {
                resultRegs.insert(toCanon);
                mid.push_back(j); // result copy into a scratch register
                j = nextSig(insts, j + 1, end);
                continue;
              }
            } else if (isFrameSlot(from) && resultSlots.count(from)) {
              // Reload of the just-stored result (the codegen's
              // return-slot protocol): the value is unchanged.
              std::string toCanon;
              if (parseFullRegister(to, toCanon) && toCanon != "rsp" &&
                  toCanon != "rbp") {
                resultRegs.insert(toCanon);
                mid.push_back(j);
                j = nextSig(insts, j + 1, end);
                continue;
              }
            }
          }
        }
        break;
      }
      if (!shapeOk || j >= end)
        continue;
      if (dynamic_cast<asmc::Return *>(insts[j]) != nullptr) {
        tailAt[i] = fn;
        dropReturns.insert(j);
        for (std::size_t m : mid)
          dropMid.insert(m);
      } else if (dynamic_cast<asmc::Label *>(insts[j]) != nullptr) {
        // A label intervenes: other paths reach the Return without
        // passing the call, so the Return stays; the pops and the
        // result store on this path are still dead after a tail jump.
        const std::size_t j2 = nextSig(insts, j + 1, end);
        if (j2 < end && dynamic_cast<asmc::Return *>(insts[j2]) != nullptr) {
          tailAt[i] = fn;
          for (std::size_t m : mid)
            dropMid.insert(m);
        }
      }
    }
    if (tailAt.empty())
      return;
    std::vector<asmc::Instruction *> repl;
    repl.reserve(end - seg.labelIdx);
    for (std::size_t k = seg.labelIdx; k < end; ++k) {
      if (dropReturns.count(k) || dropMid.count(k)) {
        delete insts[k];
        continue;
      }
      const auto it = tailAt.find(k);
      if (it != tailAt.end()) {
        auto *tj = new asmc::TailJmp();
        tj->to = it->second;
        repl.push_back(tj);
        delete insts[k];
        ++funcStats.tailCalls;
        continue;
      }
      repl.push_back(insts[k]);
    }
    spliceRange(insts, seg.labelIdx, end, std::move(repl));
  });
}

// --- pass 4: branch-to-cmov
// -----------------------------------------------------
//
// Pattern A (two-sided select):
//   cmp; jcc Lelse; mov A -> D; jmp Lend; Lelse: mov B -> D; Lend:
// becomes
//   cmp; mov A -> D; cmov<cc> B -> D; Lend:
// Pattern B (skip select):
//   cmp; jcc Lend; mov A -> D; Lend:
// becomes
//   cmp; cmov<inverse cc> A -> D; Lend:
// The cmov source must be safe to evaluate unconditionally: a
// register other than D, or a frame slot (always mapped). The
// preloaded side (pattern A's A) may additionally be an immediate.
// Memory operands beyond frame slots never qualify: a cmov reads its
// source even when the condition is false, and the preloaded mov in
// pattern A executes on both paths after the transform.

std::string ccOfJump(asmc::Instruction *inst) {
  if (dynamic_cast<asmc::Je *>(inst))
    return "e";
  if (dynamic_cast<asmc::Jne *>(inst))
    return "ne";
  if (dynamic_cast<asmc::Jl *>(inst))
    return "l";
  if (dynamic_cast<asmc::Jle *>(inst))
    return "le";
  if (dynamic_cast<asmc::Jg *>(inst))
    return "g";
  if (dynamic_cast<asmc::Jge *>(inst))
    return "ge";
  return "";
}

std::string inverseCc(const std::string &cc) {
  if (cc == "e")
    return "ne";
  if (cc == "ne")
    return "e";
  if (cc == "l")
    return "ge";
  if (cc == "ge")
    return "l";
  if (cc == "le")
    return "g";
  if (cc == "g")
    return "le";
  return "";
}

bool cmovDestOk(const std::string &to, std::string &canon) {
  return plainRegister(to, canon) && canon != "rsp" && canon != "rbp";
}

bool cmovSizeOk(asmc::Size size) {
  return size == asmc::Word || size == asmc::DWord || size == asmc::QWord ||
         size == asmc::AUTO;
}

// A source a cmov may read unconditionally (not an immediate: cmov
// has no immediate form).
bool cmovSourceOk(const std::string &from, const std::string &destCanon) {
  std::string canon;
  if (plainRegister(from, canon))
    return canon != destCanon;
  return isFrameSlot(from);
}

// A source the pattern-A preload mov may evaluate on both paths.
bool preloadSourceOk(const std::string &from) {
  if (!from.empty() && from[0] == '$')
    return true;
  std::string canon;
  if (plainRegister(from, canon))
    return true;
  return isFrameSlot(from);
}

// nextSig variant that also skips nops (the peephole deletes them
// later anyway; the codegen sprinkles them between a store and its
// label, which must not break pattern adjacency).
std::size_t nextSigCmov(const std::vector<asmc::Instruction *> &v,
                        std::size_t i, std::size_t limit) {
  while (i < limit && (dynamic_cast<asmc::CoveragePoint *>(v[i]) != nullptr ||
                       dynamic_cast<asmc::nop *>(v[i]) != nullptr))
    ++i;
  return i;
}

void cmovPass(std::vector<asmc::Instruction *> &insts) {
  forEachSegmentFresh(insts, [&](const FuncSeg &seg) {
    const std::size_t begin = seg.labelIdx, end = seg.segEnd;
    std::vector<asmc::Instruction *> out;
    out.reserve(end - begin);
    std::size_t i = begin;
    while (i < end) {
      auto *cmp = dynamic_cast<asmc::Cmp *>(insts[i]);
      bool matched = false;
      if (cmp != nullptr && cmp->op == asmc::Hard) {
        const std::size_t j = nextSigCmov(insts, i + 1, end);
        if (j < end && isCondJump(insts[j]) && !ccOfJump(insts[j]).empty()) {
          const std::string cc = ccOfJump(insts[j]);
          const std::string jtarget = *anyJumpTarget(insts[j]);
          const std::size_t a = nextSigCmov(insts, j + 1, end);
          std::string fromA, toA;
          asmc::Size sizeA;
          if (a < end && movOperands(insts[a], fromA, toA, sizeA)) {
            std::string destCanon;
            // Pattern B first (shorter span).
            const std::size_t l1 = nextSigCmov(insts, a + 1, end);
            auto *l1Label =
                l1 < end ? dynamic_cast<asmc::Label *>(insts[l1]) : nullptr;
            if (l1Label != nullptr && l1Label->label == jtarget &&
                cmovDestOk(toA, destCanon) && cmovSizeOk(sizeA) &&
                cmovSourceOk(fromA, destCanon)) {
              out.push_back(insts[i]); // cmp
              auto *cm = new asmc::Cmov();
              cm->cc = inverseCc(cc);
              cm->from = fromA;
              cm->to = toA;
              out.push_back(cm);
              for (std::size_t k = i + 1; k < l1; ++k)
                if (dynamic_cast<asmc::CoveragePoint *>(insts[k]) != nullptr)
                  out.push_back(insts[k]);
              out.push_back(insts[l1]);
              delete insts[j];
              delete insts[a];
              ++funcStats.cmovs;
              i = l1 + 1;
              matched = true;
            }
            // Pattern C (conditional slot update — the select shape
            // this codegen actually emits):
            //   cmp; jcc L; mov A -> R1; [mov R1 -> R2;] mov Rn -> D; L:
            // becomes
            //   mov D -> Rn; cmp; cmov<inv cc> A -> Rn; mov Rn -> D; L:
            // Sound when every chain register is never read again in
            // the segment (the preload changes Rn's value on the
            // jump path, where the original left it untouched), A is
            // a register outside the chain or a frame slot (never an
            // immediate: cmov has no immediate form), and D is a
            // frame slot.
            if (!matched) {
              // Follow the register chain from mov1 (at a) to the
              // final store into a frame slot.
              std::vector<std::size_t> chain{a};
              std::vector<std::string> chainRegs;
              std::string firstCanon;
              bool chainOk =
                  plainRegister(toA, firstCanon) && cmovSizeOk(sizeA);
              if (chainOk)
                chainRegs.push_back(firstCanon);
              std::size_t storeIdx = static_cast<std::size_t>(-1);
              std::string storeFrom, storeTo;
              asmc::Size storeSize;
              while (chainOk && storeIdx == static_cast<std::size_t>(-1)) {
                const std::size_t nxt =
                    nextSigCmov(insts, chain.back() + 1, end);
                std::string cf, ct;
                asmc::Size cs;
                if (nxt >= end || !movOperands(insts[nxt], cf, ct, cs) ||
                    cs != sizeA)
                  break;
                std::string prevDest;
                {
                  std::string pf, pt;
                  asmc::Size ps;
                  movOperands(insts[chain.back()], pf, pt, ps);
                  prevDest = pt;
                }
                if (cf != prevDest)
                  break;
                if (isFrameSlot(ct)) {
                  storeIdx = nxt;
                  storeFrom = cf;
                  storeTo = ct;
                  storeSize = cs;
                } else {
                  std::string ccanon;
                  if (!plainRegister(ct, ccanon) || chain.size() >= 3)
                    break;
                  chain.push_back(nxt);
                  chainRegs.push_back(ccanon);
                }
              }
              const std::size_t l = storeIdx == static_cast<std::size_t>(-1)
                                        ? end
                                        : nextSigCmov(insts, storeIdx + 1, end);
              auto *lLabel =
                  l < end ? dynamic_cast<asmc::Label *>(insts[l]) : nullptr;
              bool regsOk = chainOk &&
                            storeIdx != static_cast<std::size_t>(-1) &&
                            lLabel != nullptr && lLabel->label == jtarget;
              std::set<std::string> chainSet;
              if (regsOk) {
                for (const std::string &c : chainRegs) {
                  if (c == "rsp" || c == "rbp" || c == "rax" ||
                      chainSet.count(c))
                    regsOk = false;
                  chainSet.insert(c);
                }
              }
              if (regsOk) {
                const std::string &aval = fromA;
                const std::string &finalReg = chainRegs.back();
                std::string finalToken;
                {
                  std::string pf, pt;
                  asmc::Size ps;
                  movOperands(insts[chain.back()], pf, pt, ps);
                  finalToken = pt;
                }
                std::string aCanon;
                const bool aOk =
                    (plainRegister(aval, aCanon) && !chainSet.count(aCanon)) ||
                    isFrameSlot(aval);
                bool rDead = aOk;
                if (rDead) {
                  // No chain register may be read later in the
                  // segment before being fully overwritten in the
                  // same basic block (a full-width or 32-bit mov
                  // into it shadows the branch value for the rest of
                  // that block; block boundaries reset shadowing
                  // because other paths merge there). A call reads
                  // the unshadowed argument registers.
                  static const std::set<std::string> argRegs = {
                      "rdi", "rsi", "rdx", "rcx", "r8", "r9"};
                  std::set<std::string> shadowed;
                  for (std::size_t k = l + 1; k < end && rDead; ++k) {
                    asmc::Instruction *later = insts[k];
                    if (dynamic_cast<asmc::Label *>(later) != nullptr ||
                        anyJumpTarget(later) != nullptr ||
                        dynamic_cast<asmc::Return *>(later) != nullptr) {
                      shadowed.clear();
                      continue;
                    }
                    if (dynamic_cast<asmc::Call *>(later) != nullptr) {
                      for (const std::string &c : chainRegs)
                        if (argRegs.count(c) && !shadowed.count(c))
                          rDead = false;
                      shadowed.clear();
                      continue;
                    }
                    if (dynamic_cast<asmc::SysCall *>(later) != nullptr) {
                      for (const std::string &c : chainRegs)
                        if ((argRegs.count(c) || c == "rax") &&
                            !shadowed.count(c))
                          rDead = false;
                      shadowed.clear();
                      continue;
                    }
                    std::string dFrom, dTo;
                    asmc::Size dSize;
                    if (movOperands(later, dFrom, dTo, dSize)) {
                      for (const std::string &c : chainRegs)
                        if (registersIn(dFrom).count(c) && !shadowed.count(c))
                          rDead = false;
                      // A 64-bit or 32-bit write fully defines the
                      // register (32-bit writes zero the top half).
                      std::string wCanon;
                      if (plainRegister(dTo, wCanon) &&
                          chainSet.count(wCanon) &&
                          (dSize == asmc::QWord || dSize == asmc::DWord ||
                           (dSize == asmc::AUTO &&
                            parseFullRegister(dTo, wCanon))))
                        shadowed.insert(wCanon);
                      continue;
                    }
                    for (const std::string *f : operandFields(later))
                      for (const std::string &c : chainRegs)
                        if (registersIn(*f).count(c) && !shadowed.count(c))
                          rDead = false;
                  }
                }
                if (rDead) {
                  // Preload: a mov D -> Rn of the store's class.
                  asmc::Instruction *store = insts[storeIdx];
                  asmc::Instruction *preload = nullptr;
                  if (dynamic_cast<asmc::Movq *>(store) != nullptr) {
                    auto *m = new asmc::Movq();
                    m->from = storeTo;
                    m->to = finalToken;
                    preload = m;
                  } else if (dynamic_cast<asmc::Movl *>(store) != nullptr) {
                    auto *m = new asmc::Movl();
                    m->from = storeTo;
                    m->to = finalToken;
                    preload = m;
                  } else if (auto *mv = dynamic_cast<asmc::Mov *>(store)) {
                    auto *m = new asmc::Mov();
                    m->op = mv->op;
                    m->size = mv->size;
                    m->from = storeTo;
                    m->to = finalToken;
                    preload = m;
                  }
                  if (preload != nullptr) {
                    out.push_back(preload);
                    out.push_back(insts[i]); // cmp
                    auto *cm = new asmc::Cmov();
                    cm->cc = inverseCc(cc);
                    cm->from = aval;
                    cm->to = finalToken;
                    out.push_back(cm);
                    out.push_back(store); // mov Rn -> D
                    for (std::size_t k = i + 1; k < l; ++k)
                      if (dynamic_cast<asmc::CoveragePoint *>(insts[k]) !=
                          nullptr)
                        out.push_back(insts[k]);
                    out.push_back(insts[l]); // L
                    delete insts[j];
                    for (std::size_t ci : chain)
                      delete insts[ci];
                    ++funcStats.cmovs;
                    i = l + 1;
                    matched = true;
                  }
                }
              }
            }
            // Pattern A.
            if (!matched) {
              const std::size_t g = nextSigCmov(insts, a + 1, end);
              auto *jmp =
                  g < end ? dynamic_cast<asmc::Jmp *>(insts[g]) : nullptr;
              const std::size_t e1 = nextSigCmov(insts, g + 1, end);
              auto *e1Label =
                  e1 < end ? dynamic_cast<asmc::Label *>(insts[e1]) : nullptr;
              const std::size_t b = nextSigCmov(insts, e1 + 1, end);
              std::string fromB, toB;
              asmc::Size sizeB;
              const std::size_t l2 = nextSigCmov(insts, b + 1, end);
              auto *l2Label =
                  l2 < end ? dynamic_cast<asmc::Label *>(insts[l2]) : nullptr;
              if (jmp != nullptr && e1Label != nullptr &&
                  e1Label->label == jtarget && b < end &&
                  movOperands(insts[b], fromB, toB, sizeB) &&
                  l2Label != nullptr && l2Label->label == jmp->to &&
                  toA == toB && sizeA == sizeB && cmovSizeOk(sizeA) &&
                  cmovDestOk(toA, destCanon) && preloadSourceOk(fromA) &&
                  cmovSourceOk(fromB, destCanon)) {
                // Lelse must be referenced only by this conditional jump.
                long refs = 0;
                for (std::size_t k = begin; k < end; ++k) {
                  std::string *t = anyJumpTarget(insts[k]);
                  if (t != nullptr && *t == jtarget)
                    ++refs;
                  for (const std::string *f : operandFields(insts[k]))
                    if (*f == jtarget)
                      ++refs;
                }
                if (refs == 1) {
                  out.push_back(insts[i]); // cmp
                  out.push_back(insts[a]); // mov A -> D
                  auto *cm = new asmc::Cmov();
                  cm->cc = cc;
                  cm->from = fromB;
                  cm->to = toA;
                  out.push_back(cm);
                  for (std::size_t k = i + 1; k < l2; ++k)
                    if (dynamic_cast<asmc::CoveragePoint *>(insts[k]) !=
                        nullptr)
                      out.push_back(insts[k]);
                  out.push_back(insts[l2]); // Lend label
                  delete insts[j];
                  delete insts[g];
                  delete insts[e1];
                  delete insts[b];
                  ++funcStats.cmovs;
                  i = l2 + 1;
                  matched = true;
                }
              }
            }
          }
        }
      }
      if (!matched) {
        out.push_back(insts[i]);
        ++i;
      }
    }
    spliceRange(insts, begin, end, std::move(out));
  });
}

// --- pass 6: loop-invariant motion
// ----------------------------------------------
//
// Natural loops via back edges over an explicit dominator computation.
// Candidates are Mov/Lea instructions in the loop HEADER's
// straight-line prefix (before any jump/call/div): they set no flags
// and cannot trap, so executing them once in the preheader instead of
// once per iteration is unobservable — provided the moved value's
// source operands are never written anywhere in the loop, the
// destination is written only by the candidate itself, no earlier
// header instruction reads the destination, the preheader is the
// header's only outside predecessor and its only successor is the
// header, and every loop exit block is reachable only from inside the
// loop (so no outside path can observe the destination's old value
// after skipping the loop).

void loopWrites(asmc::Instruction *inst, std::map<std::string, long> &regW,
                std::set<std::string> &slotW, bool &anySlot, bool &hasCall,
                bool &hasUnknown) {
  std::string canon;
  if (dynamic_cast<asmc::CoveragePoint *>(inst) != nullptr ||
      dynamic_cast<asmc::Label *>(inst) != nullptr ||
      anyJumpTarget(inst) != nullptr ||
      dynamic_cast<asmc::Return *>(inst) != nullptr ||
      dynamic_cast<asmc::Cmp *>(inst) != nullptr ||
      dynamic_cast<asmc::nop *>(inst) != nullptr)
    return;
  if (isMovFamily(inst) || dynamic_cast<asmc::Movzbl *>(inst) != nullptr) {
    std::string from, to;
    asmc::Size size;
    if (isMovFamily(inst) && movOperands(inst, from, to, size)) {
      if (plainRegister(to, canon))
        regW[canon]++;
      else if (isFrameSlot(to))
        slotW.insert(to);
      else if (to.find('(') != std::string::npos)
        anySlot = true;
      return;
    }
    auto *mz = dynamic_cast<asmc::Movzbl *>(inst);
    if (mz != nullptr && plainRegister(mz->to, canon)) {
      regW[canon]++;
      return;
    }
  }
  if (auto *mdq = dynamic_cast<asmc::Movdqu *>(inst)) {
    if (mdq->to.find('(') != std::string::npos)
      anySlot = true;
    return;
  }
  if (auto *lea = dynamic_cast<asmc::Lea *>(inst)) {
    if (plainRegister(lea->to, canon))
      regW[canon]++;
    return;
  }
  if (auto *div = dynamic_cast<asmc::Div *>(inst)) {
    (void)div;
    regW["rax"]++;
    regW["rdx"]++;
    return;
  }
  if (auto *arith = dynamic_cast<asmc::ArithInst *>(inst)) {
    if (plainRegister(arith->op2, canon))
      regW[canon]++;
    else if (isFrameSlot(arith->op2))
      slotW.insert(arith->op2);
    else if (arith->op2.find('(') != std::string::npos)
      anySlot = true;
    return;
  }
  if (auto *sub = dynamic_cast<asmc::Subq *>(inst)) {
    if (plainRegister(sub->op2, canon))
      regW[canon]++;
    else if (isFrameSlot(sub->op2))
      slotW.insert(sub->op2);
    return;
  }
  if (auto *pop = dynamic_cast<asmc::Pop *>(inst)) {
    if (plainRegister(pop->op, canon))
      regW[canon]++;
    else if (isFrameSlot(pop->op))
      slotW.insert(pop->op);
    else if (pop->op.find('(') != std::string::npos)
      anySlot = true;
    return;
  }
  if (dynamic_cast<asmc::Push *>(inst) != nullptr)
    return;
  if (auto *cmov = dynamic_cast<asmc::Cmov *>(inst)) {
    if (plainRegister(cmov->to, canon))
      regW[canon]++;
    return;
  }
  if (dynamic_cast<asmc::Sete *>(inst) != nullptr ||
      dynamic_cast<asmc::Setne *>(inst) != nullptr ||
      dynamic_cast<asmc::Setl *>(inst) != nullptr ||
      dynamic_cast<asmc::Setle *>(inst) != nullptr ||
      dynamic_cast<asmc::Setg *>(inst) != nullptr ||
      dynamic_cast<asmc::Setge *>(inst) != nullptr ||
      dynamic_cast<asmc::Setb *>(inst) != nullptr ||
      dynamic_cast<asmc::Setbe *>(inst) != nullptr ||
      dynamic_cast<asmc::Seta *>(inst) != nullptr ||
      dynamic_cast<asmc::Setae *>(inst) != nullptr) {
    const std::vector<const std::string *> fields = operandFields(inst);
    if (!fields.empty()) {
      if (plainRegister(*fields[0], canon))
        regW[canon]++;
      else if (isFrameSlot(*fields[0]))
        slotW.insert(*fields[0]);
      else if (fields[0]->find('(') != std::string::npos)
        anySlot = true;
    }
    return;
  }
  if (dynamic_cast<asmc::Call *>(inst) != nullptr) {
    hasCall = true;
    anySlot = true; // a callee may write any escaped frame slot
    static const char *callerSaved[] = {"rax", "rcx", "rdx", "rsi", "rdi",
                                        "r8",  "r9",  "r10", "r11"};
    for (const char *r : callerSaved)
      regW[r]++;
    return;
  }
  if (dynamic_cast<asmc::SysCall *>(inst) != nullptr) {
    hasCall = true;
    anySlot = true;
    static const char *all[] = {"rax", "rbx", "rcx", "rdx", "rsi", "rdi",
                                "rbp", "rsp", "r8",  "r9",  "r10", "r11",
                                "r12", "r13", "r14", "r15"};
    for (const char *r : all)
      regW[r]++;
    return;
  }
  hasUnknown = true;
}

void licmPass(std::vector<asmc::Instruction *> &insts) {
  const ModuleInfo info = analyzeModule(insts);
  forEachSegmentFresh(insts, [&](const FuncSeg &seg) {
    if (segmentHasInteriorRoots(info, seg) || entryLabelTargeted(insts, seg))
      return;
    SegCFG cfg;
    if (!buildSegCFG(insts, seg, cfg))
      return;
    const int nb = static_cast<int>(cfg.blocks.size());
    // Pointer blocks (same partition, mutable contents).
    std::vector<std::vector<asmc::Instruction *>> pb(nb);
    for (int b = 0; b < nb; ++b)
      for (std::size_t k = cfg.blocks[b].start; k < cfg.blocks[b].end; ++k)
        pb[b].push_back(insts[k]);
    // Dominators over reachable blocks.
    std::set<int> allReach;
    for (int b = 0; b < nb; ++b)
      if (cfg.reachable[b])
        allReach.insert(b);
    std::vector<std::set<int>> dom(nb, allReach);
    dom[0] = {0};
    for (bool changed = true; changed;) {
      changed = false;
      for (int b = 1; b < nb; ++b) {
        if (!cfg.reachable[b])
          continue;
        std::set<int> nd;
        bool first = true;
        for (int p : cfg.blocks[b].pred) {
          if (!cfg.reachable[p])
            continue;
          if (first) {
            nd = dom[p];
            first = false;
          } else {
            std::set<int> inter;
            std::set_intersection(nd.begin(), nd.end(), dom[p].begin(),
                                  dom[p].end(),
                                  std::inserter(inter, inter.begin()));
            nd = std::move(inter);
          }
        }
        if (first)
          continue; // no reachable predecessor
        nd.insert(b);
        if (nd != dom[b]) {
          dom[b] = std::move(nd);
          changed = true;
        }
      }
    }
    // Back edges: succ H of X with H dominating X.
    struct BackEdge {
      int x, h;
    };
    std::vector<BackEdge> edges;
    for (int x = 0; x < nb; ++x) {
      if (!cfg.reachable[x])
        continue;
      for (int h : cfg.blocks[x].succ)
        if (cfg.reachable[h] && dom[x].count(h))
          edges.push_back({x, h});
    }
    bool anyHoist = false;
    for (const BackEdge &e : edges) {
      const int H = e.h;
      // Loop blocks: H plus everything that reaches e.x without passing H.
      std::set<int> loop{H};
      std::vector<int> stack{e.x};
      while (!stack.empty()) {
        const int v = stack.back();
        stack.pop_back();
        if (!loop.insert(v).second)
          continue;
        for (int p : cfg.blocks[v].pred)
          if (p != H && !loop.count(p) && cfg.reachable[p])
            stack.push_back(p);
      }
      // Preheader: exactly one outside predecessor P of H, and P's
      // only successor is H.
      int P = -1, outside = 0;
      for (int p : cfg.blocks[H].pred)
        if (!loop.count(p) && cfg.reachable[p]) {
          P = p;
          ++outside;
        }
      if (outside != 1 || P < 0)
        continue;
      if (cfg.blocks[P].succ.size() != 1 || cfg.blocks[P].succ[0] != H)
        continue;
      // Exit blocks must be reachable only from inside the loop.
      bool exitOk = true;
      for (int b : loop)
        for (int s : cfg.blocks[b].succ) {
          if (loop.count(s))
            continue;
          for (int p : cfg.blocks[s].pred)
            if (!loop.count(p))
              exitOk = false;
        }
      if (!exitOk)
        continue;
      // Written sets over the loop's current contents.
      std::map<std::string, long> regW;
      std::set<std::string> slotW;
      bool anySlot = false, hasCall = false, hasUnknown = false;
      for (int b : loop)
        for (auto *inst : pb[b])
          loopWrites(inst, regW, slotW, anySlot, hasCall, hasUnknown);
      if (hasUnknown)
        continue;
      // Candidates from the header's straight-line prefix.
      std::vector<asmc::Instruction *> &header = pb[H];
      std::vector<asmc::Instruction *> hoist;
      std::set<std::string> readBefore;
      for (auto *inst : header) {
        if (dynamic_cast<asmc::CoveragePoint *>(inst) != nullptr)
          continue;
        if (anyJumpTarget(inst) != nullptr ||
            dynamic_cast<asmc::Return *>(inst) != nullptr ||
            dynamic_cast<asmc::Call *>(inst) != nullptr ||
            dynamic_cast<asmc::SysCall *>(inst) != nullptr ||
            dynamic_cast<asmc::Div *>(inst) != nullptr)
          break; // end of the straight-line prefix
        // Registers this instruction reads (for later candidates).
        auto noteReads = [&]() {
          for (const std::string *f : operandFields(inst))
            for (const std::string &r : registersIn(*f))
              readBefore.insert(r);
        };
        std::string from, to, destCanon;
        asmc::Size size;
        bool isMov = isMovFamily(inst) && movOperands(inst, from, to, size);
        auto *lea = dynamic_cast<asmc::Lea *>(inst);
        if (isMov || lea != nullptr) {
          const std::string dest = isMov ? to : lea->to;
          const std::string src = isMov ? from : lea->from;
          bool ok = plainRegister(dest, destCanon) && destCanon != "rsp" &&
                    destCanon != "rbp" && regW[destCanon] == 1 &&
                    !readBefore.count(destCanon);
          if (ok && isMov) {
            std::string srcCanon;
            if (!src.empty() && src[0] == '$') {
              // immediate: always invariant
            } else if (parseFullRegister(src, srcCanon)) {
              ok = regW[srcCanon] == 0;
            } else if (isFrameSlot(src)) {
              ok = !hasCall && !anySlot && !slotW.count(src);
            } else {
              ok = false; // arbitrary memory could alias / move
            }
          } else if (ok && lea != nullptr) {
            for (const std::string &r : registersIn(src))
              if (regW[r] != 0)
                ok = false;
          }
          if (ok) {
            hoist.push_back(inst);
            continue; // a hoisted candidate's reads don't gate later ones
          }
        }
        noteReads();
      }
      if (hoist.empty())
        continue;
      // Remove candidates from the header; insert into the preheader
      // just before its terminating jump (or at its end).
      std::set<asmc::Instruction *> hoistSet(hoist.begin(), hoist.end());
      std::vector<asmc::Instruction *> newHeader;
      for (auto *inst : header)
        if (!hoistSet.count(inst))
          newHeader.push_back(inst);
      header = std::move(newHeader);
      std::vector<asmc::Instruction *> &pre = pb[P];
      std::size_t insertAt = pre.size();
      while (insertAt > 0 &&
             dynamic_cast<asmc::CoveragePoint *>(pre[insertAt - 1]) != nullptr)
        --insertAt;
      if (insertAt > 0 && anyJumpTarget(pre[insertAt - 1]) != nullptr)
        --insertAt;
      pre.insert(pre.begin() + static_cast<long>(insertAt), hoist.begin(),
                 hoist.end());
      funcStats.hoisted += static_cast<long>(hoist.size());
      anyHoist = true;
    }
    if (!anyHoist)
      return;
    std::vector<asmc::Instruction *> flat;
    for (int b = 0; b < nb; ++b)
      flat.insert(flat.end(), pb[b].begin(), pb[b].end());
    spliceRange(insts, seg.labelIdx, seg.segEnd, std::move(flat));
  });
}

void runFuncPasses(std::vector<asmc::Instruction *> &insts) {
  // Order matters: the shape-matching passes (tail calls, cmov) run
  // on the codegen's pristine instruction shapes first — copy
  // propagation rewrites operand tokens (it shortcuts exactly the
  // register chains the cmov pattern follows). Copy propagation then
  // cleans up everything, dead-block elimination runs again, and
  // LICM works on the final bodies.
  deadBlockPass(insts);
  tailCallPass(insts);
  cmovPass(insts);
  copyPropPass(insts);
  deadBlockPass(insts);
  licmPass(insts);
  printFuncStatsDelta();
}

// ---------------------------------------------------------------------------
// Function-local IR pass (v1, --opt-ir, DEFAULT ON with
// --no-opt-ir as the escape hatch, like the other asm passes).
//
// For each eligible function, the emitted instruction list is lifted
// into a function-local IR: basic blocks from the segment CFG, frame
// slots (-N(%rbp)) as named virtual registers (mutable, three-address
// form — the instruction list itself is the IR's operation list; SSA
// construction is deliberately out of v1, see DESIGN.md), a backward
// liveness analysis over those vregs, and a priority linear-scan
// allocation of the hottest loop-carried vregs to callee-saved
// registers that the function itself never references. Promoted
// values are saved to a small frame extension in the prologue and
// restored before every Return/TailJmp, so the function stays
// ABI-clean for its caller even though AFlat's own codegen treats
// r12-r15 as bare scratch inside a body.
//
// Eligibility is conservative — any doubt falls back to the untouched
// stack codegen for the whole function or the individual slot:
//   * exact codegen prologue (segmentFunctions/matchPrologue);
//   * no alternate entry points (interior roots, address-taken or
//     entry-label-targeted functions follow private protocols);
//   * no SysCall; no call to anything named like async/task/frame
//     machinery (async typed frames mirror the native frame — v1
//     must not disturb them, so async-shaped functions are out);
//   * a slot is promoted only when every one of its accesses is a
//     full-width (QWord/AUTO) operand accounted for in the operand
//     fields (a toString/field occurrence mismatch means some
//     instruction shape — cmov, setcc, lea, partial access — touches
//     it in a way this pass does not model: reject);
//   * its inferred byte range overlaps no other referenced slot;
//   * it is not live-in at function entry (no use before a dominating
//     definition — the register needs no initial load);
//   * it is not live across any Call (AFlat-generated callees may
//     clobber r12-r15 as scratch, so a value carried over a call
//     would be destroyed);
//   * it is hot: at least 3 accesses inside a backward-jump loop
//     interval.
// Stats: AFLAT_IR_STATS=1 prints per-function promotions to stderr.
// ---------------------------------------------------------------------------

bool irEnabledFlag = false;

struct IRStats {
  long functions = 0;
  long promoted = 0;
  long skipped = 0;
};
IRStats irStats;
long irStatsPrintedTotal = -1;

bool irStatsRequested() {
  static const bool requested = std::getenv("AFLAT_IR_STATS") != nullptr;
  return requested;
}

void printIRStatsDelta() {
  if (!irStatsRequested())
    return;
  const long total = irStats.functions + irStats.promoted + irStats.skipped;
  if (total == irStatsPrintedTotal)
    return;
  irStatsPrintedTotal = total;
  std::fprintf(stderr, "[ir-stats] functions=%ld promoted=%ld skipped=%ld\n",
               irStats.functions, irStats.promoted, irStats.skipped);
}

long irSizeBytes(asmc::Size s) {
  switch (s) {
  case asmc::Byte:
    return 1;
  case asmc::Word:
    return 2;
  case asmc::DWord:
    return 4;
  default:
    return 8;
  }
}

// Access of one instruction to one frame-slot operand string.
// 0 = none, 1 = use, 2 = def, 3 = use+def, -1 = disqualifying access
// (partial width, float, address-of, or a shape this pass must not
// rewrite). sizeOut receives the access width in bytes when known.
int irSlotAccess(asmc::Instruction *inst, const std::string &S,
                 long &sizeOut) {
  sizeOut = 8;
  if (auto *p = dynamic_cast<asmc::Mov *>(inst)) {
    if (p->from != S && p->to != S)
      return 0;
    if (p->op == asmc::Float)
      return -1;
    sizeOut = irSizeBytes(p->size);
    if (sizeOut != 8)
      return -1;
    return (p->from == S ? 1 : 0) | (p->to == S ? 2 : 0);
  }
  if (auto *p = dynamic_cast<asmc::Movq *>(inst)) {
    if (p->from != S && p->to != S)
      return 0;
    return (p->from == S ? 1 : 0) | (p->to == S ? 2 : 0);
  }
  if (auto *p = dynamic_cast<asmc::Cmp *>(inst)) {
    if (p->from != S && p->to != S)
      return 0;
    if (p->op == asmc::Float)
      return -1;
    sizeOut = irSizeBytes(p->size);
    if (sizeOut != 8)
      return -1;
    return 1;
  }
  if (auto *p = dynamic_cast<asmc::Push *>(inst)) {
    if (p->op != S)
      return 0;
    return 1;
  }
  if (auto *p = dynamic_cast<asmc::Pop *>(inst)) {
    if (p->op != S)
      return 0;
    return 2;
  }
  if (auto *p = dynamic_cast<asmc::Cmov *>(inst)) {
    if (p->from == S || p->to == S)
      return -1; // not covered by operandFields: refuse to model it
    return 0;
  }
  if (auto *p = dynamic_cast<asmc::ArithInst *>(inst)) {
    if (p->op1 != S && p->op2 != S)
      return 0;
    if (p->opType == asmc::Float)
      return -1;
    sizeOut = irSizeBytes(p->size);
    if (sizeOut != 8)
      return -1;
    if (dynamic_cast<asmc::Div *>(inst) != nullptr)
      return p->op2 == S ? 1 : -1; // divisor is read-only; op1 unmodelled
    return (p->op1 == S ? 1 : 0) | (p->op2 == S ? 3 : 0);
  }
  // Movl, Movzbl, Movdqu, Lea, Setcc, Subq and anything else with the
  // slot among its operand fields is a partial/address/shape access.
  for (const std::string *f : operandFields(inst))
    if (*f == S)
      return -1;
  return 0;
}

std::size_t irCountOccurrences(const std::string &hay,
                               const std::string &needle) {
  std::size_t count = 0, pos = 0;
  while ((pos = hay.find(needle, pos)) != std::string::npos) {
    ++count;
    pos += needle.size();
  }
  return count;
}

bool irNameIsAsyncish(const std::string &name) {
  std::string low;
  for (char c : name)
    low.push_back(
        static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  for (const char *bad : {"async", "task", "frame", "suspend", "yield",
                          "coroutine", "future"})
    if (low.find(bad) != std::string::npos)
      return true;
  return false;
}

void runIRPassOnSegment(std::vector<asmc::Instruction *> &insts,
                        const FuncSeg &seg, const ModuleInfo &info) {
  if (!seg.prologueOk)
    return;
  if (segmentHasInteriorRoots(info, seg) || entryLabelTargeted(insts, seg))
    return;
  if (info.addrTaken.count(seg.name))
    return;
  if (irNameIsAsyncish(seg.name))
    return;
  const std::size_t begin = seg.prologueEnd, end = seg.segEnd;
  if (begin >= end)
    return;

  // Whole-function disqualifiers.
  for (std::size_t k = begin; k < end; ++k) {
    if (dynamic_cast<asmc::SysCall *>(insts[k]) != nullptr)
      return;
    if (auto *call = dynamic_cast<asmc::Call *>(insts[k]))
      if (irNameIsAsyncish(call->function))
        return;
  }

  SegCFG cfg;
  if (!buildSegCFG(insts, seg, cfg))
    return;

  // Discover referenced frame offsets and their access shapes.
  std::map<long, std::string> slotStr; // offset -> operand string
  for (std::size_t k = begin; k < end; ++k) {
    for (const std::string *f : operandFields(insts[k])) {
      long off = 0;
      if (parseFrameOperand(*f, off))
        slotStr[off] = *f;
    }
    if (auto *cm = dynamic_cast<asmc::Cmov *>(insts[k])) {
      long off = 0;
      if (parseFrameOperand(cm->from, off))
        slotStr[off] = cm->from;
      if (parseFrameOperand(cm->to, off))
        slotStr[off] = cm->to;
    }
  }
  if (slotStr.empty())
    return;

  struct SlotInfo {
    long off = 0;
    std::string str;
    long rangeBytes = 8;
    bool bad = false;
    bool hasUse = false, hasDef = false;
    long loopScore = 0;
    // per-instruction access codes, lazily filled for candidates
    std::vector<int> access;
  };
  std::map<long, SlotInfo> slots;
  for (const auto &kv : slotStr) {
    SlotInfo si;
    si.off = kv.first;
    si.str = kv.second;
    slots[kv.first] = si;
  }

  // Backward-jump loop intervals [labelIdx, jumpIdx] for hotness.
  std::unordered_map<std::string, std::size_t> labelAt;
  for (std::size_t k = seg.labelIdx; k < end; ++k)
    if (auto *label = dynamic_cast<asmc::Label *>(insts[k]))
      labelAt[label->label] = k;
  std::vector<std::pair<std::size_t, std::size_t>> loops;
  for (std::size_t k = begin; k < end; ++k) {
    std::string *t = anyJumpTarget(insts[k]);
    if (t == nullptr)
      continue;
    const auto it = labelAt.find(*t);
    if (it != labelAt.end() && it->second < k && it->second >= begin)
      loops.emplace_back(it->second, k);
  }
  if (loops.empty())
    return;
  auto inLoop = [&](std::size_t idx) {
    for (const auto &lp : loops)
      if (idx >= lp.first && idx <= lp.second)
        return true;
    return false;
  };

  // Classify every access of every slot; account occurrences.
  for (auto &kv : slots) {
    SlotInfo &si = kv.second;
    si.access.assign(end, 0);
    std::size_t fieldOcc = 0, textOcc = 0;
    for (std::size_t k = begin; k < end; ++k) {
      long sz = 8;
      const int acc = irSlotAccess(insts[k], si.str, sz);
      si.access[k] = acc;
      if (acc == -1)
        si.bad = true;
      if (acc > 0) {
        si.rangeBytes = std::max(si.rangeBytes, sz);
        if (acc & 1)
          si.hasUse = true;
        if (acc & 2)
          si.hasDef = true;
        if (inLoop(k))
          si.loopScore += (acc == 3 ? 2 : 1);
      }
      for (const std::string *f : operandFields(insts[k]))
        if (*f == si.str)
          ++fieldOcc;
      textOcc += irCountOccurrences(insts[k]->toString(), si.str);
    }
    if (fieldOcc != textOcc)
      si.bad = true; // an unmodelled shape touches this slot
    if (!si.hasUse || !si.hasDef)
      si.bad = true;
    if (si.loopScore < 3)
      si.bad = true;
  }

  // Byte-range overlap: candidate ranges must not intersect any other
  // referenced slot's range.
  for (auto &kv : slots) {
    SlotInfo &si = kv.second;
    if (si.bad)
      continue;
    const long lo = si.off - si.rangeBytes + 1, hi = si.off;
    for (const auto &other : slots) {
      if (other.first == kv.first)
        continue;
      const SlotInfo &o = other.second;
      const long olo = o.off - o.rangeBytes + 1, ohi = o.off;
      if (lo <= ohi && olo <= hi) {
        si.bad = true;
        break;
      }
    }
  }

  // Liveness over the segment CFG for the surviving candidates.
  std::vector<long> candOffs;
  for (const auto &kv : slots)
    if (!kv.second.bad)
      candOffs.push_back(kv.first);
  if (candOffs.empty())
    return;
  const int nc = static_cast<int>(candOffs.size());
  std::unordered_map<long, int> candIdx;
  for (int i = 0; i < nc; ++i)
    candIdx[candOffs[i]] = i;
  const int nb = static_cast<int>(cfg.blocks.size());
  std::vector<std::vector<char>> blkUse(nb, std::vector<char>(nc, 0)),
      blkDef(nb, std::vector<char>(nc, 0)), liveIn(nb, std::vector<char>(nc, 0)),
      liveOut(nb, std::vector<char>(nc, 0));
  for (int b = 0; b < nb; ++b) {
    for (std::size_t k = cfg.blocks[b].start; k < cfg.blocks[b].end; ++k) {
      if (k < begin)
        continue;
      for (int c = 0; c < nc; ++c) {
        const int acc = slots[candOffs[c]].access[k];
        if (acc <= 0)
          continue;
        if ((acc & 1) && !blkDef[b][c])
          blkUse[b][c] = 1;
        if (acc & 2)
          blkDef[b][c] = 1;
      }
    }
  }
  for (bool changed = true; changed;) {
    changed = false;
    for (int b = nb - 1; b >= 0; --b) {
      std::vector<char> newOut(nc, 0);
      for (int s : cfg.blocks[b].succ)
        for (int c = 0; c < nc; ++c)
          if (liveIn[s][c])
            newOut[c] = 1;
      std::vector<char> newIn = blkUse[b];
      for (int c = 0; c < nc; ++c)
        if (newOut[c] && !blkDef[b][c])
          newIn[c] = 1;
      if (newOut != liveOut[b] || newIn != liveIn[b]) {
        liveOut[b] = newOut;
        liveIn[b] = newIn;
        changed = true;
      }
    }
  }
  // Per-instruction live-before, for the entry and Call checks.
  std::vector<std::vector<char>> liveBefore(end, std::vector<char>(nc, 0));
  std::vector<int> blockOf(end, -1);
  for (int b = 0; b < nb; ++b)
    for (std::size_t k = cfg.blocks[b].start; k < cfg.blocks[b].end; ++k)
      blockOf[k] = b;
  for (int b = 0; b < nb; ++b) {
    std::vector<char> cur = liveOut[b];
    for (std::size_t kk = cfg.blocks[b].end; kk > cfg.blocks[b].start; --kk) {
      const std::size_t k = kk - 1;
      liveBefore[k] = cur;
      if (k < begin)
        continue;
      for (int c = 0; c < nc; ++c) {
        const int acc = slots[candOffs[c]].access[k];
        if (acc <= 0)
          continue;
        if (acc & 2)
          cur[c] = 0;
        if (acc & 1)
          cur[c] = 1;
      }
    }
  }
  std::vector<long> eligible;
  for (int c = 0; c < nc; ++c) {
    const long off = candOffs[c];
    if (liveBefore[begin][c])
      continue; // used before any dominating definition
    bool acrossCall = false;
    for (std::size_t k = begin; k < end && !acrossCall; ++k)
      if (dynamic_cast<asmc::Call *>(insts[k]) != nullptr && liveBefore[k][c])
        acrossCall = true;
    if (acrossCall)
      continue;
    eligible.push_back(off);
  }
  if (eligible.empty())
    return;

  // Register pool: callee-saved registers this function never
  // references in any width anywhere in its body.
  static const std::vector<std::pair<std::string, std::vector<std::string>>>
      pool = {{"%r12", {"%r12", "%r12d", "%r12w", "%r12b"}},
              {"%r13", {"%r13", "%r13d", "%r13w", "%r13b"}},
              {"%r14", {"%r14", "%r14d", "%r14w", "%r14b"}},
              {"%r15", {"%r15", "%r15d", "%r15w", "%r15b"}},
              {"%rbx", {"%rbx", "%ebx", "%bx", "%bl"}}};
  std::vector<std::string> freeRegs;
  for (const auto &entry : pool) {
    bool used = false;
    for (std::size_t k = begin; k < end && !used; ++k) {
      for (const std::string *f : operandFields(insts[k])) {
        for (const std::string &variant : entry.second)
          if (f->find(variant) != std::string::npos) {
            used = true;
            break;
          }
        if (used)
          break;
      }
    }
    if (!used)
      freeRegs.push_back(entry.first);
  }
  if (freeRegs.empty())
    return;

  // Priority linear scan: hottest loop-carried slots first; v1
  // intervals are whole-function (a promoted vreg holds its register
  // from prologue to epilogue), so allocation is a direct assignment
  // of the top-k candidates to the free callee-saved registers.
  std::sort(eligible.begin(), eligible.end(), [&](long a, long b) {
    return slots[a].loopScore > slots[b].loopScore;
  });
  const std::size_t kPromote =
      std::min(eligible.size(), freeRegs.size());
  if (kPromote == 0)
    return;
  std::map<long, std::string> assignment; // offset -> register
  for (std::size_t i = 0; i < kPromote; ++i)
    assignment[eligible[i]] = freeRegs[i];

  // Frame extension for save/restore of the promoted registers.
  long maxRef = seg.maxFrameRef;
  for (const auto &kv : slots)
    maxRef = std::max(maxRef, kv.first);
  long startMag = (maxRef + 8 + 7) / 8 * 8;
  std::map<std::string, std::string> saveSlot; // register -> operand
  long lastMag = startMag;
  int slotNo = 0;
  for (const auto &kv : assignment) {
    const long mag = startMag + 8L * slotNo++;
    lastMag = mag;
    saveSlot[kv.second] = "-" + std::to_string(mag) + "(%rbp)";
  }
  long delta = lastMag - 8 - seg.subq;
  if (delta < 0)
    delta = 0;
  const long newSubq = seg.subq + ((delta + 15) / 16) * 16;
  if (auto *subq = dynamic_cast<asmc::Subq *>(insts[seg.subqIdx]))
    subq->op1 = "$" + std::to_string(newSubq);

  auto makeMov = [](const std::string &from, const std::string &to) {
    auto *mov = new asmc::Mov;
    mov->from = from;
    mov->to = to;
    mov->size = asmc::QWord;
    mov->op = asmc::Hard;
    return mov;
  };

  // Rewrite operands in place, then splice saves/restores in.
  for (std::size_t k = begin; k < end; ++k) {
    for (std::string *f : operandFieldsMut(insts[k])) {
      long off = 0;
      if (parseFrameOperand(*f, off)) {
        const auto it = assignment.find(off);
        if (it != assignment.end())
          *f = it->second;
      }
    }
  }
  std::vector<asmc::Instruction *> repl;
  for (std::size_t k = seg.labelIdx; k < seg.prologueEnd; ++k)
    repl.push_back(insts[k]);
  for (const auto &kv : assignment)
    repl.push_back(makeMov(kv.second, saveSlot[kv.second]));
  for (std::size_t k = begin; k < end; ++k) {
    if (dynamic_cast<asmc::Return *>(insts[k]) != nullptr ||
        dynamic_cast<asmc::TailJmp *>(insts[k]) != nullptr)
      for (const auto &kv : assignment)
        repl.push_back(makeMov(saveSlot[kv.second], kv.second));
    repl.push_back(insts[k]);
  }
  spliceRange(insts, seg.labelIdx, end, std::move(repl));

  irStats.functions += 1;
  irStats.promoted += static_cast<long>(assignment.size());
  if (irStatsRequested()) {
    std::string detail;
    for (const auto &kv : assignment) {
      detail += " -" + std::to_string(kv.first) + "(%rbp)->" + kv.second;
    }
    std::fprintf(stderr, "[ir] %s:%s\n", seg.name.c_str(), detail.c_str());
  }
}

void runIRPasses(std::vector<asmc::Instruction *> &insts) {
  const ModuleInfo info = analyzeModule(insts);
  const long before = irStats.promoted;
  forEachSegmentFresh(insts, [&](const FuncSeg &seg) {
    runIRPassOnSegment(insts, seg, info);
  });
  if (irStats.promoted == before)
    irStats.skipped += 1;
  printIRStatsDelta();
}

} // namespace

void asmc::setFuncEnabled(bool enabled) { funcEnabledFlag = enabled; }

bool asmc::funcEnabled() { return funcEnabledFlag; }

void asmc::setIREnabled(bool enabled) { irEnabledFlag = enabled; }

bool asmc::irEnabled() { return irEnabledFlag; }

void asmc::File::optimize() {
  // The list is stored in reverse emission order (build() inverts it
  // before writing); drain it, restore emission order, transform, and
  // store it back under the same convention.
  std::vector<asmc::Instruction *> insts;
  while (this->text.head != nullptr)
    insts.push_back(this->text.pop());
  std::reverse(insts.begin(), insts.end());

  auto keepAll = [&insts](std::vector<asmc::Instruction *> kept) {
    insts = std::move(kept);
  };

  // Asm-level inlining (frame merging) runs before the peephole rules
  // so the peephole set re-runs over every merged body.
  if (peepholeEnabledFlag && inlineEnabledFlag)
    runInlinePasses(insts);

  // Function-level passes (slice 3: dead blocks, copy propagation,
  // tail calls, branch-to-cmov, loop-invariant motion) run on the
  // inlined bodies; the peephole rules below then clean up whatever
  // the rewrites expose. Layered on the peephole flag like the
  // inliner: --no-opt-asm turns the whole asm optimizer off.
  if (peepholeEnabledFlag && funcEnabledFlag)
    runFuncPasses(insts);

  // Function-local IR pass: liveness + register allocation over the
  // final function bodies. It must run AFTER the function-level
  // passes: copy propagation is known to synthesize new frame-slot
  // loads as substitutes, and the cmov pass creates new slot
  // operands — either, applied to a slot this pass has promoted,
  // would read/write the stale memory copy while the live value
  // sits in the register. The peephole rules that run after this
  // pass only delete instructions or rewrite register operands;
  // none synthesizes a frame-slot reference.
  if (irEnabledFlag)
    runIRPasses(insts);

  // Pass 1: nops and self-moves (the pre-existing rules).
  {
    std::vector<asmc::Instruction *> kept;
    for (auto *inst : insts) {
      if (dynamic_cast<asmc::nop *>(inst) != nullptr || isSelfMov(inst))
        delete inst;
      else
        kept.push_back(inst);
    }
    keepAll(std::move(kept));
  }

  if (peepholeEnabledFlag) {
    // Pass 2: instructions after an unconditional transfer (Return or
    // Jmp) up to the next label are unreachable.
    {
      std::vector<asmc::Instruction *> kept;
      bool dead = false;
      for (auto *inst : insts) {
        if (dead && dynamic_cast<asmc::Label *>(inst) == nullptr) {
          delete inst;
          continue;
        }
        dead = false;
        kept.push_back(inst);
        if (dynamic_cast<asmc::Return *>(inst) != nullptr ||
            dynamic_cast<asmc::Jmp *>(inst) != nullptr)
          dead = true;
      }
      keepAll(std::move(kept));
    }

    // Pass 3: jump threading. A jump (conditional or not) whose target
    // label's block begins with an unconditional jump is retargeted to
    // that jump's target. Control reaching the label always continued
    // to the final target, so this preserves semantics; the chain walk
    // is cycle-guarded.
    {
      std::unordered_map<std::string, std::size_t> labelAt;
      for (std::size_t i = 0; i < insts.size(); ++i)
        if (auto *label = dynamic_cast<asmc::Label *>(insts[i]))
          labelAt[label->label] = i;
      auto jumpTargetOf = [](asmc::Instruction *inst) -> std::string * {
        if (auto *j = dynamic_cast<asmc::Jmp *>(inst))
          return &j->to;
        if (auto *j = dynamic_cast<asmc::Je *>(inst))
          return &j->to;
        if (auto *j = dynamic_cast<asmc::Jne *>(inst))
          return &j->to;
        if (auto *j = dynamic_cast<asmc::Jl *>(inst))
          return &j->to;
        if (auto *j = dynamic_cast<asmc::Jle *>(inst))
          return &j->to;
        if (auto *j = dynamic_cast<asmc::Jg *>(inst))
          return &j->to;
        if (auto *j = dynamic_cast<asmc::Jge *>(inst))
          return &j->to;
        return nullptr;
      };
      for (auto *inst : insts) {
        std::string *target = jumpTargetOf(inst);
        if (target == nullptr)
          continue;
        std::string current = *target;
        std::set<std::string> visited{current};
        for (int hop = 0; hop < 16; ++hop) {
          const auto it = labelAt.find(current);
          if (it == labelAt.end())
            break;
          std::size_t k = it->second + 1;
          while (k < insts.size() &&
                 dynamic_cast<asmc::CoveragePoint *>(insts[k]) != nullptr)
            ++k;
          if (k >= insts.size())
            break;
          auto *jmp = dynamic_cast<asmc::Jmp *>(insts[k]);
          if (jmp == nullptr || visited.count(jmp->to))
            break;
          visited.insert(jmp->to);
          current = jmp->to;
        }
        if (current != *target)
          *target = current;
      }
    }

    // Pass 4: a jump to the immediately following label is a fallthrough.
    {
      std::vector<asmc::Instruction *> kept;
      for (std::size_t i = 0; i < insts.size(); ++i) {
        if (auto *jmp = dynamic_cast<asmc::Jmp *>(insts[i]);
            jmp != nullptr && i + 1 < insts.size()) {
          if (auto *label = dynamic_cast<asmc::Label *>(insts[i + 1]);
              label != nullptr && label->label == jmp->to) {
            delete jmp;
            continue;
          }
        }
        kept.push_back(insts[i]);
      }
      keepAll(std::move(kept));
    }

    // Pass 5: an adjacent push/pop of the same register cancels out.
    {
      std::vector<asmc::Instruction *> kept;
      for (std::size_t i = 0; i < insts.size(); ++i) {
        if (i + 1 < insts.size()) {
          auto *push = dynamic_cast<asmc::Push *>(insts[i]);
          auto *pop = dynamic_cast<asmc::Pop *>(insts[i + 1]);
          if (push != nullptr && pop != nullptr && push->op == pop->op) {
            delete push;
            delete pop;
            ++i;
            continue;
          }
        }
        kept.push_back(insts[i]);
      }
      keepAll(std::move(kept));
    }

    // Pass 5b: adjacent constant folding. A mov of an immediate into
    // register D immediately followed by an arithmetic instruction
    // with an immediate source and destination D collapses into one
    // mov of the computed constant. Only when the result fits the
    // signed-32 immediate range, the widths match, and the next
    // instruction cannot read the flags the arithmetic would have set
    // (a mov leaves flags untouched).
    {
      auto parseImmediate = [](const std::string &text,
                               long long &value) -> bool {
        if (text.size() < 2 || text[0] != '$')
          return false;
        try {
          std::size_t used = 0;
          value = std::stoll(text.substr(1), &used);
          return used == text.size() - 1;
        } catch (...) {
          return false;
        }
      };
      std::vector<bool> drop(insts.size(), false);
      for (std::size_t i = 0; i + 1 < insts.size(); ++i) {
        if (drop[i])
          continue;
        std::string from, to;
        asmc::Size size;
        if (!movOperands(insts[i], from, to, size))
          continue;
        if (size != asmc::DWord && size != asmc::QWord)
          continue;
        long long a = 0;
        if (!parseImmediate(from, a))
          continue;
        std::string dest;
        if (!plainRegister(to, dest) || dest == "rsp" || dest == "rbp")
          continue;
        auto *arith = dynamic_cast<asmc::ArithInst *>(insts[i + 1]);
        if (arith == nullptr || arith->size != size)
          continue;
        if (dynamic_cast<asmc::Div *>(arith) != nullptr)
          continue;
        long long b = 0;
        if (!parseImmediate(arith->op1, b))
          continue;
        std::string arithDest;
        if (!plainRegister(arith->op2, arithDest) || arithDest != dest)
          continue;
        const int bits = size == asmc::DWord ? 32 : 64;
        const unsigned long long mask = bits == 64 ? ~0ULL : 0xFFFFFFFFULL;
        const unsigned long long ua = static_cast<unsigned long long>(a) & mask;
        const unsigned long long ub = static_cast<unsigned long long>(b) & mask;
        unsigned long long result = 0;
        if (dynamic_cast<asmc::Add *>(arith) != nullptr)
          result = (ua + ub) & mask;
        else if (dynamic_cast<asmc::Sub *>(arith) != nullptr)
          result = (ua - ub) & mask;
        else if (dynamic_cast<asmc::And *>(arith) != nullptr)
          result = ua & ub;
        else if (dynamic_cast<asmc::Or *>(arith) != nullptr)
          result = ua | ub;
        else if (dynamic_cast<asmc::Xor *>(arith) != nullptr)
          result = ua ^ ub;
        else if (dynamic_cast<asmc::Mul *>(arith) != nullptr)
          result = (ua * ub) & mask;
        else
          continue;
        long long signedResult;
        if (bits == 32)
          signedResult = static_cast<long long>(
              static_cast<int>(static_cast<unsigned int>(result)));
        else
          signedResult = static_cast<long long>(result);
        if (signedResult < -2147483648LL || signedResult > 2147483647LL)
          continue;
        // The instruction after the pair must not read flags before
        // something else sets them.
        bool flagSafe = false;
        if (i + 2 >= insts.size()) {
          flagSafe = true;
        } else {
          asmc::Instruction *next = insts[i + 2];
          if (dynamic_cast<asmc::CoveragePoint *>(next) != nullptr) {
            flagSafe = false; // be conservative around coverage points
          } else if (dynamic_cast<asmc::Sete *>(next) != nullptr ||
                     dynamic_cast<asmc::Setne *>(next) != nullptr ||
                     dynamic_cast<asmc::Setl *>(next) != nullptr ||
                     dynamic_cast<asmc::Setle *>(next) != nullptr ||
                     dynamic_cast<asmc::Setg *>(next) != nullptr ||
                     dynamic_cast<asmc::Setge *>(next) != nullptr ||
                     dynamic_cast<asmc::Setb *>(next) != nullptr ||
                     dynamic_cast<asmc::Setbe *>(next) != nullptr ||
                     dynamic_cast<asmc::Seta *>(next) != nullptr ||
                     dynamic_cast<asmc::Setae *>(next) != nullptr ||
                     dynamic_cast<asmc::Je *>(next) != nullptr ||
                     dynamic_cast<asmc::Jne *>(next) != nullptr ||
                     dynamic_cast<asmc::Jl *>(next) != nullptr ||
                     dynamic_cast<asmc::Jle *>(next) != nullptr ||
                     dynamic_cast<asmc::Jg *>(next) != nullptr ||
                     dynamic_cast<asmc::Jge *>(next) != nullptr ||
                     dynamic_cast<asmc::Label *>(next) != nullptr) {
            flagSafe = false;
          } else {
            flagSafe = true;
          }
        }
        if (!flagSafe)
          continue;
        setMovFrom(insts[i], "$" + std::to_string(signedResult));
        drop[i + 1] = true;
        ++i; // the arithmetic is consumed
      }
      std::vector<asmc::Instruction *> kept;
      for (std::size_t i = 0; i < insts.size(); ++i) {
        if (drop[i])
          delete insts[i];
        else
          kept.push_back(insts[i]);
      }
      keepAll(std::move(kept));
    }

    // Pass 6: dead register writes. A mov of an immediate or a register
    // into register D is dead when the next touch of D inside the same
    // basic block overwrites it without reading it. Mov does not set
    // flags, so removing it cannot affect a later compare. %rsp/%rbp
    // are never candidates: the frame is sacred.
    {
      std::vector<Effects> fx;
      fx.reserve(insts.size());
      for (auto *inst : insts)
        fx.push_back(effectsOf(inst));
      std::vector<bool> drop(insts.size(), false);
      for (std::size_t i = 0; i < insts.size(); ++i) {
        if (!isMovFamily(insts[i]) &&
            dynamic_cast<asmc::Movzbl *>(insts[i]) == nullptr)
          continue;
        std::string from, to;
        asmc::Size size;
        if (!movOperands(insts[i], from, to, size) &&
            dynamic_cast<asmc::Movzbl *>(insts[i]) == nullptr)
          continue;
        if (dynamic_cast<asmc::Movzbl *>(insts[i]) != nullptr) {
          auto *mz = dynamic_cast<asmc::Movzbl *>(insts[i]);
          from = mz->from;
          to = mz->to;
        }
        std::string dest;
        if (!plainRegister(to, dest) || dest == "rsp" || dest == "rbp")
          continue;
        // Only register/immediate sources: no memory load is removed.
        if (from.empty() || (from[0] != '$' && from[0] != '%'))
          continue;
        if (from.find('(') != std::string::npos)
          continue;
        for (std::size_t j = i + 1; j < insts.size(); ++j) {
          if (fx[j].transparent)
            continue;
          if (fx[j].barrier)
            break;
          if (fx[j].reads.count(dest))
            break;
          if (fx[j].writes.count(dest)) {
            drop[i] = true;
            break;
          }
        }
      }
      std::vector<asmc::Instruction *> kept;
      for (std::size_t i = 0; i < insts.size(); ++i) {
        if (drop[i])
          delete insts[i];
        else
          kept.push_back(insts[i]);
      }
      keepAll(std::move(kept));
    }

    // Pass 7: store-to-load forwarding for an adjacent pair
    // (mov R -> M; mov M -> R2 becomes mov R -> R2), then drop any
    // self-move that creates.
    {
      for (std::size_t i = 0; i + 1 < insts.size(); ++i) {
        std::string from1, to1, from2, to2;
        asmc::Size size1, size2;
        if (!movOperands(insts[i], from1, to1, size1) ||
            !movOperands(insts[i + 1], from2, to2, size2))
          continue;
        if (size1 != size2 || from2 != to1)
          continue;
        if (to1.find('(') == std::string::npos)
          continue; // first dest must be memory, second source the same
        std::string srcCanon, dstCanon;
        if (!plainRegister(from1, srcCanon) || !plainRegister(to2, dstCanon))
          continue;
        // Register classes must match. A float spill is stored with an
        // integer mov of the bits (movl %edi, M) and loaded with an SSE
        // mov (movss M, %xmm0): same size, same address, different
        // instruction family. Forwarding across the boundary would keep
        // the load's opcode and substitute a GPR source (movss %edi,
        // %xmm0) — invalid and wrong. Only forward GPR->GPR or XMM->XMM.
        auto regClass = [](const std::string &r) {
          return (r.rfind("xmm", 0) == 0 || r.rfind("ymm", 0) == 0 ||
                  r.rfind("zmm", 0) == 0)
                     ? 'x'
                     : 'g';
        };
        if (regClass(srcCanon) != regClass(dstCanon))
          continue;
        setMovFrom(insts[i + 1], from1);
      }
      std::vector<asmc::Instruction *> kept;
      for (auto *inst : insts) {
        if (isSelfMov(inst))
          delete inst;
        else
          kept.push_back(inst);
      }
      keepAll(std::move(kept));
    }
  }

  links::LinkedList<asmc::Instruction *> optimized;
  for (auto it = insts.rbegin(); it != insts.rend(); ++it)
    optimized.append(*it);
  this->text = std::move(optimized);
}

asmc::File::File() {
  this->hasLambda = false;
  this->lambdas = nullptr;
  this->linker = links::LinkedList<asmc::Instruction *>();
  this->text = links::LinkedList<asmc::Instruction *>();
  this->bss = links::LinkedList<asmc::Instruction *>();
};

asmc::File::File(File &&other) noexcept
    : text(std::move(other.text)), bss(std::move(other.bss)),
      data(std::move(other.data)), linker(std::move(other.linker)),
      hasLambda(other.hasLambda), lambdas(other.lambdas) {
  other.hasLambda = false;
  other.lambdas = nullptr;
}

asmc::File &asmc::File::operator=(File &&other) noexcept {
  if (this != &other) {
    this->text = std::move(other.text);
    this->bss = std::move(other.bss);
    this->data = std::move(other.data);
    this->linker = std::move(other.linker);
    this->hasLambda = other.hasLambda;
    this->lambdas = other.lambdas;
    other.hasLambda = false;
    other.lambdas = nullptr;
  }
  return *this;
}

asmc::Register::Register(std::string _qWord, std::string _dWord,
                         std::string _word, std::string _byte) {
  this->qWord = '%' + _qWord;
  this->dWord = '%' + _dWord;
  this->word = '%' + _word;
  this->byte = '%' + _byte;
}

std::string asmc::Register::get(asmc::Size wants) {
  switch (wants) {
  case asmc::QWord:
    return this->qWord;
    break;
  case asmc::DWord:
    return this->dWord;
    break;
  case asmc::Word:
    return this->word;
    break;
  case asmc::Byte:
    return this->byte;
    break;
  default:
    throw err::Exception("Unknown register size");
  };
}
