#!/usr/bin/env python3
"""Runtime checks for lambda-kind overload selection.

Overload resolution used to ignore the kind of a lambda-literal
argument when choosing between candidates whose parameters differ by
function type:

    sync_first    `void<>` declared before `task<void><>`: the async
                  call committed to the sync candidate and failed
                  inside the lambda body ("cannot use void function
                  as value") instead of falling through.
    task_first    the same pair in the opposite order failed the
                  whole build with a spurious "Too many arguments
                  provided to format string".
    adr_and_task  an `adr` candidate declared first silently decayed
                  both lambda kinds; the task overload was never
                  selected for the async call.
    adr_fallback  a lone `adr` parameter accepts both kinds (hook
                  tables and registries re-type at the use site) and
                  must keep doing so.

The negative programs pin the diagnostics: a lambda of the wrong kind
for the only candidate is a clean compile error naming the mismatch.

    sync_to_task_only   sync lambda -> task-only function
    async_to_sync_only  async lambda -> sync-only function

Run from anywhere:

    python3 test/runtime/lambda_overloads/run.py
"""
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
AFLAT = ROOT / "bin" / "aflat"
SUITE = Path(__file__).resolve().parent

SPURIOUS = "Too many arguments provided to format string"

# name -> stdout markers that must appear in order
POSITIVE = {
    "sync_first": ["sync overload", "sync body", "task overload",
                   "async body", "marker=11"],
    "task_first": ["sync overload", "sync body", "task overload",
                   "async body", "marker=11"],
    "adr_fallback": ["adr overload", "adr overload", "done"],
    "adr_and_task": ["adr overload", "task overload", "async body",
                     "done"],
}

# name -> diagnostic the failed build must produce
NEGATIVE = {
    "sync_to_task_only": "cannot pass a synchronous function as argument 1",
    "async_to_sync_only": "cannot pass an async function as argument 1",
}


def annotate(title: str, text: str) -> None:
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


def run_positive(name: str, markers: list) -> bool:
    with tempfile.TemporaryDirectory() as tmp:
        project = Path(tmp)
        write_project(project, (SUITE / f"{name}.af").read_text())
        built = build(project)
        if built.returncode != 0:
            print(f"FAIL {name}: build failed\n{built.stdout}{built.stderr}")
            annotate(f"lambda_overloads {name} build",
                     built.stdout + built.stderr)
            return False
        aout = project / "bin" / "a.out"
        if not aout.exists():
            print(f"FAIL {name}: build produced no bin/a.out")
            annotate(f"lambda_overloads {name} build",
                     "build exited 0 but produced no bin/a.out")
            return False
        try:
            ran = subprocess.run(
                [str(aout)],
                capture_output=True,
                text=True,
                timeout=60,
            )
        except subprocess.TimeoutExpired:
            print(f"FAIL {name}: program timed out after 60s (deadlock?)")
            annotate(f"lambda_overloads {name} run", "timed out after 60s")
            return False
        if ran.returncode != 0:
            print(f"FAIL {name}: exited {ran.returncode}\n"
                  f"{ran.stdout}{ran.stderr}")
            annotate(f"lambda_overloads {name} run (exit {ran.returncode})",
                     ran.stdout + ran.stderr)
            return False
        position = 0
        for marker in markers:
            found = ran.stdout.find(marker, position)
            if found < 0:
                print(f"FAIL {name}: output marker missing or out of "
                      f"order: {marker!r}\n{ran.stdout}{ran.stderr}")
                annotate(f"lambda_overloads {name} output",
                         ran.stdout + ran.stderr)
                return False
            position = found + len(marker)
    print(f"PASS {name}")
    return True


def run_negative(name: str, needle: str) -> bool:
    with tempfile.TemporaryDirectory() as tmp:
        project = Path(tmp)
        write_project(project, (SUITE / f"{name}.af").read_text())
        built = build(project)
        output = built.stdout + built.stderr
        if built.returncode == 0:
            print(f"FAIL {name}: build unexpectedly succeeded")
            annotate(f"lambda_overloads {name} build", output)
            return False
        if needle not in output:
            print(f"FAIL {name}: expected diagnostic missing {needle!r}\n"
                  f"{output}")
            annotate(f"lambda_overloads {name} diagnostic", output)
            return False
        if SPURIOUS in output:
            print(f"FAIL {name}: spurious diagnostic present "
                  f"{SPURIOUS!r}\n{output}")
            annotate(f"lambda_overloads {name} diagnostic", output)
            return False
    print(f"PASS {name}")
    return True


def main() -> int:
    if not AFLAT.exists():
        print(f"aflat binary not found at {AFLAT}; build the compiler first")
        return 1
    ok = True
    for name, markers in POSITIVE.items():
        ok = run_positive(name, markers) and ok
    for name, needle in NEGATIVE.items():
        ok = run_negative(name, needle) and ok
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
