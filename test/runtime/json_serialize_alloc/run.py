#!/usr/bin/env python3
"""Runtime check that JSON stringify is allocation-flat.

main.af stringifies flat, wide, deep, long-string, and pretty
workloads plus a JsonSerializable DTO and asserts:
- the output-length checksums are exact,
- stringify allocations stay under the per-workload bounds in
  main.af (measured: 2 per stringify on every document workload --
  the returned uni_string object plus its single reserved buffer,
  with zero per-node cost; 1 for the local-bound overload; pre-fix
  workloads measured 11 to 1,211 per call),
- DTO serialize + stringify stays under 85 allocations per call
  (measured 77, the cost of building the JSON tree itself; a
  hand-built tree with the same set()s measures the identical 77),
- zero retained blocks/bytes afterwards.

Runs in default mode only, matching the box_lifecycle suite's
documented pre-existing MALLOC_PERTURB_ limitation in the JSON
workload.

    python3 test/runtime/json_serialize_alloc/run.py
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
    tmp = tempfile.mkdtemp(prefix="json_serialize_alloc_")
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
        annotate("json_serialize_alloc build", built.stdout + built.stderr)
        return 1
    binary = project / "bin" / "a.out"
    if not binary.exists():
        print("FAIL main.af: build produced no bin/a.out")
        annotate("json_serialize_alloc build",
                 "build exited 0 but produced no bin/a.out")
        return 1
    start = time.time()
    ran = subprocess.run(
        [str(binary)], capture_output=True, text=True,
        env=dict(os.environ), timeout=300,
    )
    elapsed = time.time() - start
    output = ran.stdout + ran.stderr
    if ran.returncode != 0 or "JSON_SERIALIZE_ALLOC PASS" not in output:
        print(f"FAIL json-serialize-alloc: exit {ran.returncode}\n{output}")
        annotate("json_serialize_alloc", output)
        return 1
    print(f"PASS json-serialize-alloc ({elapsed:.2f}s)")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except SystemExit:
        raise
    except Exception as exc:
        annotate("json_serialize_alloc harness", f"{type(exc).__name__}: {exc}")
        raise
