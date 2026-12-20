#include "ASM.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <map>
#include <set>
#include <unordered_map>
#include <cstdio>
#include <cstdlib>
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
      {"rax", "rax"}, {"eax", "rax"}, {"ax", "rax"}, {"al", "rax"},
      {"rbx", "rbx"}, {"ebx", "rbx"}, {"bx", "rbx"}, {"bl", "rbx"},
      {"rcx", "rcx"}, {"ecx", "rcx"}, {"cx", "rcx"}, {"cl", "rcx"},
      {"rdx", "rdx"}, {"edx", "rdx"}, {"dx", "rdx"}, {"dl", "rdx"},
      {"rsi", "rsi"}, {"esi", "rsi"}, {"si", "rsi"}, {"sil", "rsi"},
      {"rdi", "rdi"}, {"edi", "rdi"}, {"di", "rdi"}, {"dil", "rdi"},
      {"rbp", "rbp"}, {"ebp", "rbp"}, {"bp", "rbp"}, {"bpl", "rbp"},
      {"rsp", "rsp"}, {"esp", "rsp"}, {"sp", "rsp"}, {"spl", "rsp"},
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
      dynamic_cast<asmc::Return *>(inst) != nullptr ||
      dynamic_cast<asmc::SysCall *>(inst) != nullptr ||
      dynamic_cast<asmc::Div *>(inst) != nullptr) {
    fx.barrier = true;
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

// Default OFF. The inliner is verified sound (full runtime suites,
// MALLOC_PERTURB_ checks, bench checksums, behavioral unit tests), but
// the compiler's ownership/lifecycle regression tests assert on the
// emitted `call` instructions for del/endScope and other small leaf
// calls; inlining splices those calls away and 5 of those test cases
// fail on the missing call text. Until those tests assert behavior
// instead of codegen shape, inlining stays opt-in via --opt-inline.
bool inlineEnabledFlag = false;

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
  std::fprintf(stderr, "[inline-stats] cumulative inlined sites: %ld\n",
               total);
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
  if (auto *j = dynamic_cast<asmc::Jmp *>(inst)) return &j->to;
  if (auto *j = dynamic_cast<asmc::Je *>(inst)) return &j->to;
  if (auto *j = dynamic_cast<asmc::Jne *>(inst)) return &j->to;
  if (auto *j = dynamic_cast<asmc::Jl *>(inst)) return &j->to;
  if (auto *j = dynamic_cast<asmc::Jle *>(inst)) return &j->to;
  if (auto *j = dynamic_cast<asmc::Jg *>(inst)) return &j->to;
  if (auto *j = dynamic_cast<asmc::Jge *>(inst)) return &j->to;
  return nullptr;
}

