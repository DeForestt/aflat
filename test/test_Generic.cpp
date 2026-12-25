#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "Configs.hpp"
#include "catch.hpp"

bool build(std::string path, std::string output, cfg::Mutability mutability,
           bool debug);

TEST_CASE("new allocates method-only classes", "[codegen][class]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/method_only_class");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "method_only.af";
  const auto output = dir / "method_only.s";
  std::ofstream ofs(source);
  ofs << ".needs <std>\n";
  ofs << "class Empty {\n";
  ofs << "    fn init() -> Self { return my; };\n";
  ofs << "    fn value() -> int { return 1; };\n";
  ofs << "};\n";
  ofs << "fn main() -> int {\n";
  ofs << "    let e = new Empty();\n";
  ofs << "    return e.value();\n";
  ofs << "};\n";
  ofs.close();

  bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  fs::remove_all(dir);

  REQUIRE(result);
}

TEST_CASE("transform can lower generic decorator fields", "[transform]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/generic_decorator_transform");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "generic_decorator_transform.af";
  const auto output = dir / "generic_decorator_transform.s";
  std::ofstream ofs(source);
  ofs << ".needs <std>\n";
  ofs << "types(T)\n";
  ofs << "class Wrapper {\n";
  ofs << "    adr getter = getter;\n";
  ofs << "    any context = context;\n";
  ofs << "    fn init(adr getter, any context) -> Self { return my; };\n";
  ofs << "};\n";
  ofs << "transform computed\n";
  ofs << "~\n";
  ofs << "fn ${ident}() -> int : Wrapper::<${type}> { return ${expr}; };\n";
  ofs << "~;\n";
  ofs << "class Test {\n";
  ofs << "    @computed\n";
  ofs << "    int i = 1 + 1;\n";
  ofs << "    fn init() -> Self { return my; };\n";
  ofs << "};\n";
  ofs << "fn main() -> int {\n";
  ofs << "    let t = new Test();\n";
  ofs << "    return 0;\n";
  ofs << "};\n";
  ofs.close();

  bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  fs::remove_all(dir);

  REQUIRE(result);
}

TEST_CASE("namespaced function decorators accept nested generic arguments",
          "[generics][decorator]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/generic_function_decorator");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto module = dir / "Decorator.af";
  const auto source = dir / "generic_function_decorator.af";
  const auto output = dir / "generic_function_decorator.s";
  std::ofstream moduleOfs(module);
  moduleOfs << "types(T)\n";
  moduleOfs << "class Decorated {\n";
  moduleOfs << "    fn ready() -> int { return 7; };\n";
  moduleOfs << "};\n";
  moduleOfs << "types(T)\n";
  moduleOfs
      << "export fn wrap(const adr foo, const any arg) -> Decorated::<T> {\n";
  moduleOfs << "    foo(arg);\n";
  moduleOfs << "    return NULL;\n";
  moduleOfs << "};\n";
  moduleOfs.close();

  std::ofstream ofs(source);
  ofs << "import Decorated, {wrap} from \"./Decorator\" under dec;\n";
  ofs << "types(T)\n";
  ofs << "class Wrapper {\n";
  ofs << "    T value = value;\n";
  ofs << "    fn init(T value) -> Self { return my; };\n";
  ofs << "};\n";
  ofs << "fn decorated(int val) -> Wrapper::<bool> "
         ": dec.wrap::<Wrapper::<bool>> {\n";
  ofs << "    return NULL;\n";
  ofs << "};\n";
  ofs << "fn main() -> int {\n";
  ofs << "    let value = decorated(1);\n";
  ofs << "    return value.ready();\n";
  ofs << "};\n";
  ofs.close();

  bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  fs::remove_all(dir);

  REQUIRE(result);
}

TEST_CASE("worker decorators accept an explicit mode and default to threads",
          "[generics][decorator][worker]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/configurable_worker_decorator");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "configurable_worker_decorator.af";
  const auto output = dir / "configurable_worker_decorator.s";
  std::ofstream ofs(source);
  ofs << ".needs <std>\n";
  ofs << ".needs <asm>\n";
  ofs << "import {worker} from \"concurrency\" under async;\n";
  ofs << "import WorkerMode from \"concurrency\";\n";
  ofs << "fn threaded(adr value) -> adr : async.worker::<adr> { "
         "return value; };\n";
  ofs << "fn processed(adr value) -> adr : "
         "async.worker::<adr>(WorkerMode.PROCESS) { return value; };\n";
  ofs << "fn main() -> int { threaded(NULL); processed(NULL); return 0; };\n";
  ofs.close();

  const bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  fs::remove_all(dir);

  REQUIRE(result);
}

