#!/usr/bin/env python3
"""Constructor overloads and fallible constructors.

Overloaded `init` definitions are selected by the normal overload
machinery at `new` sites (arity and argument types), including inside
generic class instantiations. A constructor declared `-> Self!` is
fallible: `new` then evaluates to `result<Self>`, which the caller must
handle with `match` or the `!` bubble; binding it where a plain `Self`
is expected is a compile error, stack (bare-call) construction with a
fallible constructor is a compile error, and a fallible `__from__T` is
never used by the implicit conversion path (infallible `__from__T`
still converts implicitly).

Run: python3 test/runtime/ctor_overloads/run.py
"""
from pathlib import Path
import os
import resource
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]


def limits():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    resource.setrlimit(resource.RLIMIT_AS, (2 * 1024**3, 2 * 1024**3))
    resource.setrlimit(resource.RLIMIT_CPU, (120, 120))
    os.nice(10)


OVERLOADS_MAIN = """.needs <std>
class Point {
    mutable int size = 0;
    mutable int color = 0;
    fn init(int size) { my.size = size; };
    fn init(int size, int color) { my.size = size; my.color = color; };
    fn init(adr label) { my.size = 99; };
};

fn main() -> int {
    let a = new Point(5);
    assert(a.size == 5, "one-arg init selected");
    assert(a.color == 0, "one-arg init leaves other field default");
    let b = new Point(5, 9);
    assert(b.size == 5, "two-arg init selected (size)");
    assert(b.color == 9, "two-arg init selected (color)");
    adr label = "x";
    let c = new Point(label);
    assert(c.size == 99, "adr init selected");
    return 0;
};
"""

GENERIC_MAIN = """.needs <std>
types(T)
class Box {
    mutable int tag = 0;
    fn init(T v) { my.tag = 1; };
    fn init() { my.tag = 2; };
    fn poke() { };
    fn poke(int x) { my.tag = x; };
};

fn main() -> int {
    let a = new Box::<int>(5);
    assert(a.tag == 1, "generic init(T) selected");
    let b = new Box::<int>();
    assert(b.tag == 2, "generic init() selected");
    b.poke();
    assert(b.tag == 2, "empty-bodied overload runs");
    b.poke(7);
    assert(b.tag == 7, "generic method overload selected");
    return 0;
};
"""

FALLIBLE_MAIN = """.needs <std>
import {resultWrapper, accept, reject} from "Utils/result" under res;

class Widget {
    mutable int size = 0;
    fn init(int size) -> Widget! {
        if (size < 0) {
            return new Error(`negative size`);
        };
        my.size = size;
        return my;
    };
};

fn buildIt(int n) -> int! {
    let w = new Widget(n)!;
    return w.size;
};

fn main() -> int {
    match (new Widget(5)) {
        Ok(w) => {
            assert(w.size == 5, "fallible init Ok payload");
        },
        Err(e) => {
            assert(false, "fallible init unexpectedly failed");
        }
    };
    match (new Widget(-1)) {
        Ok(w) => {
            assert(false, "fallible init unexpectedly succeeded");
        },
        Err(e) => {
            assert(true, "fallible init Err path");
        }
    };
    match (buildIt(9)) {
        Ok(v) => {
            assert(v == 9, "bubble propagates Ok");
        },
        Err(e) => {
            assert(false, "bubble unexpectedly failed");
        }
    };
    match (buildIt(-2)) {
        Ok(v) => {
            assert(false, "bubble unexpectedly succeeded");
        },
        Err(e) => {
            assert(true, "bubble propagates Err");
        }
    };
    return 0;
};
"""

MIXED_MAIN = """.needs <std>
import {resultWrapper, accept, reject} from "Utils/result" under res;

class Mixed {
    mutable int tag = 0;
    fn init() { my.tag = 1; };
    fn init(int n) -> Mixed! {
        if (n < 0) {
            return new Error(`negative`);
        };
        my.tag = n;
        return my;
    };
};

fn main() -> int {
    let a = new Mixed();
    assert(a.tag == 1, "infallible overload stays a plain value");
    match (new Mixed(7)) {
        Ok(m) => {
            assert(m.tag == 7, "fallible overload yields the object");
        },
        Err(e) => {
            assert(false, "fallible overload unexpectedly failed");
        }
    };
    return 0;
};
"""

