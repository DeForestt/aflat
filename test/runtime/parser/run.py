#!/usr/bin/env python3
"""Runtime checks for statement parsing around `!` and call args.

Pass programs pin the discarded-bubble defects: a statement-level
`call()!;` used to end the function body's parse at the `!`, so the
rest of the body was reparsed outside the function — in an async fn
the next await failed with "await may only be used inside an async
fn" (findings #3 and #4, one root), and in a sync fn a following
return reported "cannot return outside of a function". They also
pin parenthesized call arguments (finding #6). The fail program
guards the await check itself: await in a non-async fn must still
be rejected. Run from anywhere:

    python3 test/runtime/parser/run.py [name-filter ...]
"""
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
AFLAT = ROOT / "bin" / "aflat"
SUITE = Path(__file__).resolve().parent

PASS_PROGRAMS = [
    "paren_call_arg",
    "discarded_bang_between_awaits",
    "async_bang_continuation",
    "sync_bang_continuation",
    "if_branch_bang_then_await",
    "bare_if_await_return",
]

FAIL_PROGRAMS = {
    "await_outside_async": (
        ".needs <std>\n"
        "import {reject, resultWrapper} from \"Utils/result\" under result;\n"
        "async fn g() -> bool! { return true; };\n"
        "fn f() -> i32 {\n"
        "    let x = (await g())!;\n"
        "    return 0;\n"
        "};\n"
        "fn main() -> i32 { return 0; };\n",
        ["await may only be used inside an async fn"],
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
            annotate(f"parser {name} build", built.stdout + built.stderr)
            return False
        if not (project / "bin" / "a.out").exists():
            print(f"FAIL {name}: build produced no bin/a.out")
            annotate(f"parser {name} build",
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
            annotate(f"parser {name} run (exit {ran.returncode})",
                     ran.stdout + ran.stderr)
            return False
    print(f"PASS {name}")
    return True


def run_fail(name: str, source: str, needles: list) -> bool:
    with tempfile.TemporaryDirectory() as tmp:
        project = Path(tmp)
        write_project(project, source)
        built = build(project)
        output = built.stdout + built.stderr
        if built.returncode == 0:
            print(f"FAIL {name}: expected a compile error, build succeeded")
            annotate(f"parser {name}",
                     "expected a compile error, build succeeded")
            return False
        missing = [n for n in needles if n not in output]
        if missing:
            print(f"FAIL {name}: diagnostic missing {missing}\n{output}")
            annotate(f"parser {name} missing {missing}", output)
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
    for name, (source, needles) in FAIL_PROGRAMS.items():
        if filters and not any(f in name for f in filters):
            continue
        ok = run_fail(name, source, needles) and ok
    return 0 if ok else 1


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except SystemExit:
        raise
    except Exception as exc:  # harness bug: surface it as an annotation
        annotate("parser harness", f"{type(exc).__name__}: {exc}")
        raise