TEST_CASE("concurrency locks expose blocking and nonblocking acquisition",
          "[concurrency][lock]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/concurrency_lock");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "concurrency_lock.af";
  const auto output = dir / "concurrency_lock.s";
  std::ofstream ofs(source);
  ofs << ".needs <std>\n";
  ofs << ".needs <asm>\n";
  ofs << "import Lock from \"concurrency\";\n";
  ofs << "fn main() -> int {\n";
  ofs << "    const Lock lock = new Lock();\n";
  ofs << "    lock.lock();\n";
  ofs << "    lock.unlock();\n";
  ofs << "    if lock.tryLock() { lock.unlock(); return 0; };\n";
  ofs << "    return 1;\n";
  ofs << "};\n";
  ofs.close();

  const bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  fs::remove_all(dir);

  REQUIRE(result);
}

TEST_CASE("transform preserves chained method call order", "[transform]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/transform_method_chain");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "transform_method_chain.af";
  const auto output = dir / "transform_method_chain.s";
  std::ofstream ofs(source);
  ofs << ".needs <std>\n";
  ofs << "import string from \"String\";\n";
  ofs << "transform computed\n";
  ofs << "~\n";
  ofs << "fn ${ident}() -> ${type} { return ${expr}; };\n";
  ofs << "~;\n";
  ofs << "class Test {\n";
  ofs << "    mutable string name = \"x\";\n";
  ofs << "    @computed\n";
  ofs << "    string key = my.name.copy();\n";
  ofs << "    fn init() -> Self { return my; };\n";
  ofs << "};\n";
  ofs << "fn main() -> int {\n";
  ofs << "    const Test t = new Test();\n";
  ofs << "    return 0;\n";
  ofs << "};\n";
  ofs.close();

  bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  fs::remove_all(dir);

  REQUIRE(result);
}

TEST_CASE("generic type variable declaration", "[generics]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/generic_type_variable");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "generic.af";
  const auto output = dir / "generic.s";
  std::ofstream ofs(source);
  ofs << "types(A)\n";
  ofs << "class Box {\n";
  ofs << "    A value = value;\n";
  ofs << "    fn init(A value) -> Self { return my; };\n";
  ofs << "    fn get() -> A { return my.value; };\n";
  ofs << "};\n";
  ofs << "fn main() -> int {\n";
  ofs << "    Box::<int> b = Box::<int>(5);\n";
  ofs << "    return 0;\n";
  ofs << "};\n";
  ofs.close();

  bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  fs::remove_all(dir);

  REQUIRE(result);
}

TEST_CASE("generic explicit casts specialize their target type", "[generics]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/generic_explicit_cast");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "generic_explicit_cast.af";
  const auto output = dir / "generic_explicit_cast.s";
  std::ofstream ofs(source);
  ofs << "types(T)\n";
  ofs << "shared class Box {\n";
  ofs << "    any value = value;\n";
  ofs << "    fn init(any value) -> Self { return my; };\n";
  ofs << "    when (T is not unique)\n";
  ofs << "    fn get() -> T { return my.value$T; };\n";
  ofs << "};\n";
  ofs << "fn main() -> int {\n";
  ofs << "    Box::<int> b = Box::<int>(5);\n";
  ofs << "    return b.get();\n";
  ofs << "};\n";
  ofs.close();

  bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  fs::remove_all(dir);

  REQUIRE(result);
}