FROM_INFALLIBLE_MAIN = """.needs <std>
class Wrap {
    mutable int v = 0;
    fn init() { };
    fn __from__int(int x) { my.v = x; return my; };
};

fn take(Wrap w) -> int {
    return w.v;
};

fn main() -> int {
    int x = 42;
    assert(take(x) == 42, "infallible __from__ still converts implicitly");
    return 0;
};
"""

NO_ESCAPE_MAIN = """.needs <std>
import {resultWrapper, accept, reject} from "Utils/result" under res;

class Widget {
    mutable int size = 0;
    fn init(int size) -> Widget! {
        if (size < 0) {
            return new Error(`negative size`);
        };
        my.size = size;
        return my;
    };
};

fn main() -> int {
    Widget w = new Widget(5);
    return w.size;
};
"""

IMPLICIT_FALLIBLE_FROM_MAIN = """.needs <std>
import {resultWrapper, accept, reject} from "Utils/result" under res;

class Wrap {
    mutable int v = 0;
    fn init() { };
    fn __from__int(int x) -> Wrap! {
        if (x < 0) {
            return new Error(`negative`);
        };
        my.v = x;
        return my;
    };
};

fn take(Wrap w) -> int {
    return w.v;
};

fn main() -> int {
    int x = 42;
    return take(x);
};
"""

STACK_FALLIBLE_MAIN = """.needs <std>
import {resultWrapper, accept, reject} from "Utils/result" under res;

shared class SharedFallible {
    mutable int size = 0;
    fn init(int size) -> SharedFallible! {
        if (size < 0) {
            return new Error(`negative size`);
        };
        my.size = size;
        return my;
    };
};

fn main() -> int {
    let w = SharedFallible(5);
    return w.size;
};
"""

# Each positive case: a main source that must build and exit 0.
POSITIVE = [
    ("overloaded inits by arity and type", OVERLOADS_MAIN),
    ("generic class overloaded inits", GENERIC_MAIN),
    ("fallible init with match and bubble", FALLIBLE_MAIN),
    ("mixed infallible and fallible overloads", MIXED_MAIN),
    ("infallible __from__ stays implicit", FROM_INFALLIBLE_MAIN),
]

# Each negative case: the build must fail and the output must contain
# every `expect` substring.
NEGATIVE = [
    ("fallible new bound to the plain class type", NO_ESCAPE_MAIN,
     ["result<main$Widget>"]),
    ("fallible __from__ is not implicit", IMPLICIT_FALLIBLE_FROM_MAIN,
     ["main$Wrap", "irreconcilable"]),
    ("stack construction with a fallible ctor", STACK_FALLIBLE_MAIN,
     ["cannot be used with stack construction"]),
]


def write_project(project: Path, main_source: str):
    (project / "src").mkdir(parents=True)
    (project / "bin").mkdir()
    (project / "aflat.cfg").write_text("[build]\nmain = main\n")
    (project / "src" / "main.af").write_text(main_source)


def build(project: Path):
    return subprocess.run(
        [str(ROOT / "bin/aflat"), "--no-cache", "build"],
        cwd=project, capture_output=True, text=True, timeout=300,
        preexec_fn=limits)


def main():
    for name, source in POSITIVE:
        with tempfile.TemporaryDirectory(prefix="aflat-ctor-") as temporary:
            project = Path(temporary)
            write_project(project, source)
            result = build(project)
            assert result.returncode == 0, (
                f"{name}: build failed\n{result.stdout}\n{result.stderr}")
            run = subprocess.run([str(project / "bin/a.out")], cwd=project,
                                 capture_output=True, text=True, timeout=60,
                                 preexec_fn=limits)
            assert run.returncode == 0, (
                f"{name}: program exited {run.returncode}\n"
                f"{run.stdout}\n{run.stderr}")
            print(f"ctor_overloads {name}: passed", flush=True)

    for name, source, expect in NEGATIVE:
        with tempfile.TemporaryDirectory(prefix="aflat-ctor-") as temporary:
            project = Path(temporary)
            write_project(project, source)
            result = build(project)
            output = result.stdout + result.stderr
            assert result.returncode != 0, (
                f"{name}: build unexpectedly succeeded\n{output}")
            for needle in expect:
                assert needle in output, (
                    f"{name}: expected {needle!r} in build output\n{output}")
            print(f"ctor_overloads {name}: passed", flush=True)


if __name__ == "__main__":
    main()
