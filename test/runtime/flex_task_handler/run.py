#!/usr/bin/env python3
"""Runtime checks for flex (function-pointer) types with task returns.

Two halves:

* Library mode: library_module.af declares a task<result<...>> flex
  handler in a contract field, a constructor parameter, and a local
  inside an async method, and is compiled standalone with
  `aflat <file> -o <lib>.s` -- the way stdlib modules are built. The
  task<...> return type is synthesized by the compiler as a string;
  before the fix it was never registered as a type, so every one of
  these positions failed to parse or resolve in a standalone build.
* Program mode: main.af stores an async handler in a Dispatcher class
  and awaits it at dispatch in a project build; the program prints a
  marker only when the awaited result is the expected value.

Run from anywhere:

    python3 test/runtime/flex_task_handler/run.py
"""
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
AFLAT = ROOT / "bin" / "aflat"
SUITE = Path(__file__).resolve().parent

EXPECTED = "flex task handler ok"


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


def compile_library_module() -> bool:
    source = SUITE / "library_module.af"
    with tempfile.TemporaryDirectory() as tmp:
        output = Path(tmp) / "library_module.s"
        built = subprocess.run(
            [str(AFLAT), str(source), "-o", str(output)],
            capture_output=True,
            text=True,
        )
        if built.returncode != 0:
            print(f"FAIL library module: standalone build failed\n"
                  f"{built.stdout}{built.stderr}")
            annotate("flex_task_handler library build",
                     built.stdout + built.stderr)
            return False
    print("PASS library module")
    return True


def write_project(project: Path, source: str) -> None:
    (project / "src").mkdir(parents=True)
    (project / "bin").mkdir(parents=True)
    (project / "aflat.cfg").write_text("[build]\nmain = main\n")
    (project / "src" / "main.af").write_text(source)


def run_program() -> bool:
    source = (SUITE / "main.af").read_text()
    with tempfile.TemporaryDirectory() as tmp:
        project = Path(tmp)
        write_project(project, source)
        built = subprocess.run(
            [str(AFLAT), "--no-cache", "build"],
            cwd=project,
            capture_output=True,
            text=True,
        )
        if built.returncode != 0:
            print(f"FAIL main: build failed\n{built.stdout}{built.stderr}")
            annotate("flex_task_handler main build",
                     built.stdout + built.stderr)
            return False
        if not (project / "bin" / "a.out").exists():
            print("FAIL main: build produced no bin/a.out")
            annotate("flex_task_handler main build",
                     "build exited 0 but produced no bin/a.out")
            return False
        ran = subprocess.run(
            [str(project / "bin" / "a.out")],
            capture_output=True,
            text=True,
        )
        if ran.returncode != 0:
            print(f"FAIL main: exited {ran.returncode}\n"
                  f"{ran.stdout}{ran.stderr}")
            annotate(f"flex_task_handler main run (exit {ran.returncode})",
                     ran.stdout + ran.stderr)
            return False
        if EXPECTED not in ran.stdout:
            print(f"FAIL main: expected output missing {EXPECTED!r}\n"
                  f"{ran.stdout}{ran.stderr}")
            annotate("flex_task_handler main output", ran.stdout + ran.stderr)
            return False
    print("PASS main")
    return True


def main() -> int:
    if not AFLAT.exists():
        print(f"aflat binary not found at {AFLAT}; build the compiler first")
        return 1
    ok = compile_library_module()
    ok = run_program() and ok
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
