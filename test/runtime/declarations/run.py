#!/usr/bin/env python3
"""Runtime checks for declaration registration after failed checks.

Finding #5 (F2) reported block-scoped locals in async fns as "not
found" after a subsequent await. The mechanism was not async at
all: declaration generation reports check failures by throwing, the
statement walker catches and moves on, and a declaration whose
initializer failed a check never registered its symbol — so every
later use reported a misleading "variable not found" on top of the
real diagnostic, in sync and async bodies alike. The pass programs
pin the block-local shapes that were reported lost; the fail
programs pin the cascade itself: exactly the primary diagnostic,
and no "variable not found" anywhere. Run from anywhere:

    python3 test/runtime/declarations/run.py [name-filter ...]
"""
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
AFLAT = ROOT / "bin" / "aflat"
SUITE = Path(__file__).resolve().parent

PASS_PROGRAMS = [
    "block_locals_across_awaits",
    "class_locals_across_awaits",
    "loop_branch_locals",
    "many_states_block_locals",
]

# name -> (source, required needles, forbidden needles)
FAIL_PROGRAMS = {
    "await_result_typed_decl": (
        ".needs <std>\n"
        "import {reject, resultWrapper} from \"Utils/result\" under result;\n"
        "unique class Reader {\n"
        "  fn init() -> Self { return my; };\n"
        "  async fn read(i32 base, i32 size) -> i64! { return 8; };\n"
        "};\n"
        "async fn f() -> i32! {\n"
        "  let r = new Reader();\n"
        "  const i32 base = 3;\n"
        "  const i64 n = await r.read(base, 8);\n"
        "  if n != 8 { return 0; };\n"
        "  return base + 1;\n"
        "};\n"
        "fn main() -> i32 { return 0; };\n",
        ["cannot be assigned to type result<i64>"],
        ["variable not found"],
    ),
    "sync_result_typed_decl": (
        ".needs <std>\n"
        "import {reject, resultWrapper} from \"Utils/result\" under result;\n"
        "fn store() -> i64! { return 8; };\n"
        "fn f() -> i32 {\n"
        "  const i64 n = store();\n"
        "  if n != 8 { return 0; };\n"
        "  return 1;\n"
        "};\n"
        "fn main() -> i32 { return 0; };\n",
        ["cannot be assigned to type result<i64>"],
        ["variable not found"],
    ),
}


def annotate(title: str, text: str) -> None:
    """Surface failure details as GitHub workflow annotations."""
    def esc(s: str) -> str:
        return (s.replace("%", "%25").replace("\r", "%0D")
                 .replace("\n", "%0A"))
    def esc_prop(s: str) -> str:
        return esc(s).replace(":", "%3A").replace(",", "%2C")
    lines = [ln for ln in text.splitlines() if ln.strip()][:10]
    if not lines:
        lines = ["(no output)"]
    for ln in lines:
        print(f"::error title={esc_prop(title)}::{esc(ln[:400])}",
              flush=True)


def write_project(project: Path, source: str) -> None:
    (project / "src").mkdir(parents=True)
    (project / "bin").mkdir(parents=True)
    (project / "aflat.cfg").write_text("[build]\nmain = main\n")
    (project / "src" / "main.af").write_text(source)


def build(project: Path) -> subprocess.CompletedProcess:
    return subprocess.run(
        [str(AFLAT), "--no-cache", "build"],
        cwd=project,
        capture_output=True,
        text=True,
    )


def run_pass(name: str) -> bool:
    source = (SUITE / f"{name}.af").read_text()
    with tempfile.TemporaryDirectory() as tmp:
        project = Path(tmp)
        write_project(project, source)
        built = build(project)
        if built.returncode != 0:
            print(f"FAIL {name}: build failed\n{built.stdout}{built.stderr}")
            annotate(f"declarations {name} build",
                     built.stdout + built.stderr)
            return False
        if not (project / "bin" / "a.out").exists():
            print(f"FAIL {name}: build produced no bin/a.out")
            annotate(f"declarations {name} build",
                     "build exited 0 but produced no bin/a.out")
            return False
        ran = subprocess.run(
            [str(project / "bin" / "a.out")],
            capture_output=True,
            text=True,
        )
        if ran.returncode != 0:
            print(f"FAIL {name}: exited {ran.returncode}\n"
                  f"{ran.stdout}{ran.stderr}")
            annotate(f"declarations {name} run (exit {ran.returncode})",
                     ran.stdout + ran.stderr)
            return False
    print(f"PASS {name}")
    return True


def run_fail(name: str, source: str, needles: list,
             forbidden: list) -> bool:
    with tempfile.TemporaryDirectory() as tmp:
        project = Path(tmp)
        write_project(project, source)
        built = build(project)
        output = built.stdout + built.stderr
        if built.returncode == 0:
            print(f"FAIL {name}: expected a compile error, build succeeded")
            annotate(f"declarations {name}",
                     "expected a compile error, build succeeded")
            return False
        missing = [n for n in needles if n not in output]
        if missing:
            print(f"FAIL {name}: diagnostic missing {missing}\n{output}")
            annotate(f"declarations {name} missing {missing}", output)
            return False
        present = [n for n in forbidden if n in output]
        if present:
            print(f"FAIL {name}: forbidden diagnostic present {present}\n"
                  f"{output}")
            annotate(f"declarations {name} forbidden {present}", output)
            return False
    print(f"PASS {name}")
    return True


def main() -> int:
    if not AFLAT.exists():
        print(f"aflat binary not found at {AFLAT}")
        return 1
    filters = sys.argv[1:]
    ok = True
    for name in PASS_PROGRAMS:
        if filters and not any(f in name for f in filters):
            continue
        ok = run_pass(name) and ok
    for name, (source, needles, forbidden) in FAIL_PROGRAMS.items():
        if filters and not any(f in name for f in filters):
            continue
        ok = run_fail(name, source, needles, forbidden) and ok
    return 0 if ok else 1


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except SystemExit:
        raise
    except Exception as exc:  # harness bug: surface it as an annotation
        annotate("declarations harness", f"{type(exc).__name__}: {exc}")
        raise
