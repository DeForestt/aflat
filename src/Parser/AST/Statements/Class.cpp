#include "Parser/AST/Statements/Class.hpp"

#include "CodeGenerator/CodeGenerator.hpp"
#include "CodeGenerator/Utils.hpp"
#include "ModuleId.hpp"
#include "Parser/AST.hpp"
#include "Parser/Parser.hpp"

namespace ast {
namespace {

bool isPrimitiveType(const std::string &typeName) {
  return parse::PRIMITIVE_TYPES.find(typeName) != parse::PRIMITIVE_TYPES.end();
}

bool isAdrType(const std::string &typeName) { return typeName == "adr"; }

bool isEnumType(gen::CodeGenerator &generator, const std::string &typeName) {
  auto **entry = generator.typeList()[typeName];
  return entry != nullptr && dynamic_cast<gen::Enum *>(*entry) != nullptr;
}

bool isConcreteGenericClassName(const std::string &typeName) {
  return typeName.find('<') != std::string::npos;
}

void accumulateClassLayout(ast::Statement *statement, int &size) {
  if (statement == nullptr)
    return;
  if (auto *sequence = dynamic_cast<ast::Sequence *>(statement)) {
    accumulateClassLayout(sequence->Statement1, size);
    accumulateClassLayout(sequence->Statement2, size);
    return;
  }

  const ast::Type *fieldType = nullptr;
  int count = 1;
  if (auto *declaration = dynamic_cast<ast::Declare *>(statement)) {
    fieldType = &declaration->type;
  } else if (auto *assignment = dynamic_cast<ast::DecAssign *>(statement)) {
    if (assignment->declare != nullptr)
      fieldType = &assignment->declare->type;
  } else if (auto *array = dynamic_cast<ast::DecArr *>(statement)) {
    fieldType = &array->type;
    count = array->count;
  } else if (auto *arrayAssignment =
                 dynamic_cast<ast::DecAssignArr *>(statement)) {
    if (arrayAssignment->declare != nullptr) {
      fieldType = &arrayAssignment->declare->type;
      count = arrayAssignment->declare->count;
    }
  }

  if (fieldType == nullptr)
    return;
  const int fieldSize = gen::utils::sizeToInt(fieldType->size);
  const int alignment = std::max(1, std::min(fieldSize, 8));
  size = gen::utils::alignTo(size, alignment) + fieldSize * count;
}

int classByteSize(const gen::Class *type) {
  if (type == nullptr || type->SymbolTable.head == nullptr)
    return 0;
  return type->SymbolTable.head->data.byteMod;
}

ast::Statement *appendStatement(ast::Statement *head, ast::Statement *tail) {
  if (head == nullptr)
    return tail;

  auto *sequence = new ast::Sequence();
  sequence->Statement1 = head;
  sequence->Statement2 = tail;
  return sequence;
}

ast::Statement *buildAutomaticDestructorBody(const gen::Class *type,
                                             int logicalLine) {
  ast::Statement *body = nullptr;

  for (const auto &field : type->SymbolTable) {
    if (isPrimitiveType(field.type.typeName) || field.type.isLoan)
      continue;

    auto *deleteStmt = new ast::Delete();
    deleteStmt->logicalLine = logicalLine;
    deleteStmt->ident = "my";
    deleteStmt->modList.push(field.symbol);

    // Inline fields always exist at a valid address. Invoke their delete hook
    // directly; comparing the first bytes of an embedded object with NULL
    // would incorrectly treat object data as a pointer.
    if (field.local) {
      body = appendStatement(body, deleteStmt);
      continue;
    }

    auto *condition = new ast::Compound();
    condition->logicalLine = logicalLine;
    condition->op = ast::NotEqu;

    // Test the stored pointer before invoking any accessor on a nullable field.
    auto *fieldRef = new ast::Reference();
    fieldRef->addressOf = false;
    fieldRef->logicalLine = logicalLine;
    fieldRef->Ident = "my";
    fieldRef->modList.push(field.symbol);
    condition->expr1 = fieldRef;

    auto *nullValue = new ast::Var();
    nullValue->logicalLine = logicalLine;
    nullValue->Ident = "NULL";
    condition->expr2 = nullValue;

    auto *ifStmt = new ast::If();
    ifStmt->logicalLine = logicalLine;
    ifStmt->expr = condition;
    ifStmt->statement = deleteStmt;
    ifStmt->elseStatement = nullptr;
    ifStmt->elseIf = nullptr;

    body = appendStatement(body, ifStmt);
  }

  return body;
}

ast::Statement *buildAutomaticInvalidateBody(gen::CodeGenerator &generator,
                                             const gen::Class *type,
                                             int logicalLine) {
  ast::Statement *body = nullptr;

  for (const auto &field : type->SymbolTable) {
    if (isPrimitiveType(field.type.typeName) && !isAdrType(field.type.typeName))
      continue;

    // Enum fields are inline value fields, like primitives: there is no
    // allocation to invalidate, and assigning NULL to one does not
    // type-check.
    if (isEnumType(generator, field.type.typeName))
      continue;

    if (field.local)
      continue;

    auto *assign = new ast::Assign();
    assign->logicalLine = logicalLine;
    assign->Ident = "my";
    assign->modList.push(field.symbol);
    assign->override = true;

    auto *nullValue = new ast::Var();
    nullValue->logicalLine = logicalLine;
    nullValue->Ident = "NULL";
    assign->expr = nullValue;

    body = appendStatement(body, assign);
  }

  if (body == nullptr)
    body = new ast::Sequence();

  return body;
}

ast::Function *buildAutomaticDestructor(const gen::Class *type,
                                        int logicalLine) {
  auto *body = buildAutomaticDestructorBody(type, logicalLine);
  // Cleanup always calls a class's destructor before releasing its allocation.
  // Classes with only primitive or borrowed fields still need that public
  // symbol, even though their destructor has no work to perform.
  if (body == nullptr)
    body = new ast::Sequence();

  auto *func = new ast::Function();
  func->logicalLine = logicalLine;
  func->ident.ident = "del";
  func->scope = type->declarationOnly ? ast::Private : ast::Public;
  func->hidden = type->declarationOnly || type->hidden;
  func->args = nullptr;
  func->statement = body;
  func->type.typeName = "void";
  func->type.size = asmc::QWord;
  func->useType = func->type;
  return func;
}

ast::Function *buildAutomaticDestructorSignature(int logicalLine) {
  auto *func = new ast::Function();
  func->logicalLine = logicalLine;
  func->ident.ident = "del";
  func->scope = ast::Public;
  func->args = nullptr;
  func->statement = nullptr;
  func->type.typeName = "void";
  func->type.size = asmc::QWord;
  func->useType = func->type;
  return func;
}

// Classes spliced in from a stdlib head file belong to the shared
// "prelude" module (Parser::declarationModuleId). They are C-ABI data
// layouts (Time, TimeSpec, the allocator's Block header, ...) whose
// instances are not AFlat-owned heap objects, and every compilation
// re-declares them: synthesizing lifecycle bodies for them would both
// corrupt that contract and define the same symbol in every unit.
bool isPreludeClass(const gen::Class *type) {
  return type != nullptr && type->Ident.rfind("prelude$", 0) == 0;
}

// Field drops for a synthesized shared-class destructor. Unlike the
// unique-class builder, a field is dropped only when its type resolves
// to a class: `any` fields, function-pointer (flex) fields, and other
// non-class types carry no lifecycle to run, and emitting `delete` for
// them fails generation outright (the delete operator also requires the
// std library in scope, which a fieldless drop must not).
ast::Statement *
buildAutomaticSharedDestructorBody(gen::CodeGenerator &generator,
                                   const gen::Class *type, int logicalLine) {
  asmc::File file;
  ast::Statement *body = nullptr;
  for (const auto &field : type->SymbolTable) {
    if (isPrimitiveType(field.type.typeName) || field.type.isLoan)
      continue;
    auto *entry = generator.findType(field.type.typeName, file);
    auto *fieldClass =
        entry == nullptr ? nullptr : dynamic_cast<gen::Class *>(*entry);
    if (fieldClass == nullptr)
      continue;

    auto *deleteStmt = new ast::Delete();
    deleteStmt->logicalLine = logicalLine;
    deleteStmt->ident = "my";
    deleteStmt->modList.push(field.symbol);

    if (field.local) {
      body = appendStatement(body, deleteStmt);
      continue;
    }

    auto *condition = new ast::Compound();
    condition->logicalLine = logicalLine;
    condition->op = ast::NotEqu;

    auto *fieldRef = new ast::Reference();
    fieldRef->addressOf = false;
    fieldRef->logicalLine = logicalLine;
    fieldRef->Ident = "my";
    fieldRef->modList.push(field.symbol);
    condition->expr1 = fieldRef;

    auto *nullValue = new ast::Var();
    nullValue->logicalLine = logicalLine;
    nullValue->Ident = "NULL";
    condition->expr2 = nullValue;

    auto *ifStmt = new ast::If();
    ifStmt->logicalLine = logicalLine;
    ifStmt->expr = condition;
    ifStmt->statement = deleteStmt;
    ifStmt->elseStatement = nullptr;
    ifStmt->elseIf = nullptr;

    body = appendStatement(body, ifStmt);
  }
  return body;
}

ast::Function *buildAutomaticSharedDestructor(gen::CodeGenerator &generator,
                                              const gen::Class *type,
                                              int logicalLine) {
  auto *body = buildAutomaticSharedDestructorBody(generator, type, logicalLine);
  if (body == nullptr)
    body = new ast::Sequence();

  auto *func = new ast::Function();
  func->logicalLine = logicalLine;
  func->ident.ident = "del";
  func->scope = type->declarationOnly ? ast::Private : ast::Public;
  func->hidden = type->declarationOnly || type->hidden;
  func->args = nullptr;
  func->statement = body;
  func->type.typeName = "void";
  func->type.size = asmc::QWord;
  func->useType = func->type;
  return func;
}

ast::Function *buildAutomaticEndScopeSignature(int logicalLine) {
  auto *func = new ast::Function();
  func->logicalLine = logicalLine;
  func->ident.ident = "endScope";
  func->scope = ast::Public;
  func->args = nullptr;
  func->statement = nullptr;
  func->type.typeName = "void";
  func->type.size = asmc::QWord;
  func->useType = func->type;
  return func;
}

// Shared classes otherwise have no automatic lifecycle: descope emits a
// call to endScope when the class defines one and emits nothing when it
// does not, so a shared class that does not hand-write the convention
// (the way Result does) silently abandons every field it owns when its
// owning scope exits. The synthesized endScope has exactly the shape of
// the hand-written ones: run the class's del, then release the
// allocation. When the class defines no del, the del synthesized beside
// it (or, if that del is not resolvable from here, the field drops
// inlined from the shared automatic destructor body) does the field
// cleanup.
ast::Function *buildAutomaticEndScope(gen::CodeGenerator &generator,
                                      const gen::Class *type, int logicalLine) {
  ast::Statement *body = nullptr;
  if (type->nameTable["del"] != nullptr) {
    auto *delCall = new ast::Call();
    delCall->logicalLine = logicalLine;
    delCall->ident = "my";
    delCall->modList.push("del");
    delCall->Args = links::LinkedList<ast::Expr *>();
    body = appendStatement(body, delCall);
  } else {
    body = appendStatement(
        body, buildAutomaticSharedDestructorBody(generator, type, logicalLine));
  }

  // The allocation release only exists where the allocator is in scope:
  // the low-level prelude classes are generated in a context without
  // af_free, and their instances are not af_malloc'd values. Dropping
  // the fields is still safe there; freeing is not expressible.
  if (generator.nameTable()["af_free"] != nullptr) {
    auto *myVar = new ast::Var();
    myVar->logicalLine = logicalLine;
    myVar->Ident = "my";
    myVar->modList = links::LinkedList<std::string>();

    auto *freeCall = new ast::Call();
    freeCall->logicalLine = logicalLine;
    freeCall->ident = "af_free";
    freeCall->modList = links::LinkedList<std::string>();
    freeCall->Args = links::LinkedList<ast::Expr *>();
    freeCall->Args.push(myVar);
    body = appendStatement(body, freeCall);
  }

  auto *func = new ast::Function();
  func->logicalLine = logicalLine;
  func->ident.ident = "endScope";
  func->scope = type->declarationOnly ? ast::Private : ast::Public;
  func->hidden = type->declarationOnly || type->hidden;
  func->args = nullptr;
  func->statement = body;
  func->type.typeName = "void";
  func->type.size = asmc::QWord;
  func->useType = func->type;
  return func;
}

ast::Function *buildAutomaticInvalidate(gen::CodeGenerator &generator,
                                        const gen::Class *type,
                                        int logicalLine) {
  auto *func = new ast::Function();
  func->logicalLine = logicalLine;
  func->ident.ident = "__invalidate__";
  func->scope = type->declarationOnly ? ast::Private : ast::Public;
  func->hidden = type->declarationOnly || type->hidden;
  func->args = nullptr;
  func->statement = buildAutomaticInvalidateBody(generator, type, logicalLine);
  func->type.typeName = "void";
  func->type.size = asmc::QWord;
  func->useType = func->type;
  return func;
}

ast::Function *buildAutomaticInvalidateSignature(int logicalLine) {
  auto *func = new ast::Function();
  func->logicalLine = logicalLine;
  func->ident.ident = "__invalidate__";
  func->scope = ast::Public;
  func->args = nullptr;
  func->statement = nullptr;
  func->type.typeName = "void";
  func->type.size = asmc::QWord;
  func->useType = func->type;
  return func;
}

ast::Function *buildAutomaticTransfer(gen::CodeGenerator &generator,
                                      const gen::Class *type, int logicalLine) {
  auto *func = new ast::Function();
  func->logicalLine = logicalLine;
  func->ident.ident = "__transfer_to__";
  func->scope = type->declarationOnly ? ast::Private : ast::Public;
  func->hidden = type->declarationOnly || type->hidden;

  auto *buffer = new ast::Declare();
  buffer->logicalLine = logicalLine;
  buffer->ident = "buffer";
  buffer->type = ast::Type("adr", asmc::QWord);
  buffer->mut = false;
  buffer->readOnly = true;
  func->args = buffer;
  func->argTypes.push_back(buffer->type);
  func->req = 1;
  func->readOnly.push_back(true);
  func->mutability.push_back(false);

  ast::Statement *body = nullptr;
  bool hasLocalField = false;
  for (const auto &field : type->SymbolTable)
    hasLocalField = hasLocalField || field.local;

  if (!hasLocalField) {
    const int bytes = classByteSize(type);
    if (bytes > 0) {
      auto *copy = new ast::Call();
      copy->logicalLine = logicalLine;
      copy->ident = "af_memcpy";
      auto *dst = new ast::Var();
      dst->logicalLine = logicalLine;
      dst->Ident = "buffer";
      copy->Args.push(dst);
      auto *src = new ast::Var();
      src->logicalLine = logicalLine;
      src->Ident = "my";
      src->clean = true;
      copy->Args.push(src);
      auto *size = new ast::IntLiteral();
      size->logicalLine = logicalLine;
      size->val = bytes;
      copy->Args.push(size);
      body = copy;
    }
  } else {
    for (const auto &field : type->SymbolTable) {
      int fieldSize = gen::utils::sizeToInt(field.type.size) *
                      std::max(1, field.type.arraySize);
      gen::Class *nested = nullptr;
      if (field.local) {
        auto *nestedEntry = generator.typeList()[field.type.typeName];
        if (nestedEntry == nullptr &&
            field.type.typeName.find('<') == std::string::npos &&
            field.type.typeName.find('$') == std::string::npos)
          nestedEntry = generator.findTypeByBareName(field.type.typeName);
        if (nestedEntry == nullptr &&
            field.type.typeName.find('<') != std::string::npos) {
          // A generic field type spelled bare/semi-qualified (the
          // decorator lowering composes "Wrapper<int>"): match the
          // registered instantiation by bare-normalized name.
          const std::string wanted =
              moduleid::bareTypeName(field.type.typeName);
          gen::Type **found = nullptr;
          std::string foundIdent;
          int matches = 0;
          for (auto *entry : generator.typeList()) {
            if (entry != nullptr &&
                moduleid::bareTypeName(entry->Ident) == wanted &&
                entry->Ident != foundIdent) {
              found = generator.typeList()[entry->Ident];
              foundIdent = entry->Ident;
              matches++;
            }
          }
          if (matches == 1)
            nestedEntry = found;
        }
        nested = nestedEntry == nullptr
                     ? nullptr
                     : dynamic_cast<gen::Class *>(*nestedEntry);
        if (nested == nullptr)
          generator.alert("local fields must contain a class type");
        fieldSize = nested->instanceSize;
      }
      const int fieldStart = field.byteMod - fieldSize;

      auto *destination = new ast::Compound();
      destination->logicalLine = logicalLine;
      destination->op = ast::Plus;
      auto *bufferValue = new ast::Var();
      bufferValue->logicalLine = logicalLine;
      bufferValue->Ident = "buffer";
      destination->expr1 = bufferValue;
      auto *destinationOffset = new ast::IntLiteral();
      destinationOffset->logicalLine = logicalLine;
      destinationOffset->val = fieldStart;
      destination->expr2 = destinationOffset;

      if (nested != nullptr && nested->uniqueType) {
        auto *transfer = new ast::Call();
        transfer->logicalLine = logicalLine;
        transfer->ident = "my";
        transfer->modList.push(field.symbol);
        transfer->modList.push("__transfer_to__");
        transfer->Args.push(destination);
        body = appendStatement(body, transfer);
      } else {
        auto *copy = new ast::Call();
        copy->logicalLine = logicalLine;
        copy->ident = "af_memcpy";
        copy->Args.push(destination);

        auto *source = new ast::Reference();
        source->logicalLine = logicalLine;
        source->Ident = "my";
        source->modList.push(field.symbol);
        source->addressOf = !field.local;
        copy->Args.push(source);

        auto *size = new ast::IntLiteral();
        size->logicalLine = logicalLine;
        size->val = fieldSize;
        copy->Args.push(size);
        body = appendStatement(body, copy);
      }
    }
  }

  // Keep the generated transfer valid for classes with no fields.
  if (body == nullptr)
    body = new ast::Sequence();

  auto *invalidate = new ast::Call();
  invalidate->logicalLine = logicalLine;
  invalidate->ident = "my";
  invalidate->modList.push("__invalidate__");
  invalidate->Args = links::LinkedList<ast::Expr *>();
  body = appendStatement(body, invalidate);

  func->statement = body;
  func->type.typeName = "void";
  func->type.size = asmc::QWord;
  func->useType = func->type;
  return func;
}

ast::Function *buildAutomaticTransferSignature(int logicalLine) {
  auto *func = new ast::Function();
  func->logicalLine = logicalLine;
  func->ident.ident = "__transfer_to__";
  func->scope = ast::Public;

  auto *buffer = new ast::Declare();
  buffer->logicalLine = logicalLine;
  buffer->ident = "buffer";
  buffer->type = ast::Type("adr", asmc::QWord);
  buffer->mut = false;
  buffer->readOnly = true;
  func->args = buffer;
  func->argTypes.push_back(buffer->type);
  func->req = 1;
  func->readOnly.push_back(true);
  func->mutability.push_back(false);
  func->statement = nullptr;
  func->type.typeName = "void";
  func->type.size = asmc::QWord;
  func->useType = func->type;
  return func;
}

} // namespace

Class::Class(links::LinkedList<lex::Token *> &tokens, parse::Parser &parser,
             bool safe, bool dynamic, bool pedantic, bool unique,
             std::vector<parse::Annotation> &annotations,
             std::vector<std::string> &genericTypes) {
  this->genericTypes = genericTypes;
  this->annotations = annotations;
  const int declarationLine =
      tokens.peek() != nullptr ? lex::tokenLine(tokens.peek()) : 1;
  this->logicalLine = declarationLine;
  if (dynamic_cast<lex::LObj *>(tokens.peek()) != nullptr) {
    auto ident = *dynamic_cast<lex::LObj *>(tokens.pop());
    this->ident.ident = ident.meta;
  } else
    throw err::Exception("Line: " + std::to_string(declarationLine) +
                         " class needs Ident");

  // check for the word signs
  if (dynamic_cast<lex::LObj *>(tokens.peek()) != nullptr) {
    auto sig = *dynamic_cast<lex::LObj *>(tokens.pop());
    if (sig.meta == "signs") {
      auto *ident = dynamic_cast<lex::LObj *>(tokens.pop());
      if (ident != nullptr) {
        const std::string baseName =
            parser.extendDottedTypeName(tokens, ident->meta);
        if (parser.getTypeList()[baseName] == nullptr)
          throw err::Exception("Line: " + std::to_string(declarationLine) +
                               " Type " + baseName + " not found");
        this->base = baseName;
      } else
        throw err::Exception("Line: " + std::to_string(declarationLine) +
                             " signs needs Ident");
    }
  } else {
    this->base = "";
  };

  if (dynamic_cast<lex::OpSym *>(tokens.peek()) != nullptr) {
    auto op = *dynamic_cast<lex::OpSym *>(tokens.pop());
    if (op.Sym != '{')
      throw err::Exception("Line: " + std::to_string(declarationLine) +
                           " Unopened UDeffType");
  } else
    throw err::Exception("Line: " + std::to_string(declarationLine) +
                         " Unopened UDeffType");

  this->moduleId = parser.declarationModuleId();
  const std::string qualified =
      moduleid::qualifiedClassName(this->moduleId, this->ident.ident);
  auto t = ast::Type();
  t.size = asmc::QWord;
  t.typeName = qualified;
  t.keyName = this->ident.ident;
  // A class identity is (module, name): a duplicate exists only when
  // this module already defined this name (or the name is a primitive).
  // A same-named class imported from another module registers under a
  // different qualified identity and coexists with this one.
  bool duplicate = parse::PRIMITIVE_TYPES.find(this->ident.ident) !=
                   parse::PRIMITIVE_TYPES.end();
  if (!duplicate) {
    for (const auto &existing : parser.getTypeList()) {
      // Placeholder entries (keyName empty) are forward references the
      // declaration funnel registered for a not-yet-known name; they do
      // not make this definition a duplicate.
      if (existing.typeName == qualified && !existing.keyName.empty()) {
        duplicate = true;
        break;
      }
    }
  }
  if (duplicate)
    throw err::Exception("Line: " + std::to_string(declarationLine) +
                         " Class " + this->ident.ident + " already exists");
  t.uniqueType = unique;
  parser.getTypeList() << t;
  parser.addClassBinding(this->ident.ident, this->ident.ident, qualified,
                         this->moduleId);
  // check if there is a contract
  if (dynamic_cast<lex::LObj *>(tokens.peek()) != nullptr) {
    auto contract = *dynamic_cast<lex::LObj *>(tokens.peek());
    if (contract.meta == "contract") {
      tokens.pop();
      auto sy = dynamic_cast<lex::OpSym *>(tokens.pop());
      if (sy == nullptr)
        throw err::Exception("Line: " + std::to_string(declarationLine) +
                             " Unopened Contract");
      if (sy->Sym != '{')
        throw err::Exception("Line: " + std::to_string(declarationLine) +
                             " Unopened Contract");
      this->contract = parser.parseStmt(tokens);
    } else
      this->contract = nullptr;
  } else
    this->contract = nullptr;
  this->safeType = safe;
  this->dynamic = dynamic;
  this->pedantic = pedantic;
  this->uniqueType = unique;
  this->statement = parser.parseStmt(tokens);
};

gen::GenerationResult const Class::generate(gen::CodeGenerator &generator) {
  // if the class is generic, do not generate code for it. It will be
  // generated when it is instantiated with specific types.
  if (this->genericTypes.size() > 0) {
    auto &templates = generator.genericTypes();
    const std::string qualified =
        moduleid::qualifiedClassName(this->moduleId, this->ident.ident);
    auto existing = templates.find(qualified);
    if (existing == templates.end() || existing->second == nullptr ||
        existing->second->templateModuleRoot == nullptr)
      templates[qualified] = this; // add the class to the generic types
    return {asmc::File(), std::nullopt};
  }

  // check class Annotations for @Apply(Class) ... Composition
  std::vector<gen::Class *> applys;

  for (auto &annotations : this->annotations) {
    if (annotations.name == "Apply") {
      if (annotations.args.size() != 1)
        generator.alert("@Apply needs 1 argument");
      auto ident = annotations.args[0];
      // find the class in the typeList
      gen::Type **T = generator.typeList()[ident];
      if (T == nullptr)
        generator.alert("Class not found");
      gen::Class *base = dynamic_cast<gen::Class *>(*T);
      if (base == nullptr)
        generator.alert("Class not found");
      applys.push_back(base);
    }
  }

  asmc::File OutputFile;
  gen::Class *type = new gen::Class();
  type->hidden = this->hidden;
  type->body = this->statement; // save the body in case of composition
  type->templateModuleRoot = this->templateModuleRoot;
  type->templateModuleCwd = this->templateModuleCwd;
  type->templateModuleFile = this->templateModuleFile;
  type->templateModuleSource = this->templateModuleSource;
  type->templateNamespaceMap = this->templateNamespaceMap;
  bool saveGlobalScope = generator.globalScope();
  auto saveScope = generator.scope();
  generator.globalScope() = false;
  type->Ident = moduleid::qualifiedClassName(this->moduleId, this->ident.ident);
  type->nameTable.foo = gen::utils::compareFunc;
  type->publicNameTable.foo = gen::utils::compareFunc;
  type->safeType = this->safeType;
  type->dynamic = this->dynamic;
  type->pedantic = this->pedantic;
  type->uniqueType = this->uniqueType;
  type->declarationOnly = this->includer;
  generator.scope() = type;
  type->overloadTable.foo = [](const ast::Function &func, const ast::Op &op) {
    if (func.op == op) {
      return true;
    }
    return false;
  };
  type->SymbolTable;
  generator.typeList().push(type);
  // write any signed contracts
  if (this->base != "") {
    gen::Type **T = generator.findType(this->base, OutputFile);
    if (T != nullptr) {
      gen::Class *base = dynamic_cast<gen::Class *>(*T);
      asmc::File contractFile;
      if (base != nullptr) {
        // check if the base class has a contract
        if (base->contract != nullptr && this->contract != nullptr) {
          ast::Sequence *seq = new ast::Sequence();
          seq->Statement1 = this->contract;
          seq->Statement2 = base->contract;
          type->contract = seq;
          type->parent = base;
          contractFile = generator.GenSTMT(seq);
          OutputFile << contractFile;
        } else if (base->contract != nullptr) {
          type->contract = base->contract;
          type->parent = base;
          contractFile = generator.GenSTMT(base->contract);
          OutputFile << contractFile;
          type->contract = this->contract;
        } else {
          type->parent = base;
          type->contract = this->contract;
        }
        // set class constraints to at least the base class constraints
        type->safeType = type->safeType || base->safeType;
        type->dynamic = type->dynamic || base->dynamic;
        type->pedantic = type->pedantic || base->pedantic;
      } else
        generator.alert("Base class is not a class");
    } else
      generator.alert("Base class not found");
  } else if (this->contract != nullptr) {
    asmc::File contractFile = generator.GenSTMT(this->contract);
    OutputFile << contractFile;
    type->contract = this->contract;
  }

  for (auto &apply : applys) {
    Sequence *seq = new Sequence();

    seq->Statement1 = gen::utils::extractAllDeclarations(apply->body);
    seq->Statement2 = gen::utils::extractAllFunctions(apply->body);
    auto seq2 = new Sequence();
    seq2->Statement1 = seq;
    seq2->Statement2 = type->body;

    type->body = seq2;
    this->statement = seq2;
  };

  int instanceSize = 0;
  accumulateClassLayout(this->statement, instanceSize);
  // This estimate supports layout queries while declarations are generated.
  // It is not final: contracts and transforms may add fields to the realized
  // symbol table.
  type->instanceSize = std::max(1, instanceSize);

  const bool lazyConcreteGenericMethods =
      this->hidden && isConcreteGenericClassName(this->ident.ident) &&
      this->genericTypes.empty();

  auto hoist = lazyConcreteGenericMethods
                   ? nullptr
                   : gen::utils::copyAllFunctionShells(this->statement);
  if (hoist != nullptr) {
    OutputFile << generator.GenSTMT(hoist);
  }

  if (this->includer && this->genericTypes.size() == 0) {
    gen::utils::shellStatement(this->statement);
  }

  if (lazyConcreteGenericMethods)
    gen::utils::shellStatement(this->statement);

  if (type->uniqueType) {
    OutputFile << generator.GenSTMT(
        buildAutomaticInvalidateSignature(this->logicalLine));
    OutputFile << generator.GenSTMT(
        buildAutomaticTransferSignature(this->logicalLine));
  }

  asmc::File file = generator.GenSTMT(this->statement);

  // Imported non-generic unique classes generate their automatic destructor
  // in the defining module. Register only its public signature here so generic
  // callers (such as vector<T>::del) can resolve that existing symbol without
  // trying to emit a body against an incomplete imported layout.
  if (type->uniqueType && type->declarationOnly && this->genericTypes.empty() &&
      !isConcreteGenericClassName(this->ident.ident) &&
      gen::utils::extract("del", this->statement) == nullptr &&
      type->nameTable["del"] == nullptr) {
    auto *destructor = buildAutomaticDestructorSignature(this->logicalLine);
    destructor->scopeName = type->Ident;
    type->nameTable << *destructor;
    type->publicNameTable << *destructor;
  }

  // Imported shared classes get the same signature-only treatment for
  // both lifecycle methods: descope (endScope) and delete/stack cleanup
  // (del) in consuming modules resolve through these signatures, while
  // the bodies are generated in the defining module.
  if (!type->uniqueType && type->declarationOnly &&
      this->genericTypes.empty() &&
      !isConcreteGenericClassName(this->ident.ident) && !isPreludeClass(type)) {
    if (gen::utils::extract("del", this->statement) == nullptr &&
        type->nameTable["del"] == nullptr) {
      auto *destructor = buildAutomaticDestructorSignature(this->logicalLine);
      destructor->scopeName = type->Ident;
      type->nameTable << *destructor;
      type->publicNameTable << *destructor;
    }
    if (gen::utils::extract("endScope", this->statement) == nullptr &&
        type->nameTable["endScope"] == nullptr) {
      auto *endScope = buildAutomaticEndScopeSignature(this->logicalLine);
      endScope->scopeName = type->Ident;
      type->nameTable << *endScope;
      type->publicNameTable << *endScope;
    }
  }

  if (type->SymbolTable.head != nullptr)
    type->instanceSize = type->SymbolTable.head->data.byteMod;
  else
    type->instanceSize = 1;
  type->layoutFinalized = true;

  if (gen::utils::extract("init", this->statement) == nullptr &&
      generator.scope()->defaultValues.size() > 0) {
    ast::Function *func = new ast::Function();
    func->logicalLine = this->logicalLine;
    ast::Return *ret = new ast::Return();
    ret->logicalLine = this->logicalLine;
    ast::Var *var = new ast::Var();
    var->logicalLine = this->logicalLine;
    var->Ident = "my";
    var->modList = links::LinkedList<std::string>();
    ret->expr = var;
    func->ident.ident = "init";
    func->scope = ast::Private;
    func->statement = ret;
    func->args = nullptr;
    ast::Type t;
    t.typeName = "adr";
    t.size = asmc::QWord;
    func->type = t;
    file << generator.GenSTMT(func);
  }

  const bool hasExplicitDestructor =
      gen::utils::extract("del", this->statement) != nullptr;
  type->hasExplicitDestructor = hasExplicitDestructor;
  if (type->uniqueType &&
      (!type->declarationOnly || lazyConcreteGenericMethods) &&
      !hasExplicitDestructor) {
    if (auto *destructor = buildAutomaticDestructor(type, this->logicalLine)) {
      file << generator.GenSTMT(destructor);
    }
  }

  // Shared classes: synthesize the lifecycle the unique path has always
  // had. A class that hand-writes del and/or endScope (Result's
  // refcount convention) keeps its own; the nameTable checks also spare
  // subclasses that inherit either method. The automatic del drops the
  // owned fields (used by stack cleanup, delete, and field-drop
  // chaining); the automatic endScope runs that del and releases the
  // heap allocation, which is the whole of what descope emits for a
  // shared object.
  const bool hasExplicitEndScope =
      gen::utils::extract("endScope", this->statement) != nullptr;
  if (!type->uniqueType && !isPreludeClass(type) &&
      (!type->declarationOnly || lazyConcreteGenericMethods)) {
    if (!hasExplicitDestructor && type->nameTable["del"] == nullptr) {
      if (auto *destructor = buildAutomaticSharedDestructor(
              generator, type, this->logicalLine)) {
        file << generator.GenSTMT(destructor);
      }
    }
    if (!hasExplicitEndScope && type->nameTable["endScope"] == nullptr) {
      if (auto *endScope =
              buildAutomaticEndScope(generator, type, this->logicalLine)) {
        file << generator.GenSTMT(endScope);
      }
    }
  }

  const bool hasExplicitInvalidate =
      gen::utils::extract("__invalidate__", this->statement) != nullptr;
  if (type->uniqueType &&
      (!type->declarationOnly || lazyConcreteGenericMethods) &&
      !hasExplicitInvalidate) {
    if (auto *invalidate =
            buildAutomaticInvalidate(generator, type, this->logicalLine)) {
      file << generator.GenSTMT(invalidate);
    }
  }

  const bool hasExplicitTransfer =
      gen::utils::extract("__transfer_to__", this->statement) != nullptr;
  if (type->uniqueType &&
      (!type->declarationOnly || lazyConcreteGenericMethods) &&
      !hasExplicitTransfer) {
    if (auto *transfer =
            buildAutomaticTransfer(generator, type, this->logicalLine)) {
      file << generator.GenSTMT(transfer);
    }
  }

  OutputFile << file;
  generator.globalScope() = saveGlobalScope;
  generator.scope() = saveScope;

  return {OutputFile, std::nullopt};
}
} // namespace ast
