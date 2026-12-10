#!/usr/bin/env python3
"""Runtime checks for async file I/O.

The async file operations (readBytesAtAsync / writeBytesAtAsync) run
on worker threads, not io_uring, so they work where the io_uring
syscalls are filtered (Docker's default seccomp profile answers them
with ENOSYS). The program writes at explicit offsets and reads back,
pinning the round-trip contract: byte counts returned, contents
preserved, reads past the end short. Run from anywhere:

    python3 test/runtime/async_file/run.py
"""
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
AFLAT = ROOT / "bin" / "aflat"
SUITE = Path(__file__).resolve().parent

EXPECTED = "async file round trip ok"


def annotate(title: str, text: str) -> None:
    """Surface failure details as GitHub workflow annotations.

    Actions logs are not readable in every environment; lines printed
    in ::error:: workflow-command form become check-run annotations,
    which are. Keep each failure to a handful of short lines.
    """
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


def run_pass() -> bool:
    source = (SUITE / "main.af").read_text()
    with tempfile.TemporaryDirectory() as tmp:
        project = Path(tmp)
        write_project(project, source)
        built = build(project)
        if built.returncode != 0:
            print(f"FAIL main: build failed\n{built.stdout}{built.stderr}")
            annotate("async_file main build",
                     built.stdout + built.stderr)
            return False
        if not (project / "bin" / "a.out").exists():
            print("FAIL main: build produced no bin/a.out")
            annotate("async_file main build",
                     "build exited 0 but produced no bin/a.out")
            return False
        ran = subprocess.run(
            [str(project / "bin" / "a.out")],
            cwd=project,
            capture_output=True,
            text=True,
            timeout=30,
        )
        if ran.returncode != 0:
            print(f"FAIL main: exited {ran.returncode}\n"
                  f"{ran.stdout}{ran.stderr}")
            annotate(f"async_file main run (exit {ran.returncode})",
                     ran.stdout + ran.stderr)
            return False
        if EXPECTED not in ran.stdout:
            print(f"FAIL main: expected output missing {EXPECTED!r}\n"
                  f"{ran.stdout}{ran.stderr}")
            annotate("async_file main output", ran.stdout + ran.stderr)
            return False
    print("PASS main")
    return True


def main() -> int:
    if not AFLAT.exists():
        print(f"aflat binary not found at {AFLAT}; build the compiler first")
        return 1
    with tempfile.TemporaryDirectory() as tmp:
        binary = Path(tmp) / "pool-test"
        built = subprocess.run(
            ["cc", "-std=c11", "-pthread", str(SUITE / "pool.c"),
             "-o", str(binary)], capture_output=True, text=True)
        if built.returncode:
            annotate("async_file pool build", built.stdout + built.stderr)
            return 1
        try:
            subprocess.run([str(binary)], check=True, timeout=15)
        except (subprocess.CalledProcessError, subprocess.TimeoutExpired) as error:
            annotate("async_file pool", str(error))
            return 1
        print("PASS pool")
    ok = run_pass()
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
