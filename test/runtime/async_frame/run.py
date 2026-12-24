#!/usr/bin/env python3
"""Runtime checks for typed async frames.

Before the typed-frame fix, an async task's locals were a raw
snapshot of the native stack, memcpy'd into a heap buffer at every
suspension and back at resume. Values that are not byte-copyable --
a vector's inline lock state, a uni_string's inline buffer, any
pointer taken into the frame -- corrupted across suspensions. Each
program here pins one of those failure shapes in its natural,
un-worked-around form:

    locals.af     vector + uni_string locals across pauses/awaits,
                  string reassignment beside sentinel neighbors
    address.af    a frame local's address is stable across a pause
                  and usable after the resume
    chain.af      owned vector/string arguments through a three-level
                  async chain with a pause at every level
    lifecycle.af  destructors run exactly once on completion and on
                  the error path; a cancelled task leaves the runtime
                  healthy

Run from anywhere:

    python3 test/runtime/async_frame/run.py
"""
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
AFLAT = ROOT / "bin" / "aflat"
SUITE = Path(__file__).resolve().parent

PROGRAMS = {
    "locals": "async frame locals ok",
    "address": "async frame address ok",
    "chain": "async frame chain ok",
    "lifecycle": "async frame lifecycle ok",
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


def run_program(name: str, expected: str) -> bool:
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
            annotate(f"async_frame {name} build",
                     built.stdout + built.stderr)
            return False
        aout = project / "bin" / "a.out"
        if not aout.exists():
            print(f"FAIL {name}: build produced no bin/a.out")
            annotate(f"async_frame {name} build",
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
            print(f"FAIL {name}: program timed out after 120s (deadlock?)")
            annotate(f"async_frame {name} run", "timed out after 120s")
            return False
        if ran.returncode != 0:
            print(f"FAIL {name}: exited {ran.returncode}\n"
                  f"{ran.stdout}{ran.stderr}")
            annotate(f"async_frame {name} run (exit {ran.returncode})",
                     ran.stdout + ran.stderr)
            return False
        if expected not in ran.stdout:
            print(f"FAIL {name}: expected output missing {expected!r}\n"
                  f"{ran.stdout}{ran.stderr}")
            annotate(f"async_frame {name} output", ran.stdout + ran.stderr)
            return False
    print(f"PASS {name}")
    return True


def main() -> int:
    if not AFLAT.exists():
        print(f"aflat binary not found at {AFLAT}; build the compiler first")
        return 1
    ok = True
    for name, expected in PROGRAMS.items():
        ok = run_program(name, expected) and ok
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
