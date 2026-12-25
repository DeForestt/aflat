#include "Parser/AST/Statements/Declare.hpp"

#include <algorithm>
#include <boost/uuid/random_generator.hpp>
#include <boost/uuid/uuid.hpp>
#include <boost/uuid/uuid_io.hpp>

#include "CodeGenerator/CodeGenerator.hpp"
#include "CodeGenerator/Expr.hpp"
#include "CodeGenerator/Scope/ScopeManager.hpp"
#include "CodeGenerator/Utils.hpp"

namespace ast {
gen::GenerationResult const Declare::generate(gen::CodeGenerator &generator) {
  asmc::File file;
  links::LinkedList<gen::Symbol> *Table;

  if (this->requestType != "") {
    asmc::File dumby;
    auto resolved =
        generator.resolveSymbol(this->requestType, this->modList, dumby,
                                links::LinkedList<ast::Expr *>());
    if (std::get<2>(resolved)) {
      this->type = std::get<1>(resolved).type;
    } else if (this->requestType == "state") {
      gen::Class *cl = new gen::Class();
      auto inScope = gen::scope::ScopeManager::getInstance()->getScope(false);
      cl->Ident = boost::uuids::to_string(boost::uuids::random_generator()());
      int byteMod = 0;
      for (auto sym : inScope) {
        auto newSym = sym;
        byteMod += gen::utils::sizeToInt(sym.type.size);
        newSym.byteMod = byteMod;
        cl->SymbolTable.push(newSym);
        cl->publicSymbols.push(newSym);
      }

      cl->instanceSize = std::max(1, byteMod);
      cl->layoutFinalized = true;

      generator.typeList().push(cl);
      this->type = ast::Type(cl->Ident, asmc::QWord);
    } else {
      generator.alert("The symbol " + this->requestType +
                      " is not defined in the current scope so its type cannot "
                      "be resolved");
    }
  }

  int offset = gen::utils::sizeToInt(this->type.size);

  // The recorded name may be bare while the class is registered under
  // its qualified identity; keep getType's result for the lookups
  // below instead of re-looking-up by the recorded name.
  gen::Type **resolvedEntry = nullptr;
  if (parse::PRIMITIVE_TYPES.find(this->type.typeName) ==
          parse::PRIMITIVE_TYPES.end() &&
      this->type.typeName != "any" && this->type.typeName != "let" &&
      !gen::utils::isEncodedFunctionPointerTypeName(this->type.typeName)) {
    resolvedEntry = generator.getType(this->type.typeName, file);
  }

  if (this->local) {
    auto typeEntry = resolvedEntry != nullptr
                         ? resolvedEntry
                         : generator.typeList()[this->type.typeName];
    auto nested =
        typeEntry == nullptr ? nullptr : dynamic_cast<gen::Class *>(*typeEntry);
    if (nested == nullptr)
      generator.alert("local fields must contain a class type");
    offset = nested->instanceSize;
    this->type.size = asmc::QWord;
  }

  if (!generator.globalScope()) {
    // if the there  is no scope use the scope manager otherwise use the
    // scope
    if (generator.scope() == nullptr || generator.inFunction()) {
      ast::Type storageType = this->type;
      bool directStackAggregate = false;
      if (auto **entry = resolvedEntry != nullptr
                             ? resolvedEntry
                             : generator.typeList()[this->type.typeName]) {
        auto *objectType = *entry;
        directStackAggregate =
            dynamic_cast<gen::Class *>(objectType) == nullptr &&
            objectType->size > 0;
        if (directStackAggregate) {
          storageType.size = asmc::Byte;
          storageType.arraySize = objectType->size;
        }
      }
      auto mod = gen::scope::ScopeManager::getInstance()->assign(
          this->ident, storageType, false, this->mut, this->readOnly);
      if (directStackAggregate) {
        auto *symbol =
            gen::scope::ScopeManager::getInstance()->get(this->ident);
        symbol->type = this->type;
        symbol->storageOrigin = gen::StorageOrigin::Stack;
        symbol->storageScope =
            gen::scope::ScopeManager::getInstance()->currentScope();
        symbol->stackObjectOffset = mod;
      }
      // A bare declaration of an owned kind (unique/shared class or
      // union -- gen::Union derives from gen::Class) leaves its
      // pointer slot holding whatever the stack had there. Assignment
      // now destroys the value a reassignment replaces, and branch
      // state for ownership is generation-ordered rather than
      // path-sensitive: the first assignment generated inside one
      // branch can observe the owned flag set by a sibling branch's
      // assignment and would destroy this slot's uninitialized
      // contents on the path where the sibling never ran. Zero the
      // slot so "no value yet" is a well-defined NULL that every
      // cleanup path already skips. (Class fields need no store:
      // instance storage is zero-initialized at construction, and
      // globals live in .bss.)
      if (!directStackAggregate && !this->local && this->type.arraySize <= 1 &&
          resolvedEntry != nullptr &&
          dynamic_cast<gen::Class *>(*resolvedEntry) != nullptr) {
        auto *zero = new asmc::Mov();
        zero->logicalLine = this->logicalLine;
        zero->size = asmc::QWord;
        zero->from = "$0";
        zero->to = "-" + std::to_string(mod) + "(%rbp)";
        file.text << zero;
      }
      auto def = new asmc::Define();
      def->logicalLine = this->logicalLine;
      def->name = this->ident;
      def->type = this->type.size;
      def->value = "-" + std::to_string(mod) + "(%rbp)";
      file.text << def;
    } else {
      // add the symbol to the class symbol table
      Table = &generator.scope()->SymbolTable;
      if (Table->search<std::string>(gen::utils::searchSymbol, this->ident) !=
          nullptr)
        generator.alert("redefined variable: " + this->ident);
      gen::Symbol Symbol;
      int alignment = std::max(1, std::min(offset, 8));
      int current = Table->head == nullptr ? 0 : Table->peek().byteMod;
      Symbol.byteMod = gen::utils::alignTo(current, alignment) + offset;
      Symbol.type = this->type;
      Symbol.symbol = this->ident;
      Symbol.mutable_ = this->mut;
      Symbol.readOnly = this->readOnly;
      Symbol.local = this->local;
      Symbol.declarationScope = 0;
      Symbol.loanProvenance = gen::LoanProvenance::Unknown;
      Table->push(Symbol);
      // if the symbol is public add it to the public symbol table
      if (this->scope == ast::Public && generator.scope() != nullptr) {
        if (auto existing =
                generator.scope()->publicSymbols.search<std::string>(
                    gen::utils::searchSymbol, this->ident)) {
          *existing = Symbol;
        } else {
          generator.scope()->publicSymbols.push(Symbol);
        }
      }
    };
  } else {
    Table = &generator.GlobalSymbolTable();
    auto var = new asmc::LinkTask();
    auto label = new asmc::Label();
    if (Table->search<std::string>(gen::utils::searchSymbol, this->ident) !=
        nullptr)
      generator.alert("redefined global variable: " + this->ident);

    label->label = this->ident;
    if (this->type.size == asmc::QWord) {
      var->command = "quad";
    };
    gen::Symbol Symbol;

    Symbol.type = this->type;
    Symbol.symbol = this->ident;
    Symbol.mutable_ = this->mut;
    Symbol.readOnly = this->readOnly;
    file.bss << label;
    file.bss << var;
    Table->push(Symbol);
  }

  if (this->type.fPointerArgs.isFPointer) {
    auto newType = new ast::Type();
    newType->typeName = this->TypeName;
    newType->size = asmc::QWord;
    newType->fPointerArgs = this->type.fPointerArgs;
    generator.TypeList().push(*newType);
  }
  return {file, std::nullopt};
}
} // namespace ast
