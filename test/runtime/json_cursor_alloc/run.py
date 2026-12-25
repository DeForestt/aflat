#!/usr/bin/env python3
"""Runtime check that the JSON ParseCursor does not allocate per char.

main.af parses a 16 KiB string field 50 times and asserts:
- the decoded-length checksum is exact,
- total allocations stay under 500 per parse (a plain
  option::<char> cursor return heap-boxes one option per character
  read and measures ~16,500 per parse on this workload; the local
  option return measures ~87 per parse, all for the JSON values
  themselves),
- zero retained blocks/bytes afterwards.

Runs in default mode only, matching the box_lifecycle suite's
documented pre-existing MALLOC_PERTURB_ limitation in the JSON
workload.

    python3 test/runtime/json_cursor_alloc/run.py
"""
import os
import subprocess
import tempfile
import time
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
    tmp = tempfile.mkdtemp(prefix="json_cursor_alloc_")
    project = Path(tmp)
    (project / "src").mkdir(parents=True)
    (project / "bin").mkdir(parents=True)
    (project / "aflat.cfg").write_text("[build]\nmain = main\n")
    (project / "src" / "main.af").write_text(source)
    built = subprocess.run(
        [str(AFLAT), "--no-cache", "build"],
        cwd=project, capture_output=True, text=True,
    )
    if built.returncode != 0:
        print(f"FAIL main.af: build failed\n{built.stdout}{built.stderr}")
        annotate("json_cursor_alloc build", built.stdout + built.stderr)
        return 1
    binary = project / "bin" / "a.out"
    if not binary.exists():
        print("FAIL main.af: build produced no bin/a.out")
        annotate("json_cursor_alloc build",
                 "build exited 0 but produced no bin/a.out")
        return 1
    start = time.time()
    ran = subprocess.run(
        [str(binary)], capture_output=True, text=True,
        env=dict(os.environ), timeout=300,
    )
    elapsed = time.time() - start
    output = ran.stdout + ran.stderr
    if ran.returncode != 0 or "JSON_CURSOR_ALLOC PASS" not in output:
        print(f"FAIL json-cursor-alloc: exit {ran.returncode}\n{output}")
        annotate("json_cursor_alloc", output)
        return 1
    print(f"PASS json-cursor-alloc ({elapsed:.2f}s)")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except SystemExit:
        raise
    except Exception as exc:
        annotate("json_cursor_alloc harness", f"{type(exc).__name__}: {exc}")
        raise
