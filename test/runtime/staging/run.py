#!/usr/bin/env python3
"""Runtime checks for expression staging and cast-operand handling.

Each pass program pins one of the staging-family defects: a division
or modulo whose divisor is a call or a cast used to run on the
divisor's own value (the dividend staged in %rax was overwritten
while the divisor was generated); a bare type name as a cast operand
(the sizeof form) was rejected outside the one stdlib idiom that
happened to work, and inside generic classes in both its plain and
`as wrap` forms; and a cast on a call-on-call chain was rejected
with "Cannot extend an expression of this type". Run from anywhere:

    python3 test/runtime/staging/run.py [name-filter ...]

With no arguments every program runs; with arguments only programs
whose name contains one of the arguments run.
"""
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
AFLAT = ROOT / "bin" / "aflat"
SUITE = Path(__file__).resolve().parent

PASS_PROGRAMS = [
    "div_call_divisor",
    "mod_call_divisor",
    "div_typename_operand",
    "div_literal_casts",
    "generic_wrap_cast",
    "typename_plain_cast",
    "generic_plain_cast",
    "cast_on_chained_call",
    "cast_on_method_call",
    "cast_on_namespaced_call",
]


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
    # Same project shape as the other runtime suites: an INI config
    # and a pre-created bin directory.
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
            annotate(f"staging {name} build", built.stdout + built.stderr)
            return False
        if not (project / "bin" / "a.out").exists():
            print(f"FAIL {name}: build produced no bin/a.out")
            annotate(f"staging {name} build",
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
            annotate(f"staging {name} run (exit {ran.returncode})",
                     ran.stdout + ran.stderr)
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
    return 0 if ok else 1


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except SystemExit:
        raise
    except Exception as exc:  # harness bug: surface it as an annotation
        annotate("staging harness", f"{type(exc).__name__}: {exc}")
        raise
