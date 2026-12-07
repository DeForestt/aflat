#!/usr/bin/env python3
"""Heap-boxed returns of local (stack-origin) values.

A function declared `-> local T` hands its caller a stack-resident
value whose ownership lives in a caller-side cleanup record. Before
heap-boxing, returning such a value from a plain (non-local) function
was a compile error ("cannot return stack storage as an owned
pointer; use a local return"), because the value would outlive the
frame that owns its cleanup. The return path can heap-box a
transferable local value instead: the bytes move into a fresh heap
allocation, the stack cleanup record is transferred to the box, and
the caller owns an ordinary heap value that is reclaimed through the
normal owned-return path.

Boxing allocates, so it is never implicit: the return must sell the
value (`return $value`). An unsold transferable stack value in a
plain return is a compile error naming the remedy; a direct stack
construction is not transferable and keeps the older error.

Covered here: the sold return of a `-> local` stdlib result, the
bind-then-sell shape, type generality (a user class, not just
uni_string), in-place consumption by a `-> local` caller (unchanged),
a 50k-iteration loop proving boxed values are reclaimed exactly once
(af_live_blocks/bytes delta 0), direct consumption of a boxed result
(and of a format expression) as a constructor's sink argument -- the
shape that exposed the constructor receiver being clobbered by the
argument's own local-return call -- and the preserved boundaries: an
unsold local result is not boxed, and a direct stack construction
still errors.

Run: python3 test/runtime/heap_boxed_returns/run.py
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


DIRECT_MAIN = """.needs <std>
import uni_string from "uni_string";
import {sha_256} from "Crypto" under crypto;

fn hashIt(const uni_string s) -> uni_string {
    return $crypto.sha_256(s);
};