TEST_CASE("nested generic member access resolves instantiated type",
          "[generics]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/nested_generic_member");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "nested_generic_member.af";
  const auto output = dir / "nested_generic_member.s";
  std::ofstream ofs(source);
  ofs << ".needs <std>\n";
  ofs << "import vector from \"Collections/Vector\";\n";
  ofs << "import {Some, None, optionWrapper} from \"Utils/option\" under "
         "opt;\n";
  ofs << "import {accept, reject, resultWrapper} from \"Utils/result\" under "
         "res;\n";
  ofs << "types(K, V)\n";
  ofs << "class Entry {\n";
  ofs << "    K key = key;\n";
  ofs << "    V value = value;\n";
  ofs << "    fn init(K key, V value) -> Self { return my; };\n";
  ofs << "};\n";
  ofs << "types(K, V)\n";
  ofs << "class Bucket {\n";
  ofs << "    vector::<Entry::<K, V>> entries = new vector::<Entry::<K, "
         "V>>();\n";
  ofs << "    fn init() -> Self { return my; };\n";
  ofs << "};\n";
  ofs << "fn main() -> int {\n";
  ofs << "    let e = new Entry::<adr, int>(\"test\", 42);\n";
  ofs << "    let b = new Bucket::<adr, int>();\n";
  ofs << "    b.entries.push_back($e);\n";
  ofs << "    return 0;\n";
  ofs << "};\n";
  ofs.close();

  bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  fs::remove_all(dir);

  REQUIRE(result);
}

TEST_CASE("imported generic types parse inside concrete generic arguments",
          "[generics][parser][regression]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/nested_imported_generic_type");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto output = dir / "main.s";

  std::ofstream(source) << R"(.needs <std>
import vector from "Collections/Vector";
import view from "Memory";

fn borrow(const vector::<int> values) -> view::<vector::<int>> {
  return new view::<vector::<int>>(values);
};

fn main() -> int {
  const vector::<int> values = new vector::<int>();
  const view::<vector::<int>> borrowed = borrow(values);
  const usize count = borrowed.view().count();
  const int total = count as wrap int;
  return total;
};
)";

  const bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  fs::remove_all(dir);

  REQUIRE(result);
}

TEST_CASE("function pointer type can be used as generic argument",
          "[generics][function-pointer]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/generic_function_pointer_type");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "generic_function_pointer_type.af";
  const auto output = dir / "generic_function_pointer_type.s";
  std::ofstream ofs(source);
  ofs << ".needs <std>\n";
  ofs << "import unordered_map from \"Collections/unordered_map\";\n";
  ofs << "fn add(int left, int right) -> int { return left + right; };\n";
  ofs << "fn main() -> int {\n";
  ofs << "    unordered_map::<adr, int<int, int>> callbacks = "
         "new unordered_map::<adr, int<int, int>>();\n";
  ofs << "    callbacks.set(\"add\", add);\n";
  ofs << "    const int<int, int> callback = "
         "callbacks.get(\"add\").expect(\"add\");\n";
  ofs << "    return callback(20, 22);\n";
  ofs << "};\n";
  ofs.close();

  bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  fs::remove_all(dir);

  REQUIRE(result);
}

TEST_CASE("generic class function pointer fields substitute template types",
          "[generics][function-pointer]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/generic_function_pointer_field");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "generic_function_pointer_field.af";
  const auto output = dir / "generic_function_pointer_field.s";
  std::ofstream ofs(source);
  ofs << "types(T)\n";
  ofs << "shared class Mapper {\n";
  ofs << "    T<T> map = map;\n";
  ofs << "    fn init(T<T> map) -> Self { return my; };\n";
  ofs << "    fn apply(T value) -> T {\n";
  ofs << "        let mapper = my.map;\n";
  ofs << "        return mapper(value);\n";
  ofs << "    };\n";
  ofs << "};\n";
  ofs << "fn inc(int value) -> int { return value + 1; };\n";
  ofs << "fn main() -> int {\n";
  ofs << "    Mapper::<int> mapper = Mapper::<int>(inc);\n";
  ofs << "    return mapper.apply(41);\n";
  ofs << "};\n";
  ofs.close();

  bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  fs::remove_all(dir);

  REQUIRE(result);
}

TEST_CASE("member function pointer call shifts receiver argument",
          "[function-pointer][codegen]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/member_function_pointer_call");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "member_function_pointer_call.af";
  const auto output = dir / "member_function_pointer_call.s";
  std::ofstream ofs(source);
  ofs << ".needs <std>\n";
  ofs << "fn add(any context, int value) -> int { return value + 1; };\n";
  ofs << "class Caller {\n";
  ofs << "    int<any, int> callback = callback;\n";
  ofs << "    fn init(int<any, int> callback) -> Self { return my; };\n";
  ofs << "    fn call(int value) -> int {\n";
  ofs << "        return my.callback(value);\n";
  ofs << "    };\n";
  ofs << "};\n";
  ofs << "fn main() -> int {\n";
  ofs << "    let caller = new Caller(add);\n";
  ofs << "    return caller.call(41);\n";
  ofs << "};\n";
  ofs.close();

  bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  fs::remove_all(dir);

  REQUIRE(result);
}

