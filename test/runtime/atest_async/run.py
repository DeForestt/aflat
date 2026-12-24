#!/usr/bin/env python3
"""Runtime checks for the async ATest overloads.

Program mode: main.af is an ATest program that mixes sync and
async test bodies, hooks, and fixtures against the typed ATest
signatures:

- a sync `it` whose async beforeAll/beforeEach/afterEach hooks are
  driven to completion with `run` before each phase proceeds,
- an async `it` (with a real `pause`/`await` inside) whose hooks
  and body run as one composed task,
- an async fixture setUp (registered through the `task<any><>`
  `fix` overload) consumed via getFixture from both a sync and an
  async test,
- an async hook on a parent describe running for a nested test,
- an async afterAll driven when its describe block ends,
- one deliberately failing async assertion, which must be counted
  as failed in the summary (ATest records failures in its summary
  without changing the program's exit status, so the checks below
  assert on the printed output, in order).

Run from anywhere:

    python3 test/runtime/atest_async/run.py
"""
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
AFLAT = ROOT / "bin" / "aflat"
SUITE = Path(__file__).resolve().parent

# stdout markers that must appear in this order
EXPECTED = [
    "mixed hooks",
    "it: sync body sees every hook kind",
    "✓ PASSED",
    "it: async body awaits and sees hooks",
    "✓ PASSED",
    "it: async fixture feeds a sync test",
    "✓ PASSED",
    "it: async fixture feeds an async test",
    "✓ PASSED",
    "it: failing async assertion is counted",
    "Expected 1 but got 2",
    "✗ FAILED",
    "it: parent async hooks run for nested tests",
    "✓ PASSED",
    "it: builds on first request in a sync test",
    "✓ PASSED",
    "it: async afterAll ran at describe end",
    "✓ PASSED",
    "Summary: 7 passed, 1 failed, 0 skipped (total: 8)",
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


def main() -> int:
    if not AFLAT.exists():
        print(f"aflat binary not found at {AFLAT}; build the compiler first")
        return 1
    with tempfile.TemporaryDirectory(prefix="aflat-atest-async-") as tmp:
        project = Path(tmp)
        (project / "src").mkdir()
        (project / "bin").mkdir()
        (project / "aflat.cfg").write_text("[build]\nmain = main\n")
        (project / "src" / "main.af").write_text(
            (SUITE / "main.af").read_text())
        built = subprocess.run(
            [str(AFLAT), "--no-cache", "build"],
            cwd=project,
            capture_output=True,
            text=True,
            timeout=300,
        )
        if built.returncode != 0:
            print(f"FAIL: build failed\n{built.stdout}{built.stderr}")
            annotate("atest_async build", built.stdout + built.stderr)
            return 1
        aout = project / "bin" / "a.out"
        if not aout.exists():
            print("FAIL: build produced no bin/a.out")
            annotate("atest_async build",
                     "build exited 0 but produced no bin/a.out")
            return 1
        try:
            ran = subprocess.run(
                [str(aout)],
                capture_output=True,
                text=True,
                timeout=60,
            )
        except subprocess.TimeoutExpired:
            print("FAIL: program timed out after 60s (deadlock?)")
            annotate("atest_async run", "timed out after 60s")
            return 1
        if ran.returncode != 0:
            print(f"FAIL: exited {ran.returncode}\n"
                  f"{ran.stdout}{ran.stderr}")
            annotate(f"atest_async run (exit {ran.returncode})",
                     ran.stdout + ran.stderr)
            return 1
        position = 0
        for marker in EXPECTED:
            found = ran.stdout.find(marker, position)
            if found < 0:
                print(f"FAIL: output marker missing or out of order: "
                      f"{marker!r}\n{ran.stdout}{ran.stderr}")
                annotate("atest_async output", ran.stdout + ran.stderr)
                return 1
            position = found + len(marker)
    print("PASS atest_async: typed sync/async ATest overloads drive "
          "hooks, bodies, and fixtures to completion")
    return 0


if __name__ == "__main__":
    sys.exit(main())
