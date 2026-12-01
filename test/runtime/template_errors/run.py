#!/usr/bin/env python3
"""Compile programs whose errors live inside generic instantiations and
assert the diagnostics name the template's definition file, show the
definition source with the concrete types substituted, and chain the
instantiation sites: python3 test/runtime/template_errors/run.py."""
from pathlib import Path
import re
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]

SIZER_DEFS = """types(T)
class Sizer {
    usize type_size = missingFn(T);
    fn init() -> Self { return my; };
};
"""

SIZER_MAIN = """.needs <std>
import Sizer from "./defs";
fn main() -> int {
    let s = new Sizer::<int>();
    return 0;
};
"""

LAZY_DEFS = """types(T)
class Box {
    T value = value;
    fn init(T value) -> Self { return my; };
    fn get() -> T { return missing_variable; };
};
"""

LAZY_MAIN = """.needs <std>
import Box from "./defs";
fn main() -> int {
    let b = new Box::<int>(5);
    return b.get();
};
"""

NESTED_DEFS = """types(T)
class Inner {
    NoSuchType field = field;
    fn init(NoSuchType field) -> Self { return my; };
};
types(T)
class Outer {
    fn init() -> Self { return my; };
    fn make() -> Inner::<T> { return new Inner::<T>(3); };
};
"""

NESTED_MAIN = """.needs <std>
import Outer from "./defs";
fn main() -> int {
    let o = new Outer::<int>();
    let i = o.make();
    return 0;
};
"""

CONCRETE_DEFS = """class Named {
    int v = v;
    fn init(int v) -> Self { return my; };
    fn get() -> int { return my.v; };
};
types(T)
class Box {
    T value = value;
    fn init(T value) -> Self { return my; };
    fn get() -> int { return my.value.get(); };
};
"""

CONCRETE_MAIN = """.needs <std>
import Box from "./defs";
fn main() -> int {
    let b = new Box::<int>(5);
    return b.get();
};
"""

FUNCTION_DEFS = """types(T)
export fn pick(const T x) -> T {
    return missing_variable;
};
"""

FUNCTION_MAIN = """.needs <std>
import {pick} from "./defs" under defs;
fn main() -> int {
    return defs.pick::<int>(3);
};
"""

PLAIN_MAIN = """.needs <std>
fn main() -> int { return missing_variable; };
"""

# Each case: the build must fail, every `expect` substring must appear,
# every (a, b) pair in `same_line` must share one output line, no
# `forbid` substring may appear, and the `order` substrings must appear
# in the given relative order.
CASES = [
    {
        "name": "field initializer (the raw_buffer shape)",
        "defs": SIZER_DEFS,
        "main": SIZER_MAIN,
        "same_line": [("defs.af:3", "Cannot Find Function: missingFn")],
        "expect": [
            "instantiated as template `Sizer` with types `int`",
            "usize type_size = missingFn(int);",
            "generation site",
            "./src/main.af:4",
        ],
        "forbid": ["(generated template"],
    },
    {
        "name": "lazily generated method",
        "defs": LAZY_DEFS,
        "main": LAZY_MAIN,
        "same_line": [("defs.af:5", "variable not found missing_variable")],
        "expect": [
            "instantiated as template `Box` with types `int`",
            "fn get() -> int { return missing_variable; };",
            "./src/main.af:5",
        ],
        "forbid": ["(generated template"],
    },
    {
        "name": "nested instantiation chain",
        "defs": NESTED_DEFS,
        "main": NESTED_MAIN,
        "same_line": [("defs.af:9", "generation site")],
        "expect": [
            "generated from template `Inner` with types `int`",
            "generated from template `Outer` with types `int`",
        ],
        "order": [
            "generated from template `Inner` with types `int`",
            "defs.af:9",
            "generated from template `Outer` with types `int`",
            "./src/main.af:5",
        ],
        "forbid": ["(generated template"],
    },
    {
        "name": "error caused by the concrete type",
        "defs": CONCRETE_DEFS,
        "main": CONCRETE_MAIN,
        "same_line": [("defs.af:10", "not found in type list")],
        "expect": [
            "instantiated as template `Box` with types `int`",
            "generation site",
        ],
        "forbid": ["(generated template"],
    },
    {
        "name": "generic function",
        "defs": FUNCTION_DEFS,
        "main": FUNCTION_MAIN,
        "same_line": [("defs.af:3", "variable not found missing_variable")],
        "expect": [
            "instantiated as template `defs.pick` with types `int`",
            "export fn pick(const int x) -> int {",
            "./src/main.af:4",
        ],
        "forbid": ["(generated template"],
    },
    {
        "name": "non-template error is unchanged",
        "defs": None,
        "main": PLAIN_MAIN,
        "same_line": [("./src/main.af:2", "variable not found missing_variable")],
        "expect": ["in function main: variable not found missing_variable"],
        "forbid": ["instantiated as", "generation site", "generated from"],
    },
]


def clean(output):
    output = re.sub(r"\x1b\[[0-9;]*[A-Za-z]", "", output)
    return output.replace("\r", "\n")


def run_case(project, case):
    if case["defs"] is not None:
        (project / "src/defs.af").write_text(case["defs"])
    elif (project / "src/defs.af").exists():
        (project / "src/defs.af").unlink()
    (project / "src/main.af").write_text(case["main"])
    result = subprocess.run(
        [str(ROOT / "bin/aflat"), "--no-cache", "build"],
        cwd=project, text=True, capture_output=True, timeout=300)
    output = clean(result.stdout + result.stderr)
    assert result.returncode != 0, \
        f"{case['name']}: build unexpectedly succeeded\n{output}"
    for needle in case.get("expect", []):
        assert needle in output, f"{case['name']}: missing {needle!r}\n{output}"
    lines = output.splitlines()
    for first, second in case.get("same_line", []):
        assert any(first in line and second in line for line in lines), \
            f"{case['name']}: no line contains both {first!r} and {second!r}\n{output}"
    for needle in case.get("forbid", []):
        assert needle not in output, \
            f"{case['name']}: forbidden {needle!r} present\n{output}"
    position = 0
    for needle in case.get("order", []):
        found = output.find(needle, position)
        assert found >= 0, \
            f"{case['name']}: {needle!r} missing or out of order\n{output}"
        position = found
    print(f"template_errors {case['name']}: passed", flush=True)


def main():
    with tempfile.TemporaryDirectory(prefix="aflat-template-errors-") as temporary:
        project = Path(temporary)
        (project / "src").mkdir()
        (project / "bin").mkdir()
        (project / "aflat.cfg").write_text("[build]\nmain = main\n")
        for case in CASES:
            run_case(project, case)


if __name__ == "__main__":
    main()
