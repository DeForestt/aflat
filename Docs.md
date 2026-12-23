# Documentation For AFlat Programming Language
## Design and safety model
AFlat is a low-level language that keeps manual control visible. It supports
pointer arithmetic, manual memory management, raw system calls, unsafe casts,
and C interop. These capabilities are not memory-safe by default.

The language also provides enforceable tools for reducing common ownership and
mutation errors. Ownership transfers are explicit, borrowed values can be
marked as loans, unique types cannot be copied freely, and mutability can be
configured per project. These checks improve the guarantees of code that uses
them, but they do not make arbitrary pointer or foreign-function code safe.
<br>

### Development Best Practices
* From the repository root, build with `cmake -S . -B build` and
  `cmake --build build -j2`.
* Rebuild every standard library with `bash ./rebuild-libs.sh` after compiler
  or standard library changes.
* Format C++ code using clang-format.
* Run `./bin/a.test` for compiler tests and `./bin/aflat test` for configured
  AFlat tests; `./bin/aflat run` runs the application.

## Types
### int
A 4 byte signed int
```js
int i = 0;
```
### float
A 4 byte floating point value
```js
float f = 0.3;
```
### long
An 8 byte signed integer
```js
long l = 12;
```
### short
A 2 byte integer
```js
short s = 1;
```
### bool
A 1 byte bool
```js
bool b = false;
```
### adr
An 8-byte untyped memory address on the supported x86-64 target.  In aflat, pointers point to any type so you can have a pointer to an int, a pointer to a float, and so on.  This is different from C where pointers point to a specific type.  This is done to allow for more flexibility in the language. Because of this, pointers in aflat are a bit dangerous. It is suggested to use boxing instead of pointers wherever possible.
```js
adr a = NULL;
```
### Sized integer types
The explicitly sized integer types name their width and signedness directly:

| Type | Width | Range |
|------|-------|-------|
| `i8` | 1 byte | -128..127 |
| `i16` | 2 bytes | -32768..32767 |
| `i32` | 4 bytes | -2147483648..2147483647 |
| `i64` | 8 bytes | -9223372036854775808..9223372036854775807 |
| `u8` | 1 byte | 0..255 |
| `u16` | 2 bytes | 0..65535 |
| `u32` | 4 bytes | 0..4294967295 |
| `u64` | 8 bytes | 0..18446744073709551615 |
| `isize` | pointer width (8 bytes on x86-64) | the range of `i64` on x86-64 |
| `usize` | pointer width (8 bytes on x86-64) | the range of `u64` on x86-64 |

The legacy names are aliases of the sized types and are interchangeable with them: `char` is `i8`, `byte` is `u8`, `short` is `i16`, `int` is `i32`, `long` is `i64`, and `adr` is `usize`. One nuance: an `adr` value is a pointer, not an integer, at conversion boundaries — see [Integer conversions](#integer-conversions).
```js
u32 count = 0;
i64 wide = #5000000000;
```
### generic
The generic type is essentially the same as the adr type, but it is used to indicate that the pointer is meant to point to some object. This is meant to be used with a function or class that needs to preform operations on any sort of reference type object. The generic type also suppresses implicit casting, which is useful when you want to make sure that the pointer is pointing to the correct type.
```js
generic g = NULL;
```

### object
The object type is like `any`, but it only accepts non-primitive values. Use it when a function or variable should work with references and user-defined types, while still rejecting numeric and boolean primitives.
```js
object o = NULL;
```

### type inference
Use `let` to infer an initializer's type. When numeric width matters, declare
`int`, `short`, or `long` explicitly; an unsuffixed integer literal has the
compiler's numeric-literal type until a context selects its representation.
Inference also does not request a conversion to some other object type.

```js
let i = "hello"; // this will assign an adr to i
```

## Integer conversions

A value of one integer type becomes a value of another only when the
conversion cannot lose information, unless the programmer explicitly
asks for a checked or wrapping conversion. The compiler never guesses:
a conversion that could change the value is rejected at compile time
with a diagnostic naming both types, both ranges, and the explicit
forms that remain available.

### The classification

Every integer-to-integer conversion is classified by range containment:

- **Identity** — the two types have the same range (alias pairs such as
  `int` and `i32` included). No code is emitted.
- **Lossless** — the destination's range covers the source's range
  (`i32` to `i64`, `u32` to `i64`, `u8` to `i16`). The conversion is
  implicit everywhere and emits a real sign or zero extension, so the
  value arrives exactly: an `int` holding -5 declared or assigned into
  a `long` arrives as -5.
- **Checked-required** — some source values are unrepresentable in the
  destination: narrowing (`i64` to `i32`), sign changes (`i32` to
  `u32`, `i32` to `usize` — a wider destination does not help, because
  `usize` cannot hold negative values), and `u64` to `i64`. Implicit
  use is a compile-time error; use an explicit conversion (below).

The classification applies uniformly at every value boundary:
declarations, assignments, function call arguments, return values,
and the payloads of `option`/`result` wrappers (which convert at the
wrapper call's argument boundary). Overload resolution consults the
same classification, so a lossless-convertible argument matches a
parameter it previously could not.

### Literals

A literal is judged by its value, not by a default type: a literal
bound for an integer destination is accepted exactly when the value
fits the destination, at the exact bounds and rejected one past them,
including a negative literal bound for an unsigned type. A `#` long
literal bound for a 64-bit destination is bit-preserving and always
fits there. A decimal literal above the signed 64-bit range is a
compile error. A bare `let` keeps the `i32` default, so a literal
outside that range without a destination type is diagnosed instead of
silently changing width:

```js
const byte b = 200;   // ok
const byte c = 300;   // error: integer literal 300 does not fit in byte (u8) (range 0..255)
const u32 u = -1;     // error: integer literal -1 does not fit in u32 (range 0..4294967295)
let x = 5000000000;   // error: does not fit in i32; use a # literal or an i64 destination
```

### Mixed expressions: the common type

A binary arithmetic or comparison operation whose operands are both
integers runs at the **common type**: the smallest integer type whose
range covers both operands' ranges, preferring an operand's own type
when it covers, and the fixed-width name on range-identical pairs.
The result depends only on the pair of types, never on operand order.
A literal operand participates by its value.

| Operands | Common type |
|----------|-------------|
| `i32`, `u32` | `i64` |
| `i8`, `u8` | `i16` |
| `i16`, `u16` | `i32` |
| `u32`, `i64` | `i64` |
| `u32`, `usize` | `usize` |
| `i64`, `isize` | `i64` |
| `u64`, `u32` | `u64` |
| literal `-1`, `u32` | `i64` |
| `i64`, `u64` | none — compile-time diagnostic |
| `isize`, `usize` | none — compile-time diagnostic |
| `i64`, `usize` | none — compile-time diagnostic |

Both operands are converted to the common width, the operation runs
with the common type's signedness (comparisons included — `-1` as an
`i32` is less than every `u32`, and a `u64` compared against `-1` is a
diagnostic, not a silent reinterpretation), and the result carries the
common type. Division and modulo follow the same rule, and `%` yields
the common type. Shifts are the one documented exception: `<<` and
`>>` keep the left operand's type as the result type, the shift amount
may be any integer type, and `>>` is arithmetic exactly when the left
operand is signed.

### Explicit conversions: `as` and `as wrap`

The postfix `as` converts a value explicitly, following any primary
expression:

```js
checkedValue as u32        // checked conversion
checkedValue as wrap u32   // wrapping conversion
```

- A conversion that is identity or lossless evaluates to the plain
  converted value.
- A checked-required conversion evaluates to a `result::<T>`: `Ok`
  with the converted value when the runtime value is in range, or
  `Err` with an `Error` naming the value, both types, and the
  destination range when it is not:

  ```
  checked conversion failed: value -10 of type i32 is out of range for type u32 (range 0..4294967295)
  ```

  It composes with the usual `result` machinery — `match`, `unwrap`,
  `expect`, and `!` bubbling.
- A constant operand is judged at compile time: out of range is a
  diagnostic (`checked conversion of constant -10 from i32 to u32
  always fails`), in range is a plain constant.
- `as wrap` always evaluates to the plain value at the destination
  width: widened by the source's signedness, narrowed by taking the
  low bits. It never fails and never produces a `result`. Use it only
  when wrapping is the intent.

### `adr` is a pointer

`adr` and `usize` are one canonical type, but an `adr`-typed value is
a pointer, not an integer, at conversion boundaries: it keeps the
pointer rules it has always had. `adr` ± integer is pointer arithmetic
with the result typed `adr`, comparisons against `NULL` keep their
special handling, and `as` on an `adr` operand is still a dereference
read at the target type's width (`ptr as char` reads a `char` through
`ptr`). Only the `usize` spelling is the integer face of the alias.
`NULL` arithmetic (for example `NULL + seconds`) is likewise outside
the integer rules and unchanged.