TEST_CASE(
    "vector insert drop and pop_front compile for primitive and unique types",
    "[generics][vector]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/vector_mutators");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "vector_mutators.af";
  const auto output = dir / "vector_mutators.s";
  std::ofstream ofs(source);
  ofs << ".needs <std>\n";
  ofs << "import vector from \"Collections/Vector\";\n";
  ofs << "import option from \"Utils/option\";\n";
  ofs << "import {Some, None, optionWrapper} from \"Utils/option\" under "
         "opt;\n";
  ofs << "import {accept, reject, resultWrapper} from \"Utils/result\" under "
         "res;\n";
  ofs << "unique class Probe {\n";
  ofs << "    fn init() -> Self { return my; };\n";
  ofs << "};\n";
  ofs << "fn main() -> int {\n";
  ofs << "    let values = new vector::<int>();\n";
  ofs << "    values.push_back(1);\n";
  ofs << "    values.push_back(3);\n";
  ofs << "    values.insert(1, 2).expect(\"insert int\");\n";
  ofs << "    values.drop(0).expect(\"drop int\");\n";
  ofs << "    values.pop_front().expect(\"pop int\");\n";
  ofs << "    delete values;\n";
  ofs << "    let probes = new vector::<Probe>();\n";
  ofs << "    let first = new Probe();\n";
  ofs << "    let second = new Probe();\n";
  ofs << "    probes.push_back($first);\n";
  ofs << "    probes.insert(0, $second).expect(\"insert probe\");\n";
  ofs << "    let popped = probes.pop_front().expect(\"pop probe\");\n";
  ofs << "    delete popped;\n";
  ofs << "    probes.drop(0).expect(\"drop probe\");\n";
  ofs << "    delete probes;\n";
  ofs << "    return 0;\n";
  ofs << "};\n";
  ofs.close();

  bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  fs::remove_all(dir);

  REQUIRE(result);
}

TEST_CASE("result unwrap compiles for object payloads", "[generics][result]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/result_object_payload");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "result_object_payload.af";
  const auto output = dir / "result_object_payload.s";
  std::ofstream ofs(source);
  ofs << ".needs <std>\n";
  ofs << "import result from \"Utils/result\";\n";
  ofs << "import {accept, reject, resultWrapper} from \"Utils/result\" under "
         "res;\n";
  ofs << "class Box {\n";
  ofs << "    mutable int value = 0;\n";
  ofs << "    fn init(int value) -> Self { my.value = value; return my; };\n";
  ofs << "    fn get() -> int { return my.value; };\n";
  ofs << "    fn toString() -> string { return \"box\"; };\n";
  ofs << "};\n";
  ofs << "fn make() -> result::<Box> {\n";
  ofs << "    return res.accept::<Box>(new Box(7));\n";
  ofs << "};\n";
  ofs << "fn main() -> int {\n";
  ofs << "    const Box box = make().expect(\"box\");\n";
  ofs << "    return box.get();\n";
  ofs << "};\n";
  ofs.close();

  bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  fs::remove_all(dir);

  REQUIRE(result);
}

TEST_CASE("lazy concrete generic methods are emitted from probes",
          "[generics][codegen]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/lazy_generic_methods");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "lazy_generic_methods.af";
  const auto output = dir / "lazy_generic_methods.s";
  std::ofstream ofs(source);
  ofs << ".needs <std>\n";
  ofs << "import string from \"String\";\n";
  ofs << "import vector from \"Collections/Vector\";\n";
  ofs << "types(T)\n";
  ofs << "class Box {\n";
  ofs << "    T value = value;\n";
  ofs << "    fn init(T value) -> Self { return my; };\n";
  ofs << "    fn toString() -> string { return `Box({my.value})`; };\n";
  ofs << "};\n";
  ofs << "fn main() -> int {\n";
  ofs << "    const let box = new Box::<int>(7);\n";
  ofs << "    const string renderedBox = box.toString();\n";
  ofs << "    let __text = `{renderedBox}`;\n";
  ofs << "    let words = new vector::<string>();\n";
  ofs << "    words.push_back(new string(\"hi\"));\n";
  ofs << "    if (words.count() > 0) { return 0; };\n";
  ofs << "    return 1;\n";
  ofs << "};\n";
  ofs.close();

  const bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  std::ifstream generated(output);
  std::stringstream buffer;
  buffer << generated.rdbuf();
  const std::string asmText = buffer.str();
  fs::remove_all(dir);

  REQUIRE(result);
  REQUIRE(asmText.find("pub_lazy_generic_methods$Box__std__generic__start__int_"
                       "_std__generic__end___"
                       "toString:") != std::string::npos);
  REQUIRE(asmText.find("pub_Collections$Vector$vector__std__generic__start__"
                       "String$string__std__generic__end___"
                       "count:") != std::string::npos);
}

