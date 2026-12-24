#!/usr/bin/env python3
"""Runtime checks for panics inside async tasks.

`panic()` (and `assert()`) end in `sys_exit`, which used to issue
syscall 60 (`exit`) -- that terminates only the calling thread.
Inside a task body the calling thread is the async scheduler, so
the task was stranded mid-body, its completion never fired, and
`run`/`await` hung forever. `sys_exit` now issues syscall 231
(`exit_group`): a panic is process-fatal from any thread, exactly
like a synchronous panic on the main thread.

    run_panics      a task driven by `run` panics: the message
                    prints and the process exits promptly with the
                    panic's exit code (1) instead of hanging.
    await_panics    a panicking task awaited from another async
                    function: the process exits at the panic site;
                    the awaiting body never resumes.
    detached_panics a spawned, never-awaited task panics: no waiter
                    exists, so the process still exits 1 at the
                    panic site, with unrelated work in flight.

Every program runs under a short subprocess timeout: a regression
back to the hang fails the case instead of hanging the suite.

Run from anywhere:

    python3 test/runtime/task_panic/run.py
"""
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
AFLAT = ROOT / "bin" / "aflat"
SUITE = Path(__file__).resolve().parent

TIMEOUT = 30

# name -> (expected exit code, required stdout markers,
#          forbidden stdout markers)
CASES = {
    "run_panics": (1, ["before run", "Panic:", "task body blew up"],
                   ["after run"]),
    "await_panics": (1, ["before run", "Panic:", "inner task blew up"],
                     ["outer survived", "after run"]),
    "detached_panics": (1, ["Panic:", "detached task blew up"],
                        ["main done"]),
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


def run_case(name: str, expected: tuple) -> bool:
    exit_code, required, forbidden = expected
    with tempfile.TemporaryDirectory() as tmp:
        project = Path(tmp)
        write_project(project, (SUITE / f"{name}.af").read_text())
        built = subprocess.run(
            [str(AFLAT), "--no-cache", "build"],
            cwd=project,
            capture_output=True,
            text=True,
        )
        if built.returncode != 0:
            print(f"FAIL {name}: build failed\n{built.stdout}{built.stderr}")
            annotate(f"task_panic {name} build",
                     built.stdout + built.stderr)
            return False
        aout = project / "bin" / "a.out"
        if not aout.exists():
            print(f"FAIL {name}: build produced no bin/a.out")
            annotate(f"task_panic {name} build",
                     "build exited 0 but produced no bin/a.out")
            return False
        try:
            ran = subprocess.run(
                [str(aout)],
                capture_output=True,
                text=True,
                timeout=TIMEOUT,
            )
        except subprocess.TimeoutExpired:
            print(f"FAIL {name}: program timed out after {TIMEOUT}s "
                  "(the panic hang is back)")
            annotate(f"task_panic {name} run",
                     f"timed out after {TIMEOUT}s")
            return False
        if ran.returncode != exit_code:
            print(f"FAIL {name}: exited {ran.returncode}, expected "
                  f"{exit_code}\n{ran.stdout}{ran.stderr}")
            annotate(f"task_panic {name} run (exit {ran.returncode})",
                     ran.stdout + ran.stderr)
            return False
        for marker in required:
            if marker not in ran.stdout:
                print(f"FAIL {name}: expected output missing {marker!r}\n"
                      f"{ran.stdout}{ran.stderr}")
                annotate(f"task_panic {name} output",
                         ran.stdout + ran.stderr)
                return False
        for marker in forbidden:
            if marker in ran.stdout:
                print(f"FAIL {name}: forbidden output present {marker!r}\n"
                      f"{ran.stdout}{ran.stderr}")
                annotate(f"task_panic {name} output",
                         ran.stdout + ran.stderr)
                return False
    print(f"PASS {name}")
    return True


def main() -> int:
    if not AFLAT.exists():
        print(f"aflat binary not found at {AFLAT}; build the compiler first")
        return 1
    ok = True
    for name, expected in CASES.items():
        ok = run_case(name, expected) and ok
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
