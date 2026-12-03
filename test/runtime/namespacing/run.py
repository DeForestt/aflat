#!/usr/bin/env python3
"""Class namespacing regressions: a class's identity is (module, name).

Two modules may define the same class name; both can be imported into
one file and used through `under` namespaces, bare when only one is
visible, and a bare use that could mean two classes is a compile error
naming both modules (lazy ambiguity: an unused collision is silent).
A duplicate definition in the SAME module still errors, and a generic
instantiated over same-named classes from two modules yields two
distinct working instantiations.

Run: python3 test/runtime/namespacing/run.py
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


ALPHA = """.needs <std>
class Thing {
    int tag = tag;
    fn init(int tag) -> Self { return my; };
    fn who() -> int { return 100 + my.tag; };
};
"""

BETA = """.needs <std>
class Thing {
    int tag = tag;
    fn init(int tag) -> Self { return my; };
    fn who() -> int { return 200 + my.tag; };
};
"""

BOX = """.needs <std>
types(T)
class Box {
    T value;
    fn init(T &&value) -> Self { my.value = $value; return my; };
    fn who() -> int { return my.value.who(); };
};
"""

# gamma uses alpha's Thing bare, internally: its references must bind
# to alpha's class even when main also sees beta's Thing.
GAMMA = """.needs <std>
import Thing from "./alpha/thing";
class Wrapper {
    int inner = inner;
    fn init(int inner) -> Self { return my; };
    fn make() -> int {
        let t = new Thing(my.inner);
        const int result = t.who();
        delete t;
        return result;
    };
};
"""

NAMESPACED_MAIN = """.needs <std>
import Thing from "./alpha/thing" under alpha;
import Thing from "./beta/thing" under beta;
fn main() -> int {
    let a = new alpha.Thing(1);
    let b = new beta.Thing(2);
    assert(a.who() == 101, "alpha Thing behaves as alpha");
    assert(b.who() == 202, "beta Thing behaves as beta");
    alpha.Thing x = new alpha.Thing(9);
    beta.Thing y = new beta.Thing(9);
    assert(x.who() == 109, "namespaced declaration type alpha");
    assert(y.who() == 209, "namespaced declaration type beta");
    delete a;
    delete b;
    delete x;
    delete y;
    return 0;
};
"""

BARE_MAIN = """.needs <std>
import Thing from "./alpha/thing";
fn main() -> int {
    let a = new Thing(3);
    assert(a.who() == 103, "bare use with a single visible Thing");
    delete a;
    return 0;
};
"""

UNUSED_COLLISION_MAIN = """.needs <std>
import Thing from "./alpha/thing";
import Thing from "./beta/thing";
fn main() -> int {
    return 0;
};
"""

AMBIGUOUS_MAIN = """.needs <std>
import Thing from "./alpha/thing";
import Thing from "./beta/thing";
fn main() -> int {
    let a = new Thing(1);
    return a.who();
};
"""

DUPLICATE_MAIN = """.needs <std>
class Thing {
    int tag = tag;
    fn init(int tag) -> Self { return my; };
};
class Thing {
    int tag = tag;
    fn init(int tag) -> Self { return my; };
};
fn main() -> int {
    return 0;
};
"""

TEMPLATE_MAIN = """.needs <std>
import Thing from "./alpha/thing" under alpha;
import Thing from "./beta/thing" under beta;
import Box from "./box";
fn main() -> int {
    let ba = new Box::<alpha.Thing>(new alpha.Thing(5));
    let bb = new Box::<beta.Thing>(new beta.Thing(6));
    assert(ba.who() == 105, "Box over alpha Thing");
    assert(bb.who() == 206, "Box over beta Thing");
    delete ba;
    delete bb;
    return 0;
};
"""

TRANSITIVE_MAIN = """.needs <std>
import Thing from "./beta/thing" under beta;
import Wrapper from "./gamma";
fn main() -> int {
    let w = new Wrapper(7);
    assert(w.make() == 107, "gamma's bare Thing is alpha's Thing");
    let b = new beta.Thing(1);
    assert(b.who() == 201, "beta Thing still distinct in main");
    delete w;
    delete b;
    return 0;
};
"""

LOCAL_AND_IMPORT_MAIN = """.needs <std>
import Thing from "./alpha/thing" under alpha;
class Local {
    int tag = tag;
    fn init(int tag) -> Self { return my; };
    fn who() -> int { return 300 + my.tag; };
};
fn main() -> int {
    let a = new alpha.Thing(4);
    let l = new Local(4);
    assert(a.who() == 104, "imported Thing beside a local class");
    assert(l.who() == 304, "local class beside an import");
    delete a;
    delete l;
    return 0;
};
"""

LOCAL_AMBIGUOUS_MAIN = """.needs <std>
import Thing from "./alpha/thing";
class Thing {
    int tag = tag;
    fn init(int tag) -> Self { return my; };
    fn who() -> int { return 300 + my.tag; };
};
fn main() -> int {
    let a = new Thing(1);
    return a.who();
};
"""

# Each positive case: files to write (relative to the project src/),
# then build and run; the program must exit 0.
POSITIVE = [
    ("namespaced pair", NAMESPACED_MAIN),
    ("bare single import", BARE_MAIN),
    ("unused collision is silent", UNUSED_COLLISION_MAIN),
    ("template over two modules", TEMPLATE_MAIN),
    ("transitive bare import identity", TRANSITIVE_MAIN),
    ("local class beside namespaced import", LOCAL_AND_IMPORT_MAIN),
]

# Each negative case: the build must fail and the output must contain
# every `expect` substring.
NEGATIVE = [
    ("ambiguous bare use", AMBIGUOUS_MAIN,
     ["ambiguous", "alpha/thing", "beta/thing", "under"]),
    ("same-module duplicate", DUPLICATE_MAIN, ["already exists"]),
    ("local plus import bare use is ambiguous", LOCAL_AMBIGUOUS_MAIN,
     ["ambiguous", "alpha/thing", "under"]),
]

MODULES = {
    "alpha/thing.af": ALPHA,
    "beta/thing.af": BETA,
    "box.af": BOX,
    "gamma.af": GAMMA,
}


def write_project(project: Path, main_source: str):
    (project / "src").mkdir(parents=True)
    (project / "bin").mkdir()
    (project / "aflat.cfg").write_text("[build]\nmain = main\n")
    for rel, text in MODULES.items():
        target = project / "src" / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(text)
    (project / "src" / "main.af").write_text(main_source)


def build(project: Path):
    return subprocess.run(
        [str(ROOT / "bin/aflat"), "--no-cache", "build"],
        cwd=project, capture_output=True, text=True, timeout=300,
        preexec_fn=limits)


def main():
    for name, source in POSITIVE:
        with tempfile.TemporaryDirectory(prefix="aflat-ns-") as temporary:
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
            print(f"namespacing {name}: passed", flush=True)

    for name, source, expect in NEGATIVE:
        with tempfile.TemporaryDirectory(prefix="aflat-ns-") as temporary:
            project = Path(temporary)
            write_project(project, source)
            result = build(project)
            output = result.stdout + result.stderr
            assert result.returncode != 0, (
                f"{name}: build unexpectedly succeeded\n{output}")
            for needle in expect:
                assert needle in output, (
                    f"{name}: expected {needle!r} in build output\n{output}")
            print(f"namespacing {name}: passed", flush=True)


if __name__ == "__main__":
    main()