### Diagnostics

Conversion diagnostics share one shape — source, destination, reason,
remedy:

```
cannot implicitly convert int (i32) to usize: usize cannot represent negative int (i32) values (int (i32) range -2147483648..2147483647, usize range 0..18446744073709551615). Use a checked conversion (`value as usize`) if the value is known to fit, or `as wrap` if wrapping is intended.
integer literal 300 does not fit in byte (u8) (range 0..255)
no integer type can represent every value of both i64 and u64; convert one operand explicitly (a checked `as` conversion or `as wrap`) before the operation
checked conversion of constant -10 from i32 to u32 always fails: -10 is outside the range of u32 (0..4294967295)
```

### Migration guide

Patterns the rules now reject, and their replacements:

1. **A signed value bound for `usize`** (or any checked-required
   destination):

   ```js
   const int n = 5;
   const usize m = n;            // rejected
   const usize m = (n as usize).expect("n is non-negative");
   ```

2. **Comparing an unsigned value against a negative literal:**

   ```js
   if (u < -1) { /* rejected: no common type */ }
   if (u == (maxU32 as u64)) { /* convert one side explicitly */ }
   ```

3. **An oversized literal in a narrow type:**

   ```js
   const byte b = 300;           // rejected
   const byte b = 300 as wrap byte;  // if wrapping is intended
   const u16 b = 300;            // or use a type that fits
   ```

4. **Mixing `i64` and `u64` in one expression:**

   ```js
   const i64 total = a + b;      // rejected: no common type
   const i64 total = a + (b as i64).expect("b fits");
   ```

One historical idiom deserves a note: `0 + x` used to compute at `int`
width because the left operand was a literal, and code in the standard
library used it to truncate a wider value into an `int`. Under the
common-type rule the compound takes the wider type, so those sites now
say what they mean — the library's `files` and `strings` modules use a
small `truncateToInt` helper (a raw read of the value's low bytes, the
same pointer-cast read as `ascii`) at the former `0 +` sites, and
`as wrap` is the spelling to prefer in new code.

## Template error messages

When code generation fails inside a generic class or function
instantiation, the diagnostic is reported against the file the template
was **defined** in — not the file that instantiated it — and shows:

1. the definition file and line, with the template's own source;
2. an `instantiated source` rendering of the same source with each
   template parameter replaced by the concrete type of the failing
   instantiation;
3. the instantiation site as a `generation site` note. For nested
   generics the notes form a chain, innermost instantiation first.

```aflat
// defs.af
types(T)
class Sizer {
    usize type_size = T as wrap usize;
    fn init() -> Self { return my; };
};

// main.af
import Sizer from "./defs";
fn main() -> int {
    let s = new Sizer::<int>();
    return 0;
};
```

The failing cast operand is the template parameter itself, so this
reports:

```
error: defs.af:3: in class Sizer<int>: in function init: variable not found T
 --> defs.af:3
    3 |     usize type_size = T as wrap usize;

instantiated as template `Sizer` with types `int`:
error: defs.af:3: instantiated source
 --> defs.af:3
    3 |     usize type_size = int as wrap usize;

generated from template `Sizer` with types `int`:
error: main.af:4: generation site
 --> main.af:4
    4 |     let s = new Sizer::<int>();
```

The substituted rendering is a textual substitution of the parameter
names in the definition source — the template's own formatting is
preserved. Errors that do not involve a template are reported exactly
as before, with no instantiation notes.