TEST_CASE("nested unordered_map methods keep their emitted bodies",
          "[generics][codegen][unordered_map]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/lazy_unordered_map_methods");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "lazy_unordered_map_methods.af";
  const auto output = dir / "lazy_unordered_map_methods.s";
  std::ofstream ofs(source);
  ofs << ".needs <std>\n";
  ofs << "import unordered_map from \"Collections/unordered_map\";\n";
  ofs << "fn main() -> int {\n";
  ofs << "    const let values = new unordered_map::<adr, int>();\n";
  ofs << "    values.set(\"one\", 1);\n";
  ofs << "    mutable int seen = 0;\n";
  ofs << "    const let guard = values.iterationGuard();\n";
  ofs << "    foreach entry in values { seen = seen + entry.value; };\n";
  ofs << "    if (seen == 1) & (values.count() == 1) & (values.has(\"one\")) & "
         "(values(\"one\").or(0) == 1) "
         "{ return 0; };\n";
  ofs << "    return 1;\n";
  ofs << "};\n";
  ofs.close();

  const bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  std::ifstream generated(output);
  std::stringstream buffer;
  buffer << generated.rdbuf();
  const std::string asmText = buffer.str();
  fs::remove_all(dir);

  const std::string bucketVectorPrefix =
      "pub_Collections$Vector$vector__std__generic__start__Collections$"
      "unordered_map$u_map_bucket__std__generic__start__"
      "adr__std__generic__separator__int__std__generic__end____std__generic__"
      "end___";
  const std::string checkedBucketGet = bucketVectorPrefix + "get:";
  const std::string bucketGetUnlocked =
      bucketVectorPrefix + "get_unlocked:";
  const std::string optionNone = "call\toption.None_ovl1.__std__loan__"
                                 "Collections$unordered_map$u_map_bucket";
  const std::string optionSome = "call\toption.Some_ovl3.__std__loan__"
                                 "Collections$unordered_map$u_map_bucket";
  const std::string mapCall =
      "pub_Collections$unordered_map$unordered_map__std__generic__start__adr__"
      "std__generic__separator__"
      "int__std__generic__end____call:";
  const std::string entryVectorGet =
      "pub_Collections$Vector$vector__std__generic__start__Collections$"
      "unordered_map$u_map_entry__std__generic__start__"
      "adr__std__generic__separator__int__std__generic__end____std__generic__"
      "end___get_unlocked:";
  const std::string entryOptionSome = "call\toption.Some_ovl3.__std__loan__"
                                      "Collections$unordered_map$u_map_entry";

  REQUIRE(result);
  // Primitive lookup, has and set access the already-checked bucket
  // slot directly under the map mutex. They must not instantiate the
  // redundant checked vector.get() method. Iteration/teardown still
  // use the unlocked, borrow-based accessor and must keep its
  // loan-generic Some/None bodies.
  REQUIRE(asmText.find(checkedBucketGet) == std::string::npos);
  const auto bucketGetPos = asmText.find(bucketGetUnlocked);
  REQUIRE(bucketGetPos != std::string::npos);
  const auto nextFunction = asmText.find("\npub_", bucketGetPos + 1);
  REQUIRE(asmText.find(optionNone, bucketGetPos) < nextFunction);
  REQUIRE(asmText.find(optionSome, bucketGetPos) < nextFunction);
  const auto entryVectorGetPos = asmText.find(entryVectorGet);
  REQUIRE(entryVectorGetPos != std::string::npos);
  const auto afterEntryVectorGet =
      asmText.find("\npub_", entryVectorGetPos + 1);
  REQUIRE(asmText.find(entryOptionSome, entryVectorGetPos) <
          afterEntryVectorGet);
  REQUIRE(asmText.find(mapCall) != std::string::npos);
}

