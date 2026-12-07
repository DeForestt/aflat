#!/usr/bin/env python3
"""Runtime checks for the synthesized shared-class lifecycle.

Shared classes without a hand-written del/endScope get both from the
compiler: del drops the owned fields, endScope runs del and releases
the heap allocation. The pass program loops stack-form holders, heap
holders, and bare containers and requires af_live_bytes to stay flat;
on a compiler without the synthesis every phase grows linearly and
the program exits non-zero. It also pins that a hand-written endScope
runs exactly once per drop (never doubled by a synthesized one).
Run from anywhere:

    python3 test/runtime/shared_lifecycle/run.py
"""
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
AFLAT = ROOT / "bin" / "aflat"
SUITE = Path(__file__).resolve().parent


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


def main() -> int:
    if not AFLAT.exists():
        print(f"aflat binary not found at {AFLAT}")
        return 1
    source = (SUITE / "main.af").read_text()
    with tempfile.TemporaryDirectory() as tmp:
        project = Path(tmp)
        (project / "src").mkdir(parents=True)
        (project / "bin").mkdir(parents=True)
        (project / "aflat.cfg").write_text("[build]\nmain = main\n")
        (project / "src" / "main.af").write_text(source)
        built = subprocess.run(
            [str(AFLAT), "--no-cache", "build"],
            cwd=project, capture_output=True, text=True)
        if built.returncode != 0:
            print(f"FAIL main: build failed\n{built.stdout}{built.stderr}")
            annotate("shared_lifecycle build", built.stdout + built.stderr)
            return 1
        ran = subprocess.run(
            [str(project / "bin" / "a.out")],
            capture_output=True, text=True)
        print(ran.stdout, end="")
        if ran.returncode != 0:
            print(f"FAIL main: exited {ran.returncode}\n{ran.stderr}")
            annotate(f"shared_lifecycle run (exit {ran.returncode})",
                     ran.stdout + ran.stderr)
            return 1
    print("PASS main")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except SystemExit:
        raise
    except Exception as exc:
        annotate("shared_lifecycle harness", f"{type(exc).__name__}: {exc}")
        raise