## User Defined Types...
Class and union values are addressed through an 8-byte reference on x86-64.
Their object storage may be on the heap or stack; `unique` controls ownership,
not pointer width. See [local storage](Ownership.md#heap-and-stack-construction).
```js
Type a = new Type();
```
A user defined type can be cast to and from an adr, generic, or object... be careful! This is not type safe!
```js
adr b = NULL;
Type a = b;
```

You will see more about this in the class section.
## Functions

### Syntax
Functions in AFlat are now defined with the following syntax:

```c
fn <function name>(<arguments>) -> <return type> {
    <function body>
};
```

- The `fn` keyword is now used to define functions.
- Return types are optional; if omitted, they are inferred where possible.
- If a function has an optional return type (denoted with `?`), it is sugar for
  returning `option<T>`.
- Prefix the return type with `immutable` to indicate the value must be bound to
  an immutable symbol by the caller, or with `loan` to signal that ownership is
  not transferred by the return value. The modifiers may be combined when both
  constraints apply.
- Prefixing a parameter with `?` accepts a raw value or an omitted zero/NULL
  argument. The callee wraps it in a local `option::<T>` at entry.
- Bare `T?` return values use the null-probing wrapper: zero/NULL becomes `None`,
  other values become `Some`. `return;` yields `None`. Return an explicit
  `Some(0)` when zero must remain a present value.
- `-> local T`, `-> local T?`, and `-> local T!` return through caller-provided
  stack storage. Ordinary `T?` and `T!` return heap wrappers.
- If a function does not return a value with the `return` keyword, a return statement with no value is implied. In the case of `option`, `return;` will return `None()`.
- Functions pass their first six integer/pointer arguments in registers and
  additional arguments in eight-byte stack slots.
- **The old syntax is still supported for backwards compatibility.**

#### Example:
```js
fn add(int a, int b) -> int {
    return a + b;
};
```

#### Optional Arguments
- **`*` (Defaulted argument):** Omitted input is zero/NULL; no option is created.
- **`?` (Optional argument):** The caller supplies raw `T` or omits a trailing
  argument. The function binds it as a local `option::<T>`; zero/NULL means
  `None`. This wrapper does not allocate even without an explicit `local`.
- Payload storage and ownership still follow the parameter declaration:
  `?const T &&value` consumes a heap payload, `?const local T &&value` consumes
  a stack payload. Neither choice makes the wrapper a heap allocation.
- Return that wrapper through a compatible local return, or construct a separate
  heap option. Returning it directly as a heap-owned option is rejected.

Example:
```js
fn add(int a, *int b) -> int {
    return a + b; // b defaults to 0 if not provided
};

fn maybeDivide(int a, ?int b) -> int? {
    match b {
        Some(x) => return a / x,
        None() => return
    };
};
```

### Function & Method Overloading
AFlat lets you declare multiple functions with the same name as long as their
parameter lists differ. At the call site the compiler selects the first
candidate whose parameter types (after any implicit conversions) match the
arguments. When a match fails, the compiler falls back to the next available
overload before reporting an error.

This mechanism applies equally to free functions and class/struct methods, so
member APIs can expose type-specialised implementations without manual
dispatchers.

```aflat
import string from "String";
import {print} from "String" under str;

fn log(int value) -> void {
    str.print(`int: {value}\n`);
};

fn log(string value) -> void {
    str.print(`string: {value}\n`);
};

class Tricky {
    fn log(int value) -> void {
        str.print(`member int: {value}\n`);
    };

    fn log(string value) -> void {
        str.print(`member string: {value}\n`);
    };
};

fn demo() {
    log(5);          // picks log(int)
    log(`hello`);    // picks log(string)

    let logger = new Tricky();
    logger.log(5);     // resolves to Tricky::log(int)
    logger.log(`hi`);  // resolves to Tricky::log(string)
};
```

> ℹ️ When an overload requires an implicit conversion (e.g., via a
> `__from__Type` helper), that conversion is attempted before the compiler
> considers the next overload.

Overloads can also differ in return storage: `-> T` versus `-> local T`.
A local binding, local-return context, or local parameter selects the local
version. Ordinary contexts prefer the regular version when both exist.
See [the ownership guide](Ownership.md#options-results-and-borrowed-payloads).

### The `main` Function
The `main` function is the entry point for AFlat programs. It can optionally take `argc` and `argv` for command-line arguments.

```js
fn main(int argc, adr argv) -> int {
    // do stuff
    return 0;
};
```

It can also be defined without parameters if command-line arguments are not needed:
```js
fn main() -> int {
    // do stuff
    return 0;
};
```

### Function Pointers
The name of a function without parentheses returns a pointer to the function, allowing functions to be passed as arguments.

```js
fn add(int a, int b) -> int {
    return a + b;
};

fn main() -> int {
    adr foo = add;
    int i = foo(1, 2);
    return 0;
};
```

### Calling Functions
Functions are called using the following syntax:
```c
<function name>(<arguments>);
```
- The AFlat compiler checks argument count and types for function calls, but not for function pointers.
- Function pointers can be called using the same syntax.

Example:
```js
fn add(int a, int b) -> int {
    return a + b;
};

fn main() -> int {
    int i = add(1, 2);
    return 0;
};
```

### Anonymous Functions
Anonymous functions allow defining functions inline without a name. The syntax follows:
```js
[<parameters>] => {
    <function body>
};
```
- Type inference is **not** performed on anonymous functions; they assume the developer knows the expected return type.

Example:
```js
fn main() -> int {
    adr add = [int a, int b] => {
        return a + b;
    };

    int i = add(1, 2);
    return 0;
};
```

### Function Access
Functions at the global scope can have different access levels:
- **Public** (default) – Globally accessible.
- **Private** – Accessible only within the module.
- **Export** – Explicitly imported for use in another module to avoid conflicts.

### Async functions and tasks

AFlat has native task-based asynchronous functions. Prefix `fn` with `async`:

```aflat
async fn compute() -> int {
    yield;
    return 42;
};
```

Calling an async function creates a task instead of executing its body
immediately. If `compute` returns `int`, `compute()` conceptually returns
`task<int>`.

There are four ways to start or consume a task:

| Form | Where it is used | Result |
| --- | --- | --- |
| `await compute()` | Inside `async fn` | Suspends the current task and produces `int`. |
| `spawn compute()` | Sync or async code | Schedules work and returns `task<int>`. |
| `run compute()` | Synchronous code | Blocks the calling thread and produces `int`. |
| `detach compute()` | Sync or async code | Schedules fire-and-forget work. |

Creating a bare task is lazy:

```aflat
const let pending = compute(); // not running yet
const int value = run pending; // schedules and waits
```

#### Await

`await` is only valid inside an async function:

```aflat
async fn child() -> int {
    return 21;
};

async fn parent() -> int {
    const int value = await child();
    return value * 2;
};
```

The current task's locals live in a per-task frame that is allocated when the
task starts and never moves, so locals keep their values -- and their
addresses -- while the child runs and after it completes. Awaiting a
previously spawned task is also valid:

```aflat
async fn parent() -> int {
    const let childTask = spawn child();
    yield;
    return await childTask;
};
```

#### Run and async main

Use `run` to cross from synchronous code into async code:

```aflat
fn main() -> int {
    const int value = run child();
    return 0;
};
```

`run` is rejected inside an async function because it blocks the calling
thread. Use `await` there. A program may instead define an async entry point:

```aflat
async fn main() -> int {
    const int value = await child();
    return 0;
};
```

Async `main` is automatically run to completion and cannot take arguments.

#### Spawn, cancel, and detach

`spawn` starts concurrent work while retaining a task handle:

```aflat
async fn coordinator() -> int {
    const let first = spawn child();
    const let second = spawn child();
    return (await first) + (await second);
};
```

Cancellation is requested with a statement:

```aflat
const let worker = spawn backgroundWork();
cancel worker;
```

Cancellation is cooperative. A running task observes it at its next suspension
point. It is a runtime terminal state, not a `result` error value.

Use `detach` only when no result or completion signal is needed:

```aflat
detach writeAuditEntry();
```

Values and buffers captured by spawned or detached work must remain alive until
the task finishes.

#### Yield and pause

`yield` voluntarily returns the current async task to the scheduler queue:

```aflat
async fn processItems(vector::<Item> items) -> void {
    foreach item in items {
        process(item);
        yield;
    };
};
```

`pause` suspends for a native or external event that will wake the task. The
built-in timer demonstrates the pattern:

```aflat
.needs <Async>

async fn delay(const int milliseconds) -> void {
    pause beginTimer(milliseconds);
    return;
};
```

Application code should normally await a standard async API rather than use
`pause` directly.

#### Moving blocking work off the scheduler

An `async fn` normally runs cooperatively on the task scheduler. Declaring a
function `async` does not by itself move blocking or CPU-heavy work to another
thread. Use the `concurrency` helpers when an ordinary function pointer must run
on a native worker:

```aflat
import string from "String";
import {async_thread, async_thread_disposable} from "concurrency" under task;

fn calculate(const int value) -> int {
    return value * 2;
};

fn encode(const int value) -> string {
    return `value-{value}`;
};

fn disposeEncoded(const string value) -> int {
    delete value;
    return 0;
};

async fn performWork() -> int {
    const int number = await task.async_thread::<int>(calculate, 21);

    // Trusted owned result: no cancellation cleanup is installed.
    const string trusted = await task.async_thread::<string>(encode, number);

    // Cancellation-safe owned result: the disposer handles an orphaned value.
    const string guarded = await task.async_thread_disposable::<string>(
        encode, disposeEncoded, number);

    delete trusted;
    delete guarded;
    return number;
};
```

`async_thread::<T>` selects primitive and non-primitive implementations with
`when` clauses. For a non-primitive result, use it only when the task is
guaranteed to observe and own the returned value. Use
`async_thread_disposable::<T>` when cancellation could leave the worker's
result without a receiver. Its disposer runs only for such an orphaned result,
not after a successful `await`.

Cancellation does not forcibly terminate a callback already executing on a
worker thread. Callback arguments must remain alive until it finishes, and
shared application data must be synchronized. `async_thread` accepts up to five
forwarded arguments; the disposable form accepts up to four.

#### Async errors

Async and result types compose. An `async fn load() -> string!` call produces a
`task<result<string>>`. `await` removes the task layer; `!` or `match` then
handles the result layer:

```aflat
async fn useValue() -> string! {
    const let loaded = await load();
    const string value = loaded!;
    return value;
};
```

#### Current restrictions

- At most six integer/address arguments may be captured. A method receiver uses
  one slot.
- Float arguments and float return values are not supported yet.
- `await`, `yield`, and `pause` require an async function.
- `run` is not allowed inside an async function.
- Scheduling is cooperative; blocking I/O or CPU loops without `yield` stop
  other async tasks from progressing unless moved to
  `concurrency.async_thread`.
- `async_thread` forwards at most five callback arguments; its disposable form
  forwards at most four.

See [Asynchronous Programming in AFlat](Async.md) for the complete guide,
including async file I/O, ownership, custom wakeups, troubleshooting, and more
examples.

### Function Decorators

A function decorator receives a function pointer followed by the decorated
function's argument. The call uses the wrapper's return value. Define custom
wrappers in a module and import them under a namespace.

For example, put this in `Decorators.af` beside `main.af`:

```aflat
export fn twice(const adr callback, const any argument) -> int {
    const int value = callback(argument);
    return value * 2;
};
```

Then use it in `main.af`:

```aflat
.needs <std>
import {twice} from "./Decorators" under wrap;

fn answer(const int value) -> int : wrap.twice {
    return value + 1;
};

fn main() -> int {
    return answer(20) - 42;
};
```

Add `Decorators.af` to the project's dependency modules when linking. The
same-module, unqualified decorator path currently stalls compilation for this
example; the namespaced form above avoids that unresolved compiler limitation.
Class decorators capture a method receiver as well; see
[Class Decorators](#class-decorators).

## Statements

### Declarations
Declarations are used to define variables.  They are used to define variables and functions.
```bnf
<declaration> ::= <type> <identifier>;
```
### Declare and assign
```bnf
<declaration> ::= <type or let> <identifier> = <expression>;
```
### Assign
```bnf
<assignment> ::= <identifier> = <expression>;
```
### Store
```bnf
<load> ::= <identifier> =: <expression>;
```
Stores the value of an expression into the address pointed to by an identifier.
### Return
```bnf
<return> ::= return <expression>;
```
### reference
```bnf
<reference> ::= ?<identifier>;
```
Returns the address of the variable

### import
```bnf
<import> ::= import <item>, <item> from "path" [under <ident>]

<item>   ::= {<function>, <function>}
           | <Class>
           | *
```
Import functions or classes from modules;
## Expressions
### Int Literal
```bnf
<int literal> ::= *<int>
```
eg: `123`
### Float Literal
```bnf
<float literal> ::= *<int>.*<int>
```
eg: `123.456`
### String Literal
```bnf
<string literal> ::= "*<char>"
```
eg: `"hello"`
The string literal returns an adr. like a char * in C.

### Not expr
```bnf
<not Expr> ::= !<expr>
```
eg: `!(a == b)`

### Char Literal
```bnf
<char literal> ::= '<char>'
```
eg: `'a'`


### Identifier
```bnf
<identifier> ::= *<char>
```
eg: `foo`

### Compound Expression
```bnf
<compound expression> ::= <expression> <operator> <expression>
```
eg: `1 + 2 * 3`

### Parenthetical Expression
```bnf
<parenthetical expression> ::= ( <expression> )
```
eg: `(1 + 2) * 3`

This can be used to override the order of operations.

### Function Call
```bnf
<function call> ::= <identifier> ( <arguments> )
```
eg: `foo(1, 2)`

### Lambda Expression
```bnf
<lambda expression> ::= [<parameters>]=>{<function body>}
```
eg: `[int a, int b]=>{return a + b;}`

### Reference
```bnf
<reference> ::= ?<identifier>
```
eg: `?foo`
Returns the address of the identifier.

### Dereference
```bnf
<dereference> ::= <identifier> as <type>
```
eg: `foo as int`
When the identifier holds an `adr`, returns the value stored at the address, read at the type specified. When the identifier holds an integer, `as` is instead the explicit conversion described in [Integer conversions](#integer-conversions) — the value itself is converted, and nothing is read through it. The postfix form `expr as Type` (and `expr as wrap Type`) applies the same conversion after any primary expression.

### Variable
```bnf
<variable> ::= <identifier>
```
eg: `foo`

### New
```bnf
<new> ::= new <type> ( <arguments> )
```
eg: `new OBJECT(1, 2)`
Dynamically allocates memory for an object of the specified type and calls the constructor with the arguments passed.  The parenthesis are optional. The type must be a class. The constructor must be a function with the name `init`.  The value returned is the address of the object.
## Control Flow
### Notes
Note that currly braces are optional when the body is a singal statment;
### If Statements
If statements are used to execute code based on a condition.  The syntax is:
```c
if <expression> {
    <code to execute if condition is true>
};
```
- The condition is evaluated before the code is executed.  If the condition is true, the code is executed. Condition must be a bool

- Boolean conditional operators are
    - `==`
    - `!=`
    - `>`
    - `>=`
    - `<`
    - `<=`


- Logical operators are.  all logical operators are handled operators aflat does not have logical operators, the bitwise operators are used instead.
    - | or
    - & and
    - ^ xor

if statements can be used with else statements.  The syntax is:
```c
if <expr> {
    <code to execute if condition is true>
}else{
    <code to execute if condition is false>
};
```
### While Loops
While loops are used to execute code while a condition is true.  The syntax is:
```c
while <expr> {
    <code to execute>
};
```
### For Loops
For loops are used to execute code a set number of times.  The syntax is:
```c
for <initializer> <boolean expr> <iterator>{
    <body>
};
```

example:
```aflat
.needs <std>
import {printInt} from "io" under io;

fn main() -> int {
    for int i = 0; i < 10; i = i + 1 {
        io.printInt(i);
    };
    return 0;
};
```

### Foreach Loops
`foreach` iterates over any object that implements `next()`. A synchronous
`next()` returns `option`. An `async fn next()` returns `task<option>` and is
automatically awaited when plain `foreach` appears inside an async function.
Inside a synchronous function, consuming an async iterator requires explicit
`async foreach`, which runs each item task to completion. Both forms bind each
yielded value to an identifier and execute the body until `None` is returned.
The syntax is:

```c
foreach <ident> in <iterator> {
    <body>
};

async foreach <ident> in <async iterator> {
    <body>
};
```

Example:

```c
let nums = [1, 2, 3];
foreach n in nums {
    printInt(n);
};
```

### Match Statements
`match` inspects a union and executes one arm based on the active alias. Each
arm specifies an alias and may bind the alias payload to a variable. The result
of the chosen arm becomes the value of the entire statement.

```c
match <union expr> {
    Alias1(x) => {
        // use x
    },
    Alias2 => {
        // handle Alias2 which has no payload
    }
};
```

All aliases of the union must be accounted for or a compile-time error is
emitted. Because `match` is an expression, it can be directly returned or stored
in a variable.

### List Literals
AFlat provides bracket syntax to construct a `vector` from values. The type of
the resulting list is inferred from the first element or from the assignment
target.

```c
let names = ["Tom", "Sue", "Bob"];
vector::<int> numbers = [1, 2, 3];
```

Empty lists require an explicit target type:

```c
vector::<string> words = [];
```

The literal expands to creating a `vector` instance and pushing each element in
order.

Vector lookup, iteration, search, and pop methods return `local option` values.
The option wrapper and the operation's lock guard use stack storage. Primitive
and borrowed-element lookups do not allocate; copying an owned payload and
expanding the vector's buffer may still allocate. Functions that forward these
options must also declare a local return:

```c
fn first(const vector::<int> values) -> local option::<int> {
    return values.front();
};
```

New Vector operations should keep temporary wrappers and guards local and avoid
allocating inside element-processing loops. Object sorting reuses one scratch
buffer across all swaps.

### Map Literals

Brace literals with key/value pairs create an `unordered_map` by default. Import
the map class and let the compiler infer its key and value types from the first
entry, or provide an explicit type:

```aflat
import unordered_map from "Collections/unordered_map";

let scores = {"Ada": 10, "Lin": 20}; // unordered_map::<adr, int>
unordered_map::<adr, int> empty = {};

fn accessors() {
    return {
        "get": fn(const int value) { return value; },
        "set": fn(const int a, const int b) { return a + b; }
    };
}; // returns unordered_map::<adr, adr>
```

Lambda and function-pointer entries infer as `adr`, allowing callbacks with
different signatures in the same map. Other entries must be compatible with the
inferred key and value types. Entries are evaluated once, in source order.
An empty literal needs an explicit map type because it has no entries to infer
from. A declared `unordered_map::<K, V>` type takes precedence over inference.

The legacy `Map` remains available through `import Map from "Utils/Map"`.
Explicit `Map` declarations and `new Map()` retain their existing behavior.

## Classes
Classes in aflat are effectively structs that can implement functions and support encapsulation and rudimentary inheritance.  The syntax is:
```js
class <class name> signs <parent class>{
    <contract>
    <class variable declarations>
    <class functions>
};
```
### Class Functions
Class functions are functions that are declared with the following syntax:
```js
class <class name>{
    <return type> <function name>([<paramiters>]); // this is the function declaration it can be defined
                                                   //with the regular 
                                                   // function syntax. Or it can be defined outside of the class via function
                                                   // scoping. 
};
``` 
- Function scoping allows functions to be defined outside of the class.  This is useful for separating implementation from declaration. syntax:
```js
// scoped function
<return type> <function name>@<class name>([<paramiters>]){
    <function body>
};
```
- A class function automaticly creates a pointer to the object that called it.  It is stored in the my variable.  This is useful for functions that need to access the class variables.

### Safe methods
Use the `safe` keyword on a class method when it does not modify `my`. Only
`safe` methods may be invoked on an `immutable` instance. Attempting to call a
non-safe method on an immutable object is a compile-time error.

```aflat
class Counter {
    mutable int value = 0;

    safe fn get() -> int {
        return my.value;
    };

    fn inc() -> void {
        my.value = my.value + 1;
    };
};

fn main() -> int {
    immutable Counter c = new Counter();
    c.inc();      // error: cannot call non-safe method on immutable object
    return c.get(); // ok
};
```

### Constructor
the constructor is a special function that is called when an object is created. The constructor must have the name `init`.  The syntax is:
```js
class <class name>{
    <class name> init([<paramiters>]) {
        <function body>
        return my; // if my is not returned, the compiler wil assume that the constructor returns the address of the object (my).
    };
};
```
### Class fields
Class fields are variables that are declared in the class definition.  They can be accessed from within the class by using the `my` reference.  The syntax is:
```js
class <class name>{
    <mutability> <acess modifier> <type> <field name> = <initial value>;
};
```
#### access modifiers
If an initial value is specified, an assignment is added to the top of the constructor.

The access modifier is used to determine the visibility of the field.  The following are valid access modifiers:
    - `public` : the field is visible to all classes.
    - `private` : the field is visible only to the class that defines it.

### Class Decorators

A class decorator stores a function pointer and, for a decorated method, its
receiver capture. Keep the receiver alive while invoking the stored callback.

The compiler creates the decorator as a `local` field embedded in the containing
object and constructs it directly in that storage. The decorator itself requires
no separate heap allocation or temporary heap wrapper. This applies to generic
decorators as well. If the containing object is on the stack, its decorator is
also on the stack; if the containing object is on the heap, the decorator occupies
part of that same allocation. Cleanup follows the normal `local` field lifecycle.
A decorator's constructor may still allocate resources of its own.

The compiler passes the decorated method's function pointer and receiver to the
decorator constructor, followed by any explicit decorator arguments:

```aflat
.needs <std>
import {print} from "io" under io;

class Decorator {
    adr callback = callback;
    adr receiver = receiver;

    fn init(const adr callback, *const any receiver) -> Self { return my; };
    fn runFoo() -> int {
        const adr callback = my.callback;
        return callback(my.receiver);
    };
};

class HasDecoratedFunction {
    fn decorated() -> int : Decorator {
        io.print("decorated\n");
        return 0;
    };
    fn init() -> Self { return my; };
};

fn main() -> int {
    const let object = new HasDecoratedFunction();
    return object.decorated.runFoo();
};
```

`decorated` is a `local Decorator` field containing a callback. Invoke it through
`object.decorated.runFoo()`.

## Contracts
Contracts are used to create OO interfaces. The allows classes that sign them to behave as the parent class.  The syntax is:
```js
contract {
    <contract var declarations>
};
```
the contract veriables are automatically included in any class that signs the contract.
signing a contract is done with the following syntax:
```js
class <class name> signs <contract name>{
    <contract var declarations>
    <class functions>
};
```
Here is an example of the intended use of a contract:
```js
.needs <std>

import {print} from "io" under io;


class IWorker{
    contract {
        mutable adr work = fn () -> int {
            io.print("Generic worker working...\n");
            return 0;
        };
    };
    fn init() -> Self { return my; };
};

class Plumber signs IWorker{
    // the init function should be the first function called to bootstrap the class
    fn init() -> Self {
        my.work = fn () -> int { // this is the implementation of the work function as defined in the contract.  It can also be done using
                        // function pointer
            io.print("Plumber: I am tightening the pipes\n");
            return 0;
        };
        return my;
    };

    int getClients(){
        io.print("Plumber: I am getting clients\n");
    };
};

class Carpenter signs IWorker{
    // the init function should be the first function called to bootstrap the class
    fn init() -> Self {
        my.work = fn () -> int { // this is the implementation of the work function as defined in the contract.  It can also be done using
                        // function pointer
            io.print("Carpenter: I am building a house\n");
            return 0;
        };
        return my;
    };

    int buyTools(){
        io.print("Carpenter: I am buying tools\n");
    };
};

int doWork(IWorker worker){
    worker.work();
};

int main(){
    Plumber plumber = Plumber();
    Carpenter carpenter = Carpenter();
    IWorker generic = IWorker();

    plumber.getClients();
    carpenter.buyTools();

    plumber.work();
    carpenter.work();
    generic.work();

    doWork(plumber);
    doWork(carpenter);
    doWork(generic);
    return 0;
};
```
output:
```
Plumber: I am getting clients
Carpenter: I am buying tools
Plumber: I am tightening the pipes
Carpenter: I am building a house
Generic worker working...
Plumber: I am tightening the pipes
Carpenter: I am building a house
Generic worker working...
```

- Keep in mind that when calling function pointer that are a part of a class, the first parameter is the pointer to the object. The function can be created with a variable named my or self.

### Class Modifiers
The currently implemented class modifiers include `safe`, `dynamic`,
`pedantic`, `unique`, and `shared`.

#### safe
A safe class cannot be passed as an argument to a function or returned from a function as an l value.  This is useful for keeping track of object ownership.  The syntax is:
```js
safe class <class name> signs <parent class>{
    <contract>
    <class variable declarations>
    <class functions>
};
```
When a class defines `fn __class_accessor__()`, reading an object implicitly calls
that method. This applies to both safe and non-safe classes. On safe classes,
`get()` is used as a fallback only when `__class_accessor__()` is absent;
`get()` on a non-safe class remains an ordinary method.

An accessor may return any type, including a primitive or a different class; it
does not need to return `Self`. It should declare zero explicit arguments. The
compiler warns if `__class_accessor__` declares any arguments (including optional
ones), since implicit calls supply none. Explicit method calls and the `my`
receiver retain their usual behavior.

When any class defines `_set(value)`,
assignment to an existing object calls that method: `object = value` invokes
`object._set(value)`. This includes `local` fields created by class decorators
and applies to both unique and shared classes. For example, `model.id = 42`
invokes the decorator's `_set(42)` while reading `model.id` invokes its accessor.
No accessor is required for implicit setter calls. Object construction and
declared field initializers initialize storage directly; they do not invoke `_set`.

#### dynamic
A dynamic class MUST be instantiated on the heap with the new keyword.  If implicit casting is used, it will default to declaring on the heap. The syntax is:

```js
dynamic class <class name> signs <parent class>{
    <contract>
    <class variable declarations>
    <class functions>
};
```

#### unique, shared, and pedantic

Classes and unions are unique by default. `unique class` explicitly states
that default; an explicit `__copy__` can produce an independent owner.
`shared class` opts into the custom `endScope` lifecycle. It does not supply
reference counting or make mutable state thread-safe. `pedantic class` enables stricter semantic checking.

#### sink methods

Prefix a class method with `sink` to consume its receiver. A sink method must
be called with an owned receiver and invalidates that receiver after the call.
Sell a named receiver explicitly: `$owner.release()`. Owned temporaries can
select sink overloads directly; ordinary methods borrow their receiver.
This is useful for APIs such as `release` and move-based container operations.

### The object life cycle
When an object is created, the following steps are taken:
1. The object is allocated on the heap or the stack depending on if new was used.
2. The init function is called if present. (All initial value assignments are prepended onto the init function)

An owned unique class or union runs `del` at scope exit, including generated
cleanup of owned fields or the active payload. Heap objects are then freed;
stack objects run cleanup without freeing their stack address. Transferred or
returned objects are excluded from the old owner's cleanup.

Shared classes use their `endScope` hook when present. `delete value;` requests
early destruction. Borrowed references do not become owners just because they
are assigned to a local variable. See [Ownership.md](Ownership.md).

## Templates
Templates allow classes and functions to operate on any number of types.
Declare template parameters using the `types` keyword. List as many type names
as you need inside the parentheses separated by commas. When the argument
types fully determine the template parameters, you may omit `::<...>` and let
the compiler infer them. If the compiler cannot infer the types, specify them
explicitly with `::<Type>`.

Example:
```aflat
.needs <std>

types(T)
fn identity(const T value) -> T { return value; };

fn main() -> int {
    const int input = 5;
    const int same = identity(input); // T inferred as int
    const bool flag = identity::<bool>(true);
    return if flag same - 5 else 1;
};
```

This identity example is for primitive values. A generic object accessor must
return a loan or explicitly take ownership; a borrowed parameter cannot become
an owned return just because its type is generic.

You may list multiple template types. This Pair consumes its arguments and owns
its fields:

```aflat
.needs <std>
import string from "String";

types(Key, Value)
class Pair {
    Key key = $key;
    Value value = $value;

    fn init(const Key &&key, const Value &&value) -> Self { return my; };
};

fn main() -> int {
    const local let pair = Pair::<int, string>(1, new string("one"));
    return pair.key - 1;
};
```

### Template Classes

Put `types(...)` before a class and supply its concrete arguments with
`::<...>` when constructing it. The outer Box below is local; its string
payload is heap-owned. `get` borrows that payload instead of returning it as a
second owner.

```aflat
.needs <std>
import string from "String";
import {print} from "String" under str;

types(A)
class Box {
    A value = $value;

    fn init(const A &&value) -> Self { return my; };
    fn get() -> loan A { return my.value; };
};

fn main() -> int {
    const local let number = Box::<int>(5);
    const local let text = Box::<string>(new string("hi"));
    str.print(`{number.get()} {text.get()}\n`);
    return 0;
};
```

### When Clauses
Use a `when` clause to conditionally compile a function or method based on
template parameters. A clause consists of predicates combined with `and` or `or` inside
parentheses. Supported predicates are:

- `T is <trait>` / `T is not <trait>`
- `T has <method>` / `T missing <method>`
- `T signs <parent>` (including indirect ancestors, but not the type itself)

The item is generated only if the combined predicates are satisfied.

Example:

```c
types(T)
when (T is dynamic and T has toString)
fn printAll(vector::<T> vals) {
    foreach v in vals {
        str.print(v.toString());
    };
};
```

### Custom HTTP endpoint dispatch

`Endpoint` and `AsyncEndpoint` have a `dispatch` function pointer. By default
it points to the endpoint's normal dispatch method, which calls the handler in
`my.imp`. A class that signs either endpoint can assign a different method in
its constructor before registering with the server:

```aflat
my.dispatch = MyEndpoint.handleRequest;
```

The server passes the endpoint itself as the first argument to that method,
followed by the `Server`, `HTTPMessage`, and remaining `uni_string` path. The
path is `NULL` for an exact match. A synchronous method returns
`result::<HTTPResponse>`; an async method returns the same result from an
`async fn`, and the server awaits it. Keep `my.imp` for the registered handler
if the custom method needs to call it. Generic endpoint classes can use
`Self.handleRequest` to refer to their specialized method.

## Transforms
`transform` provides a macro-like facility to generate code at compile time. A
transform is declared using `transform <name>` followed by a template between
`~` delimiters:

```aflat
transform observable
~
${scope} ${mut} ${type} __${ident} = ${expr};
fn ${ident}() -> Map : Property {
    "get": [const ${Self} this] => {
        return this.__${ident};
    },
    "set": [const ${Self} this, const ${type} x] => {
        this.__${ident} = x;
        return;
    }
};
~;
```

Placeholders like `${ident}`, `${type}`, and `${expr}` are substituted when the
transform is applied. Annotate a declaration with `@Name` to expand the template
using that declaration's identifier, type and expression. Any arguments supplied
to the annotation can be referenced as `${arg}` within the template.

Transforms are parsed into normal AFlat code before compilation, allowing users
to build reusable patterns such as property helpers.

## Unions
Unions define a single type that can represent several *aliases*. An alias may
wrap a value, represent a constant, or carry no data at all. They are useful when
a variable must hold values of different shapes but only one at a time.

```c
union Value {
    Int(int),         // alias carrying an int
    Float(float),     // alias carrying a float
    Text(string),     // another typed alias
    None,             // empty alias with no payload
    ErrorCode = 404   // alias bound to a constant expression
};
```

The compiler allocates enough space for the largest alias plus a four byte tag
indicating which alias is active. After the alias list you may define methods
just like a class body.

### Constructing a Union
Create a heap value with `new <Union>-><Alias>(args)` or a stack value with
`<Union>-><Alias>(args)`. Modules may also provide helper overloads. Non-primitive
owning payloads require an owned temporary, explicit `$value`, or `__copy__`.
Use `&T` payloads to store a borrow without taking ownership.

```c
Value v1 = new Value->Int(42);
Value v2 = new Value->Text("hi");
Value none = new Value->None();
```

### Matching on a Union
Use `match` to perform different logic based on the active alias. The payload of
an alias can be bound to a variable inside the case.

```c
match v1 {
    Int(i) => printInt(i),
    Float(f) => printFloat(f),
    Text(t) => str.print(t),
    None() => {},
    ErrorCode => print("error")
};
```

The expression evaluates to whatever the executed case returns, allowing it to
be embedded in other expressions.
## Working with header files
Much like in c or c++, aflat supports a header and source file interface; The header file contains the function and class definitions.  The source file contains the implementation of the functions and classes.  Header files should have the extension '.gs' and source files should have the extension '.af'.

Modules from the aflat standard library are included with the following syntax:
```c
.needs <module name>
```

All other modules must be included with the following syntax:
```c
.needs "path/to/module/header.gs"
```

A root directory for header files can be specified with the following syntax:
```c
.root "path/to/root/directory"
```
If a root directory is not specified, the current directory is used.

The list of standard headers are as follows:
- math
    - Handles math functions
- std
    - Deals with memory managment and time. Also carries the assert function
- asm
    - a repository of syscall wrappers


example of using the std header file:
```js
.needs <std> // the std module is included

int main(){
    assert(1==1, "failed common assert"); // the std module contains the assert function
    return 0;
};
```

## Working with Modules
Modules are the prefered method of sharing code over header files.

### Creating a Module
A module is only a .af source file with no header.  The module can export functions and classes that can be used by other modules.
#### Exporting a function
A function is exported using the `export` modifier once a function is exported it cannot be accessed via header file.

Example:
```js
export int add(int a, int b){
    return a + b;
};
```

#### Exporting a Class
Classes are automaticaly exported by a module.

### Importing from a module
Importing is done with the import statment.  If there is no "./" in the path given, aflat searches in the standard library directory for the statment.  Otherwise the aflat searches the working directory. .af is automaticly appened to modual names if it is not there.

#### Importing functions
Functions are imported inside of curly braces. All functions can be imported using the * oporator. Functions are imported under a namespace defined using the `under` keyword.  The namespace must be used to access the function.

example:
```js
import {add, sub} from "./src/Mod" under mod;

int foo(){
    int a = mod.sub(5, 6);
    return mod.add(a, 3);
};
```

#### Importing classes
Classes are imported outside of curly braces. No namespace is needed for classes.
example:
```js
import Player from "./src/GameEngin";

int game() {
    Player p1 = Player();
};
```
note -- if a class signs a contract, the base class must be imported before the child.

#### Importing classes and functions together
AFlat now allows mixing both forms in a single statement.
example:
```js
import Player, {spawn} from "./src/GameEngin" under game;
```


The list of standard modules is as follows:
- Collections
    - Handles arrays and list and the ICollection interface
- concurrency
    - Handles threads and pipes defines the Process and MProcess classes
- DateTime
    - Provides the DateTime class
- Crypto
    - Provides the sha_256 hash function and uuid_v4 generation
- files
    - Handles file IO and defines the File class
- io
    - Handles input and output to the console
- strings
    - Functions to deal with strings and convert between other types and strings
- String
    - provides the Standard string object
- ATest
  - Provides the testing framework for AFlat
  - `beforeEach` registers a callback to run before each `it` block
  - Use `describe` to group tests and `it` for individual cases
  - Fixtures can be defined with `fix` and accessed via `getFixture`
  - `getFixture` returns `loan any` and its result must be stored in a
    variable with an explicit type
  - Fixtures are torn down at the end of every `it` block so teardown functions
    can manage resources
  - Assertion helpers include `assertEqual`, `assertNotEqual`, `assertTrue`,
    `assertFalse`, `assertNull`, `assertNotNull`, `assertSome`, `assertNone`,
    `assertOk`, and `assertErr`; see the [ATest page](libraries/std/docs/ATest.MD)
    for current generic-helper limitations
- Utils/result
  - A templated result type used for error handling
- CLArgs
  - Parser for command line options and flags

Example:
```aflat
.needs <std>
import {describe, it, assertTrue, summary} from "ATest" under test;

fn main() -> int {
    test.describe("Numbers", fn () {
        test.it("math works", fn () {
            test.assertTrue(1 + 1 == 2);
        });
    });
    test.summary();
    return 0;
};
```

For fixtures and typed result helpers, see [ATest](libraries/std/docs/ATest.MD).

### Utils/result.af
The `result` module defines a templated `result` union used for error handling.
Use `accept` to create a success and `reject` for an error. Call `match` on the
result to access the value or handle the error.

`result` supersedes the older `Result` class. `Result` stored its payload as
`any` and relied on reference counting, which introduced extra allocations and
loss of type information. The new union keeps the success value typed via
`Ok(T)` and errors via `Err(Error)`. This allows compile‑time checks and avoids
the overhead of dynamic dispatch. The union owns its active payload and participates in automatic cleanup.
Use `&T` for a borrowed success payload; matching does not automatically
transfer ownership of a named payload. Local-return overloads can avoid a
heap allocation for the wrapper.

#### `!` return shorthand

Functions that return a `result` can use `T!` as a shorthand for
`result::<T>`. Returning a bare success value uses `resultWrapper`; an `Error` becomes `Err`.
You may also return `accept`/`reject` results explicitly. Add `local` before
`T!` to use a stack wrapper. The `!` suffix is not an ownership modifier.

Example:

```js
.needs <std>
import {print} from "String" under str;
import string from "String";
import Error from "Utils/Error";
import option from "Utils/option";
import {Some, None, optionWrapper} from "Utils/option" under option;
import result from "Utils/result";
import {accept, reject} from "Utils/result" under res;
import {resultWrapper} from "Utils/result" under result;

fn divide(int a, ?int b) -> int! {
    match b {
        Some(val) => return a / val,
        None() => return res.reject::<int>(new Error("Divide by 0"))
    };
};

fn main() -> int {
    let d = divide(10);
    match d {
        Ok(v) => str.print(`Returned value: {v}\n`),
        Err(e) => str.print(`Error got an error: {e}\n`)
    };
    return 0;
};
```

This style lets errors bubble up without breaking control flow—similar to an
exception system but without unwinding the stack.

#### Bubble operator `!`

When working with functions that return a `result`, the `!` bubble operator can
be appended to an expression to automatically propagate any error. It expands to
matching on the `result` and returning an error early if one is encountered.

Example:

```js
fn divideString(string a, string b) -> int! {
    let aInt = a.toInt()!; // bubble an error if parsing fails
    let bInt = b.toInt()!;
    return divide(aInt, bInt);
};
```

The compiler performs a consuming match: success supplies the value, while an
error is transferred into the caller's result. A hand-written match must also
transfer an owned Error rather than return a borrowed payload. Do not assign
an unwrapped integer back into a variable whose type is `result::<int>`.

Using `!` keeps code concise and clearly signals that any encountered error will
immediately return from the surrounding function. However, it should not be
overused. Reserve the operator for helper functions or short routines where
propagating errors is expected. In other situations prefer explicit error
handling so callers can see when failures might occur.

### Utils/option.af
The `option` union is the standard way to express an optional value. It has two
aliases: `Some(T)` containing a value and `None` for the empty state. Helper
functions `Some(value)` and `None()` construct the respective aliases.

```c
types(T)
union option {
    Some(T),
    None
};
```

Common methods are:

- `isSome()` / `isNone()` – query the state
- `expect(msg)` – return the contained value or abort with a message
- `or(default)` – return the value or a default
- `toString()` – for debugging

The helpers have heap- and local-return overloads:

```aflat
import option from "Utils/option";
import {Some, None} from "Utils/option" under opt;

fn nonnegative(const int value) -> local option::<int> {
    if value < 0 { return opt.None::<int>(); };
    return opt.Some::<int>(value); // preserves Some(0)
};
```

For an owned object payload, borrow with `wrapped.unwrap()` or explicitly
consume with `$wrapped.unwrap()`. `option::<&T>` borrows T even when the
wrapper itself is owned. See [Ownership.md](Ownership.md) for matching,
local overload selection, and the zero/NULL behavior of `?` sugar.

## Package Manager

### Bootstrapping a Project
The package manager is used to create a project.  The syntax is:
```bash
aflat make <project name>
```
Add `--lib` before `make` to generate a library template without a `main` file.
The project name will be the name of the directory that is created. It will
include `head`, `src`, and `bin` folders for headers, source files, and build
artifacts. It also creates an `aflat.cfg` file using an INI format for build
settings and dependencies.

### The `aflat.cfg` file
`aflat.cfg` contains a `[build]` section describing how the project is compiled
and an optional `[dependencies]` section for additional modules. A typical
configuration looks like:

```ini
[build]
main = main         ; entry source relative to src/
test = test/test    ; path to test file
output = ./bin/app  ; output binary path
debug = true        ; enable debug symbols
asm = true          ; emit assembly
```

Entries under `[dependencies]` can point to local modules or git repositories.
For example:

```ini
[dependencies]
collections = "./src/collections.af"     ; local file
logger = "https://github.com/example/logger.git" ; git repo
```

Use `aflat install <repo>` to add a git dependency and update `aflat.cfg`
automatically. Use `aflat --update-deps build` to refresh dependencies or
`aflat --clean-deps build` to clear them as part of a build.

## Building a Project
The project can be built with the following syntax:
```bash
aflat build
```
This compiles the configured entry point and dependency modules, then links
them into the configured output (normally `bin/a.out`).

## Running a Project
The project can be run with the following syntax:
```bash
aflat run
```
This compiles the configured entry point and dependency modules, then links
them into the configured output (normally `bin/a.out`).  The executable will then be run.

## Bootstrapping a src/header pair (just don't use this)
The package manager is used to create a src/header pair.  The syntax is:
```bash
aflat add <src/header name>
```
This will create a header and source file in their respective directories.  It will also create an entry in the `[dependencies]` section of `aflat.cfg` so the new source file is built.

## Bootstrapping a module
The package manager is used to create a module.  The syntax is:
```bash
aflat module <module name>
```
This creates a directory under `src/` matching the module name and places
`mod.af` inside. An entry is added under `[dependencies]` in `aflat.cfg` so the
new module is compiled. For a single `.af` file without a folder, use
`aflat file <name>` instead.

# AFlat Ownership Model

See [Ownership, borrowing, and local storage](Ownership.md) for the full guide,
including runnable examples and the rules for fields, containers, and returns.

| Concept | Current behavior |
| --- | --- |
| Default class/union | Unique ownership; `shared` explicitly opts out. |
| `new T(...)` | Heap-owned object. |
| `T(...)` | Stack object with cleanup; ownership is not limited to the heap. |
| `const T value` parameter | Borrowed object; primitives copy by value. |
| `T &&value` parameter | Consume a heap owner; pass `$named` or an owned temporary. |
| `local T &&value` parameter | Consume a stack value's cleanup responsibility. |
| `-> T` | Owned heap return for an owning object type. |
| `-> local T` | Return an object into caller-provided stack storage. |
| `-> loan T` | Borrowed return; the referent must remain alive. |
| `option::<&T>` / `result::<&T>` | A wrapper carrying a non-owning success payload. |
| `?T` parameter | Raw input is wrapped locally at function entry. |
| `-> T?` / `-> T!` | Heap option/result return; add `local` for stack storage. |

Owned unique values are cleaned up at scope exit. Stack cleanup runs the
object's destructor without freeing stack memory. A plain field read is a loan;
`$object.field` is rejected outside the object's implementation. Moving a named
receiver into a sink method uses `$receiver.method()`.

Loans and raw addresses do not extend a referent's lifetime. The compiler checks
tracked local escapes and invalid transfers, but does not guarantee memory
safety for casts, foreign calls, unsafe loan fields, or concurrent mutation.