TEST_CASE("map iteration preserves explicit loan generic after overload retry",
          "[generics][codegen][unordered_map][loan]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/map_iteration_loan_retry");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto output = dir / "main.s";
  std::ofstream ofs(source);
  ofs << R"(.needs <std>
import unordered_map from "Collections/unordered_map";

unique class Payload {
  int value = value;
  fn init(const int value) -> Self { return my; };
  fn read() -> int { return my.value; };
};

fn main() -> int {
  const let values = new unordered_map::<adr, Payload>();
  values.set("one", new Payload(1));
  const let guard = values.iterationGuard();
  foreach entry in values { return entry.value.read() - 1; };
  return 1;
};
)";
  ofs.close();

  const bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  std::ifstream generated(output);
  std::stringstream buffer;
  buffer << generated.rdbuf();
  const std::string asmText = buffer.str();
  fs::remove_all(dir);

  REQUIRE(result);
  const std::string entryVectorGet =
      "pub_Collections$Vector$vector__std__generic__start__Collections$"
      "unordered_map$u_map_entry__std__generic__start__"
      "adr__std__generic__separator__main$Payload__std__generic__end____std__"
      "generic__"
      "end___get_unlocked:";
  const auto entryVectorGetPos = asmText.find(entryVectorGet);
  REQUIRE(entryVectorGetPos != std::string::npos);
  const auto afterEntryVectorGet =
      asmText.find("\npub_", entryVectorGetPos + 1);
  REQUIRE(asmText.find("call\toption.Some_ovl3.__std__loan__Collections$"
                       "unordered_map$u_map_entry",
                       entryVectorGetPos) < afterEntryVectorGet);
}

TEST_CASE("map iteration preserves entry address for boxed union values",
          "[generics][codegen][unordered_map][loan][regression]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/map_iteration_boxed_union_loan");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto output = dir / "main.s";
  std::ofstream ofs(source);
  ofs << R"(.needs <std>
import unordered_map from "Collections/unordered_map";
import Box from "Memory";
import JSON from "JSON";
import {Null, Object} from "JSON" under json;
import uni_string from "uni_string";

fn main() -> int {
  let values = new unordered_map::<adr, Box::<JSON>>();
  values.set("one", new Box::<JSON>(json.Null()));
  const uni_string encoded = json.Object($values).stringify();
  return 0;
};
)";
  ofs.close();

  const bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  std::ifstream generated(output);
  std::stringstream buffer;
  buffer << generated.rdbuf();
  const std::string asmText = buffer.str();
  fs::remove_all(dir);

  REQUIRE(result);
  const std::string entryVectorGet =
      "pub_Collections$Vector$vector__std__generic__start__Collections$"
      "unordered_map$u_map_entry__std__generic__start__"
      "adr__std__generic__separator__Memory$Box__std__generic__start__JSON$"
      "JSON__std__"
      "generic__"
      "end____std__generic__end____std__generic__end___get_unlocked:";
  const auto entryVectorGetPos = asmText.find(entryVectorGet);
  REQUIRE(entryVectorGetPos != std::string::npos);
  const auto afterEntryVectorGet =
      asmText.find("\npub_", entryVectorGetPos + 1);
  REQUIRE(asmText.find("call\toption.Some_ovl3.__std__loan__Collections$"
                       "unordered_map$u_map_entry",
                       entryVectorGetPos) < afterEntryVectorGet);
  REQUIRE(
      asmText.find(
          "call\toption.Some.Collections$unordered_map$u_map_entry__std__"
          "generic__start__adr__std__"
          "generic__separator__Memory$Box__std__generic__start__JSON$JSON") ==
      std::string::npos);
}

TEST_CASE("primitive vector accessors return copied values",
          "[generics][codegen][vector][primitive]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/primitive_vector_accessors");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto output = dir / "main.s";
  std::ofstream(source) << R"(.needs <std>
import vector from "Collections/Vector";

fn isSecond(const adr value, * const adr args) -> bool {
  return value == "second";
};

