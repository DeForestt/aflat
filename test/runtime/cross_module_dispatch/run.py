#!/usr/bin/env python3
"""Runtime checks for cross-module generic contract defaults.

Program mode: Verbs.af defines a generic class signing the stdlib
Endpoint contract in its own module; main.af instantiates it from a
different module. The signer does not override `dispatch`, so its init
must resolve the contract's default initializer (Endpoint._call).
Before the fix, instantiating a generic Endpoint signer from another
module failed generation with "variable not found Endpoint._call":
the template's import-namespace rewrite folds the qualified method
reference into a single dotted ident, and no lookup table held that
form. The program dispatches one raw request through the default and
prints its marker only when the handler's response comes back intact.

Run from anywhere:

    python3 test/runtime/cross_module_dispatch/run.py
"""
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
AFLAT = ROOT / "bin" / "aflat"
SUITE = Path(__file__).resolve().parent

EXPECTED = "cross module dispatch ok"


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


def write_project(project: Path) -> None:
    (project / "src").mkdir(parents=True)
    (project / "bin").mkdir(parents=True)
    (project / "aflat.cfg").write_text(
        "[build]\nmain = main\n\n[dependencies]\n"
        "main = \"./src/main.af\"\nVerbs = \"./src/Verbs.af\"\n")
    (project / "src" / "main.af").write_text((SUITE / "main.af").read_text())
    (project / "src" / "Verbs.af").write_text((SUITE / "Verbs.af").read_text())


def run_program() -> bool:
    tmp = tempfile.TemporaryDirectory()
    project = Path(tmp.name)
    write_project(project)
    built = subprocess.run(
        [str(AFLAT), "--no-cache", "build"],
        cwd=project,
        capture_output=True,
        text=True,
    )
    if built.returncode != 0:
        print(f"FAIL main: build failed\n{built.stdout}{built.stderr}")
        annotate("cross_module_dispatch build", built.stdout + built.stderr)
        return False
    aout = project / "bin" / "a.out"
    if not aout.exists():
        print("FAIL main: build produced no bin/a.out")
        annotate("cross_module_dispatch build",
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
        print("FAIL main: program timed out after 120s")
        annotate("cross_module_dispatch run", "timed out after 120s")
        return False
    if ran.returncode != 0:
        print(f"FAIL main: exited {ran.returncode}\n"
              f"{ran.stdout}{ran.stderr}")
        annotate(f"cross_module_dispatch run (exit {ran.returncode})",
                 ran.stdout + ran.stderr)
        return False
    if EXPECTED not in ran.stdout:
        print(f"FAIL main: expected output missing {EXPECTED!r}\n"
              f"{ran.stdout}{ran.stderr}")
        annotate("cross_module_dispatch output", ran.stdout + ran.stderr)
        return False
    print("PASS main: cross-module generic signer resolves the "
          "Endpoint._call contract default")
    return True


def main() -> int:
    if not AFLAT.exists():
        print(f"aflat binary not found at {AFLAT}; build the compiler first")
        return 1
    return 0 if run_program() else 1


if __name__ == "__main__":
    sys.exit(main())