fn main() -> int {
    const uni_string digest = hashIt(uni_string("abc"));
    assert(digest.len() == 64, "digest length");
    assert(digest.equals(uni_string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")), "digest of abc");
    return 0;
};
"""

SELL_MAIN = """.needs <std>
import uni_string from "uni_string";
import {sha_256} from "Crypto" under crypto;

fn hashSell(const uni_string s) -> uni_string {
    const let h = crypto.sha_256(s);
    return $h;
};

fn main() -> int {
    const uni_string digest = hashSell(uni_string("abc"));
    assert(digest.equals(uni_string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")), "bind-then-sell digest");
    return 0;
};
"""

GENERIC_MAIN = """.needs <std>
class Pair {
    public mutable int a = 0;
    public mutable int b = 0;
    fn init(int x, int y) { my.a = x; my.b = y; };
};

fn makePair(int x) -> local Pair {
    return Pair(x, x * 2);
};

fn boxIt(int x) -> Pair {
    return $makePair(x);
};

fn main() -> int {
    const let p = boxIt(21);
    assert(p.a == 21, "boxed pair first field");
    assert(p.b == 42, "boxed pair second field");
    return 0;
};
"""

IN_PLACE_MAIN = """.needs <std>
import uni_string from "uni_string";
import {sha_256} from "Crypto" under crypto;

fn hashTwice(const uni_string s) -> local uni_string {
    return crypto.sha_256(crypto.sha_256(s));
};

fn main() -> int {
    const uni_string digest = hashTwice(uni_string("abc"));
    assert(digest.equals(uni_string("dfe7a23fefeea519e9bbfdd1a6be94c4b2e4529dd6b7cbea83f9959c2621b13c")), "in-place local consumption");
    return 0;
};
"""

LOOP_MAIN = """.needs <std>
import uni_string from "uni_string";
import {sha_256} from "Crypto" under crypto;
import {printInt} from "io" under io;

fn hashIt(const uni_string s) -> uni_string {
    return $crypto.sha_256(s);
};

fn main() -> int {
    const uni_string input = uni_string("abc");
    for mutable int i = 0; i < 1000; i = i + 1 { hashIt(input); };
    const long b0 = af_live_blocks();
    const long y0 = af_live_bytes();
    for mutable int i = 0; i < 50000; i = i + 1 { hashIt(input); };
    io.printInt((af_live_blocks() - b0) as wrap int);
    io.printInt((af_live_bytes() - y0) as wrap int);
    return 0;
};
"""

CTOR_ARG_MAIN = """.needs <std>
import uni_string from "uni_string";
import {sha_256} from "Crypto" under crypto;

fn hashIt(const uni_string s) -> uni_string {
    return $crypto.sha_256(s);
};

fn fmtLabel() -> uni_string {
    return `label`;
};

unique class Named {
    uni_string name = $name;
    int kind = $kind;
    fn init(uni_string &&name, int &&kind) -> Self { return my; };
};

fn main() -> int {
    const let a = new Named(hashIt(uni_string("abc")), 1);
    assert(a.name.len() == 64, "boxed result as constructor argument: length");
    assert(a.name.equals(uni_string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")), "boxed result as constructor argument: value");
    const let b = new Named(fmtLabel(), 2);
    assert(b.name.equals(uni_string("label")), "format result as constructor argument");
    const let c = new Named(`direct`, 3);
    assert(c.name.equals(uni_string("direct")), "inline format as constructor argument");
    return 0;
};
"""

CONSTRUCT_MAIN = """.needs <std>
import uni_string from "uni_string";

fn bad() -> uni_string {
    return uni_string("direct construction");
};

fn main() -> int {
    const uni_string s = bad();
    return s.len();
};
"""

UNSOLD_MAIN = """.needs <std>
import uni_string from "uni_string";
import {sha_256} from "Crypto" under crypto;

fn hashIt(const uni_string s) -> uni_string {
    return crypto.sha_256(s);
};

fn main() -> int {
    const uni_string digest = hashIt(uni_string("abc"));
    return digest.len();
};
"""

# Each positive case: (name, main source, expected stdout or None).
POSITIVE = [
    ("sold return of a local result", DIRECT_MAIN, None),
    ("bind-then-sell a local result", SELL_MAIN, None),
    ("boxing is type-general (user class)", GENERIC_MAIN, None),
    ("local caller still consumes in place", IN_PLACE_MAIN, None),
    ("boxed returns reclaimed exactly once (50k loop)", LOOP_MAIN, "00"),
    ("boxed/format results as constructor arguments", CTOR_ARG_MAIN, None),
]

# Each negative case: the build must fail and the output must contain
# every `expect` substring.
NEGATIVE = [
    ("direct stack construction is not boxed", CONSTRUCT_MAIN,
     ["cannot return stack storage as an owned pointer"]),
    ("unsold local result is not boxed", UNSOLD_MAIN,
     ["would heap-box it", "sell it explicitly"]),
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
    for name, source, expected_stdout in POSITIVE:
        with tempfile.TemporaryDirectory(prefix="aflat-heapbox-") as temporary:
            project = Path(temporary)
            write_project(project, source)
            result = build(project)
            assert result.returncode == 0, (
                f"{name}: build failed\n{result.stdout}\n{result.stderr}")
            run = subprocess.run([str(project / "bin/a.out")], cwd=project,
                                 capture_output=True, text=True, timeout=120,
                                 preexec_fn=limits)
            assert run.returncode == 0, (
                f"{name}: program exited {run.returncode}\n"
                f"{run.stdout}\n{run.stderr}")
            if expected_stdout is not None:
                assert run.stdout == expected_stdout, (
                    f"{name}: expected stdout {expected_stdout!r}, "
                    f"got {run.stdout!r}")
            print(f"heap_boxed_returns {name}: passed", flush=True)

    for name, source, expect in NEGATIVE:
        with tempfile.TemporaryDirectory(prefix="aflat-heapbox-") as temporary:
            project = Path(temporary)
            write_project(project, source)
            result = build(project)
            output = result.stdout + result.stderr
            assert result.returncode != 0, (
                f"{name}: build unexpectedly succeeded\n{output}")
            for needle in expect:
                assert needle in output, (
                    f"{name}: expected {needle!r} in build output\n{output}")
            print(f"heap_boxed_returns {name}: passed", flush=True)


if __name__ == "__main__":
    main()