// Deep copy for the instruction types the inliner may move. Returns
// nullptr for anything else; a callee containing one is ineligible.
asmc::Instruction *cloneForInline(asmc::Instruction *inst) {
  if (auto *p = dynamic_cast<asmc::Mov *>(inst)) return new asmc::Mov(*p);
  if (auto *p = dynamic_cast<asmc::Movl *>(inst)) return new asmc::Movl(*p);
  if (auto *p = dynamic_cast<asmc::Movq *>(inst)) return new asmc::Movq(*p);
  if (auto *p = dynamic_cast<asmc::Movzbl *>(inst))
    return new asmc::Movzbl(*p);
  if (auto *p = dynamic_cast<asmc::Movdqu *>(inst))
    return new asmc::Movdqu(*p);
  if (auto *p = dynamic_cast<asmc::Lea *>(inst)) return new asmc::Lea(*p);
  if (auto *p = dynamic_cast<asmc::Cmp *>(inst)) return new asmc::Cmp(*p);
  if (auto *p = dynamic_cast<asmc::Jmp *>(inst)) return new asmc::Jmp(*p);
  if (auto *p = dynamic_cast<asmc::Je *>(inst)) return new asmc::Je(*p);
  if (auto *p = dynamic_cast<asmc::Jne *>(inst)) return new asmc::Jne(*p);
  if (auto *p = dynamic_cast<asmc::Jl *>(inst)) return new asmc::Jl(*p);
  if (auto *p = dynamic_cast<asmc::Jle *>(inst)) return new asmc::Jle(*p);
  if (auto *p = dynamic_cast<asmc::Jg *>(inst)) return new asmc::Jg(*p);
  if (auto *p = dynamic_cast<asmc::Jge *>(inst)) return new asmc::Jge(*p);
  if (auto *p = dynamic_cast<asmc::Sete *>(inst)) return new asmc::Sete(*p);
  if (auto *p = dynamic_cast<asmc::Setne *>(inst)) return new asmc::Setne(*p);
  if (auto *p = dynamic_cast<asmc::Setl *>(inst)) return new asmc::Setl(*p);
  if (auto *p = dynamic_cast<asmc::Setle *>(inst))
    return new asmc::Setle(*p);
  if (auto *p = dynamic_cast<asmc::Setg *>(inst)) return new asmc::Setg(*p);
  if (auto *p = dynamic_cast<asmc::Setge *>(inst))
    return new asmc::Setge(*p);
  if (auto *p = dynamic_cast<asmc::Setb *>(inst)) return new asmc::Setb(*p);
  if (auto *p = dynamic_cast<asmc::Setbe *>(inst))
    return new asmc::Setbe(*p);
  if (auto *p = dynamic_cast<asmc::Seta *>(inst)) return new asmc::Seta(*p);
  if (auto *p = dynamic_cast<asmc::Setae *>(inst))
    return new asmc::Setae(*p);
  if (auto *p = dynamic_cast<asmc::Push *>(inst)) return new asmc::Push(*p);
  if (auto *p = dynamic_cast<asmc::Pop *>(inst)) return new asmc::Pop(*p);
  if (auto *p = dynamic_cast<asmc::Add *>(inst)) return new asmc::Add(*p);
  if (auto *p = dynamic_cast<asmc::Sub *>(inst)) return new asmc::Sub(*p);
  if (auto *p = dynamic_cast<asmc::Mul *>(inst)) return new asmc::Mul(*p);
  if (auto *p = dynamic_cast<asmc::Div *>(inst)) return new asmc::Div(*p);
  if (auto *p = dynamic_cast<asmc::And *>(inst)) return new asmc::And(*p);
  if (auto *p = dynamic_cast<asmc::Or *>(inst)) return new asmc::Or(*p);
  if (auto *p = dynamic_cast<asmc::Xor *>(inst)) return new asmc::Xor(*p);
  if (auto *p = dynamic_cast<asmc::Sal *>(inst)) return new asmc::Sal(*p);
  if (auto *p = dynamic_cast<asmc::Sar *>(inst)) return new asmc::Sar(*p);
  if (auto *p = dynamic_cast<asmc::Shr *>(inst)) return new asmc::Shr(*p);
  if (auto *p = dynamic_cast<asmc::Subq *>(inst)) return new asmc::Subq(*p);
  if (auto *p = dynamic_cast<asmc::Label *>(inst))
    return new asmc::Label(*p);
  if (auto *p = dynamic_cast<asmc::Return *>(inst))
    return new asmc::Return(*p);
  if (auto *p = dynamic_cast<asmc::nop *>(inst)) return new asmc::nop(*p);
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

std::vector<FuncSeg> segmentFunctions(
    const std::vector<asmc::Instruction *> &v) {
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

// --- callee analysis ----------------------------------------------------------

struct CalleeTemplate {
  std::string name;
  long subq = 0;
  std::size_t instCount = 0; // reachable non-label instructions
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

// --- one inlining sweep -------------------------------------------------------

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
    const bool callerOk = seg.prologueOk && seg.subq % 16 == 0 &&
                          seg.maxFrameRef <= seg.subq + 8;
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
        if (auto *j = dynamic_cast<asmc::Jmp *>(inst)) return &j->to;
        if (auto *j = dynamic_cast<asmc::Je *>(inst)) return &j->to;
        if (auto *j = dynamic_cast<asmc::Jne *>(inst)) return &j->to;
        if (auto *j = dynamic_cast<asmc::Jl *>(inst)) return &j->to;
        if (auto *j = dynamic_cast<asmc::Jle *>(inst)) return &j->to;
        if (auto *j = dynamic_cast<asmc::Jg *>(inst)) return &j->to;
        if (auto *j = dynamic_cast<asmc::Jge *>(inst)) return &j->to;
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
        const unsigned long long mask =
            bits == 64 ? ~0ULL : 0xFFFFFFFFULL;
        const unsigned long long ua =
            static_cast<unsigned long long>(a) & mask;
        const unsigned long long ub =
            static_cast<unsigned long long>(b) & mask;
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
        if (!isMovFamily(insts[i]) && dynamic_cast<asmc::Movzbl *>(insts[i]) == nullptr)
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
