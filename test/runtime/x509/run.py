#!/usr/bin/env python3
"""Runtime checks for the X.509 module (libraries/std/src/X509.af).

gen_fixtures.py builds a small PKI with OpenSSL: an RSA root, an
EC P-256 intermediate, an RSA leaf under it, plus an unrelated
"evil" root and leaf. main.af parses the certificates with
x509_parse and verifies chains with x509_verify_chain: the good
chain verifies; wrong hostname, an untrusted root, and a tampered
signature all reject; the system bundle loads and parses. Run
from anywhere:

    python3 test/runtime/x509/run.py
"""
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
AFLAT = ROOT / "bin" / "aflat"
SUITE = Path(__file__).resolve().parent

EXPECTED = "x509 checks ok"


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


def run_pass() -> bool:
    with tempfile.TemporaryDirectory() as tmp:
        fixtures = Path(tmp) / "fixtures"
        gen = subprocess.run(
            [sys.executable, str(SUITE / "gen_fixtures.py"), str(fixtures)],
            capture_output=True,
            text=True,
        )
        if gen.returncode != 0:
            print(f"FAIL main: fixture generation failed\n"
                  f"{gen.stdout}{gen.stderr}")
            annotate("x509 fixture generation", gen.stdout + gen.stderr)
            return False
        project = Path(tmp) / "proj"
        write_project(project, (SUITE / "main.af").read_text())
        # The check program reads its fixtures relative to the CWD.
        for fixture in fixtures.iterdir():
            (project / fixture.name).write_bytes(fixture.read_bytes())
        built = build(project)
        if built.returncode != 0:
            print(f"FAIL main: build failed\n{built.stdout}{built.stderr}")
            annotate("x509 main build", built.stdout + built.stderr)
            return False
        if not (project / "bin" / "a.out").exists():
            print("FAIL main: build produced no bin/a.out")
            annotate("x509 main build",
                     "build exited 0 but produced no bin/a.out")
            return False
        ran = subprocess.run(
            [str(project / "bin" / "a.out")],
            cwd=project,
            capture_output=True,
            text=True,
        )
        if ran.returncode != 0:
            print(f"FAIL main: exited {ran.returncode}\n"
                  f"{ran.stdout}{ran.stderr}")
            annotate(f"x509 main run (exit {ran.returncode})",
                     ran.stdout + ran.stderr)
            return False
        if EXPECTED not in ran.stdout:
            print(f"FAIL main: expected output missing {EXPECTED!r}\n"
                  f"{ran.stdout}{ran.stderr}")
            annotate("x509 main output", ran.stdout + ran.stderr)
            return False
    print("PASS main")
    return True


def main() -> int:
    if not AFLAT.exists():
        print(f"aflat binary not found at {AFLAT}; build the compiler first")
        return 1
    ok = run_pass()
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
