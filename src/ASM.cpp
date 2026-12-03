#include "ASM.hpp"

#include <algorithm>
#include <cstdint>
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

void asmc::File::optimize() {
  links::LinkedList<asmc::Instruction *> optimized;
  while (this->text.head != nullptr) {
    auto inst = this->text.pop();
    bool skip = false;
    if (dynamic_cast<asmc::nop *>(inst) != nullptr) {
      skip = true;
    } else if (auto mov = dynamic_cast<asmc::Mov *>(inst); mov != nullptr) {
      if (mov->from == mov->to)
        skip = true;
    }
    if (skip) {
      delete inst;
    } else {
      optimized.append(inst);
    }
  }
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
