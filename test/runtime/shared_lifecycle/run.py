#!/usr/bin/env python3
"""Runtime checks for the shared-class lifecycle contract.

Shared is the escape hatch from the unique ownership system: the
compiler synthesizes no lifecycle for shared classes. The pass program
pins the contract from the author's side: a shared class with a
hand-written del/endScope (the Result shape) releases its fields and
shell on drop (af_live_bytes flat over stack-form holders, heap
holders, and bare containers), a hand-written endScope runs exactly
once per drop, and a class that declares itself unmanaged with an
empty endScope compiles as-is. The fail program pins the other side:
a shared class that owns class-typed fields but engages no lifecycle
at all must not compile, and the diagnostic must name the remedy.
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


def build_project(source_name: str, tmp: str) -> subprocess.CompletedProcess:
    project = Path(tmp)
    (project / "src").mkdir(parents=True)
    (project / "bin").mkdir(parents=True)
    (project / "aflat.cfg").write_text("[build]\nmain = main\n")
    (project / "src" / "main.af").write_text((SUITE / source_name).read_text())
    return subprocess.run(
        [str(AFLAT), "--no-cache", "build"],
        cwd=project, capture_output=True, text=True)


def main() -> int:
    if not AFLAT.exists():
        print(f"aflat binary not found at {AFLAT}")
        return 1
    with tempfile.TemporaryDirectory() as tmp:
        built = build_project("main.af", tmp)
        if built.returncode != 0:
            print(f"FAIL main: build failed\n{built.stdout}{built.stderr}")
            annotate("shared_lifecycle build", built.stdout + built.stderr)
            return 1
        ran = subprocess.run(
            [str(Path(tmp) / "bin" / "a.out")],
            capture_output=True, text=True)
        print(ran.stdout, end="")
        if ran.returncode != 0:
            print(f"FAIL main: exited {ran.returncode}\n{ran.stderr}")
            annotate(f"shared_lifecycle run (exit {ran.returncode})",
                     ran.stdout + ran.stderr)
            return 1
    print("PASS main")
    with tempfile.TemporaryDirectory() as tmp:
        built = build_project("bad.af", tmp)
        output = built.stdout + built.stderr
        if built.returncode == 0:
            print("FAIL bad: lifecycle-less shared class compiled")
            annotate("shared_lifecycle negative build", output)
            return 1
        if "defines no lifecycle" not in output:
            print(f"FAIL bad: diagnostic missing from output\n{output}")
            annotate("shared_lifecycle negative diagnostic", output)
            return 1
    print("PASS bad (diagnostic fired)")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except SystemExit:
        raise
    except Exception as exc:
        annotate("shared_lifecycle harness", f"{type(exc).__name__}: {exc}")
        raise
