#!/usr/bin/env python3
"""Runtime checks for AsyncLock task ownership.

Program mode: main.af runs four detached tasks that share one counter
under one AsyncLock, yielding inside the guard between the read and the
write -- the exact shape the old recursive-pthread-mutex implementation
failed to serialize (a second task on the same scheduler thread
"re-entered" the first task's hold, so tryLock never failed and updates
were lost). It then checks nested holds across an await boundary: a
helper task awaited under a held guard re-enters by count, while an
independent task waits for both holds to release. The program prints
its marker only when the counter is exact and the event order is the
expected one. A deadlock (an owner record never cleared, a waiter never
woken) surfaces as a timeout or a missing marker, not a hang.

Run from anywhere:

    python3 test/runtime/async_lock/run.py
"""
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
AFLAT = ROOT / "bin" / "aflat"
SUITE = Path(__file__).resolve().parent

EXPECTED = "async lock ok"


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


def run_program() -> bool:
    tmp = tempfile.TemporaryDirectory()
    project = Path(tmp.name)
    write_project(project, (SUITE / "main.af").read_text())
    built = subprocess.run(
        [str(AFLAT), "--no-cache", "build"],
        cwd=project,
        capture_output=True,
        text=True,
    )
    if built.returncode != 0:
        print(f"FAIL main: build failed\n{built.stdout}{built.stderr}")
        annotate("async_lock main build", built.stdout + built.stderr)
        return False
    aout = project / "bin" / "a.out"
    if not aout.exists():
        print("FAIL main: build produced no bin/a.out")
        annotate("async_lock main build",
                 "build exited 0 but produced no bin/a.out")
        return False
    try:
        ran = subprocess.run(
            [str(aout)],
            capture_output=True,
            text=True,
            timeout=120,
        )
    except subprocess.TimeoutExpired:
        print("FAIL main: program timed out after 120s (deadlock?)")
        annotate("async_lock main run", "timed out after 120s")
        return False
    if ran.returncode != 0:
        print(f"FAIL main: exited {ran.returncode}\n"
              f"{ran.stdout}{ran.stderr}")
        annotate(f"async_lock main run (exit {ran.returncode})",
                 ran.stdout + ran.stderr)
        return False
    if EXPECTED not in ran.stdout:
        print(f"FAIL main: expected output missing {EXPECTED!r}\n"
              f"{ran.stdout}{ran.stderr}")
        annotate("async_lock main output", ran.stdout + ran.stderr)
        return False
    print("PASS main: AsyncLock serializes tasks, nests by await chain")
    return True


def main() -> int:
    if not AFLAT.exists():
        print(f"aflat binary not found at {AFLAT}; build the compiler first")
        return 1
    return 0 if run_program() else 1


if __name__ == "__main__":
    sys.exit(main())