fn main() -> int {
  const vector::<adr> values = [];
  values.push_back("first");
  values.push_back("second");
  const adr front = values.front().expect("missing front");
  const adr back = values.back().expect("missing back");
  const adr indexed = values(0).expect("missing index");
  const adr next = values.next().expect("missing next");
  const adr found = values.findFirst(isSecond).expect("missing match");
  if front == "first" & back == "second" & indexed == "first" &
      next == "first" & found == "second" { return 0; };
  return 1;
};
)";

  const bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  std::ifstream generated(output);
  std::stringstream buffer;
  buffer << generated.rdbuf();
  const std::string asmText = buffer.str();
  fs::remove_all(dir);

  REQUIRE(result);
  CHECK(asmText.find("option.Some_ovl3.adr") != std::string::npos);
  CHECK(asmText.find("option.Some_ovl3.__std__loan__adr") == std::string::npos);
}

TEST_CASE("generic dynamic classes emit lifecycle cleanup methods",
          "[generics][codegen][lifecycle]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/generic_lifecycle_methods");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "generic_lifecycle_methods.af";
  const auto output = dir / "generic_lifecycle_methods.s";
  std::ofstream ofs(source);
  ofs << ".needs <std>\n";
  ofs << "types(T)\n";
  ofs << "shared dynamic class Managed {\n";
  ofs << "    T value = value;\n";
  ofs << "    fn init(T value) -> Self { return my; };\n";
  ofs << "    fn get() -> Self { return my; };\n";
  ofs << "    void endScope() { delete my; };\n";
  ofs << "};\n";
  ofs << "fn main() -> int {\n";
  ofs << "    let value = new Managed::<int>(1);\n";
  ofs << "    return 0;\n";
  ofs << "};\n";
  ofs.close();

  const bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  std::ifstream generated(output);
  std::stringstream buffer;
  buffer << generated.rdbuf();
  const std::string asmText = buffer.str();
  fs::remove_all(dir);

  REQUIRE(result);
  REQUIRE(asmText.find("pub_generic_lifecycle_methods$Managed__std__generic__"
                       "start__int__std__generic__end___"
                       "endScope:") != std::string::npos);
}

TEST_CASE("generic argument inference does not consume an owned argument",
          "[generics][ownership][regression]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/generic_owned_argument_inference");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "generic_owned_argument_inference.af";
  const auto output = dir / "generic_owned_argument_inference.s";
  std::ofstream ofs(source);
  ofs << ".needs <std>\n";
  ofs << "import owned from \"Memory\";\n";
  ofs << "import {own} from \"Memory\" under box;\n";
  ofs << "unique class TableSchema {\n";
  ofs << "    int columns = columns;\n";
  ofs << "    fn init(int columns) -> Self { return my; };\n";
  ofs << "};\n";
  ofs << "fn main() -> int {\n";
  ofs << "    let schema = new TableSchema(3);\n";
  ofs << "    owned::<TableSchema> boxed = box.own($schema);\n";
  ofs << "    return 0;\n";
  ofs << "};\n";
  ofs.close();

  const bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  fs::remove_all(dir);

  REQUIRE(result);
}

TEST_CASE("flex type with task return can be declared in every position",
          "[generics][function-pointer][flex][task]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/flex_task_positions");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "flex_task_positions.af";
  const auto output = dir / "flex_task_positions.s";
  std::ofstream ofs(source);
  ofs << ".needs <std>\n";
  ofs << ".needs <Async.gs>\n";
  ofs << "import result from \"Utils/result\";\n";
  ofs << "fn makeResult(int v) -> local result::<int> {\n";
  ofs << "    return result::<int>->Ok(v);\n";
  ofs << "};\n";
  ofs << "async fn handle(int x, int y) -> local result::<int> {\n";
  ofs << "    const local let r = makeResult(x + y);\n";
  ofs << "    return $r;\n";
  ofs << "};\n";
  // The task<...> flex type appears as a contract field, as a
  // constructor parameter, and as a local inside an async function --
  // the three positions the async HTTP Endpoint needs.
  ofs << "shared class AsyncDispatcher {\n";
  ofs << "    contract {\n";
  ofs << "        const task<result::<int>><int, int> handler = $handler;\n";
  ofs << "    };\n";
  ofs << "    AsyncDispatcher init(const task<result::<int>><int, int> "
         "handler) {\n";
  ofs << "        return my;\n";
  ofs << "    };\n";
  ofs << "    async fn dispatch(int x, int y) -> result::<int> {\n";
  ofs << "        const task<result::<int>><int, int> h = my.handler;\n";
  ofs << "        return await h(x, y);\n";
  ofs << "    };\n";
  ofs << "};\n";
  ofs << "async fn main() -> int {\n";
  ofs << "    let d = new AsyncDispatcher(handle);\n";
  ofs << "    mutable result::<int> r;\n";
  ofs << "    r = await d.dispatch(20, 22);\n";
  ofs << "    if r.isOk() return 0;\n";
  ofs << "    return 1;\n";
  ofs << "};\n";
  ofs.close();

  const bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  fs::remove_all(dir);

  REQUIRE(result);
}

TEST_CASE("flex type with task return can be a plain parameter and local",
          "[generics][function-pointer][flex][task]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/flex_task_param_local");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "flex_task_param_local.af";
  const auto output = dir / "flex_task_param_local.s";
  std::ofstream ofs(source);
  ofs << ".needs <Async.gs>\n";
  ofs << "async fn work(int x) -> int { return x + 1; };\n";
  ofs << "fn apply(task<int><int> f, int x) -> int { return 0; };\n";
  ofs << "async fn run_it(int x) -> int {\n";
  ofs << "    const task<int><int> f = work;\n";
  ofs << "    return await f(x);\n";
  ofs << "};\n";
  ofs << "fn main() -> int { return apply(work, 1); };\n";
  ofs.close();

  const bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  fs::remove_all(dir);

  REQUIRE(result);
}

TEST_CASE("flex type can be used as a template argument with a task return",
          "[generics][function-pointer][flex][task]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/flex_task_template_argument");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "flex_task_template_argument.af";
  const auto output = dir / "flex_task_template_argument.s";
  std::ofstream ofs(source);
  ofs << ".needs <std>\n";
  ofs << "import vector from \"Collections/Vector\";\n";
  ofs << "async fn work(int x) -> int { return x + 1; };\n";
  ofs << "fn main() -> int {\n";
  ofs << "    vector::<task<int><int>> v = new vector::<task<int><int>>();\n";
  ofs << "    return 0;\n";
  ofs << "};\n";
  ofs.close();

  const bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  fs::remove_all(dir);

  REQUIRE(result);
}

TEST_CASE("flex type arguments and return type can be templated types",
          "[generics][function-pointer][flex]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/flex_templated_parts");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "flex_templated_parts.af";
  const auto output = dir / "flex_templated_parts.s";
  std::ofstream ofs(source);
  ofs << ".needs <std>\n";
  ofs << "import vector from \"Collections/Vector\";\n";
  ofs << "import result from \"Utils/result\";\n";
  ofs << "fn first(vector::<int> v) -> int { return 0; };\n";
  ofs << "fn applyVec(int<vector::<int>> f) -> int { return 0; };\n";
  ofs << "fn applyRes(result::<int><int> f) -> int { return 0; };\n";
  ofs << "fn main() -> int { return applyVec(first); };\n";
  ofs.close();

  const bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  fs::remove_all(dir);

  REQUIRE(result);
}

TEST_CASE("taking a generic async method address emits its body",
          "[generics][codegen][async]") {
  namespace fs = std::filesystem;
  const auto dir = fs::path("tmp/lazy_async_method_address");
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto source = dir / "main.af";
  const auto output = dir / "main.s";
  std::ofstream(source) << R"(
.needs <Async.gs>
types(T)
class Holder {
  mutable adr callback = NULL;
  async fn handle() -> int { return 7; };
  fn init() -> Self {
    my.callback = Self.handle;
    return my;
  };
};
fn main() -> int {
  local Holder::<int> holder = Holder::<int>();
  return 0;
};
)";
  const bool result =
      build(source.string(), output.string(), cfg::Mutability::Strict, false);
  std::ifstream generated(output);
  std::stringstream buffer;
  buffer << generated.rdbuf();
  const auto text = buffer.str();
  fs::remove_all(dir);

  REQUIRE(result);
  REQUIRE(text.find("pub_main$Holder__std__generic__start__int__std__generic__"
                    "end___handle:") != std::string::npos);
  REQUIRE(text.find("pub_main$Holder__std__generic__start__int__std__generic__"
                    "end_____af_async_body_handle:") != std::string::npos);
}
