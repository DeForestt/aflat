#!/usr/bin/env python3
"""Runtime checks for constant-time, length-delimited uni_string.at().

Two programs:

- main.af -- the indexing contract: bounds (empty, negative, == len,
  beyond), at()/try_at() agreement, raw UTF-8 byte indexing, growth,
  append, copy, clear, and the embedded-NUL case. Indexing is
  length-delimited over the stored size: an embedded NUL is an
  ordinary byte and bytes after it are visible. (Before the fix,
  at() delegated to strings.str_at, which rescanned the C string to
  its first NUL on every call -- O(n) per access, and bytes after an
  embedded NUL read as '\\0'.) Runs normally and under
  MALLOC_PERTURB_=165.

- json_long.af -- the motivating workload: a 16 KiB string field
  parsed 50 times with a decoded-length checksum and a zero
  retained-allocation assertion, plus a raw-NUL JSON input that must
  be rejected as malformed. Runs in default mode only, matching the
  box_lifecycle suite's documented pre-existing MALLOC_PERTURB_
  limitation in the JSON workload. The harness prints the wall time
  for visibility; it is not asserted (shared CI runners are noisy).

    python3 test/runtime/uni_string_at/run.py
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


def build_program(source_name: str) -> Path | None:
    source = (SUITE / source_name).read_text()
    tmp = tempfile.mkdtemp(prefix="uni_string_at_")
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
        print(f"FAIL {source_name}: build failed\n"
              f"{built.stdout}{built.stderr}")
        annotate(f"uni_string_at {source_name} build",
                 built.stdout + built.stderr)
        return None
    binary = project / "bin" / "a.out"
    if not binary.exists():
        print(f"FAIL {source_name}: build produced no bin/a.out")
        annotate(f"uni_string_at {source_name} build",
                 "build exited 0 but produced no bin/a.out")
        return None
    return binary


def run_case(binary: Path, marker: str, label: str,
             env_extra: dict) -> bool:
    env = dict(os.environ)
    env.update(env_extra)
    start = time.time()
    ran = subprocess.run(
        [str(binary)], capture_output=True, text=True, env=env,
        timeout=300,
    )
    elapsed = time.time() - start
    output = ran.stdout + ran.stderr
    if ran.returncode != 0 or marker not in output:
        print(f"FAIL {label}: exit {ran.returncode}\n{output}")
        annotate(f"uni_string_at {label}", output)
        return False
    print(f"PASS {label} ({elapsed:.2f}s)")
    return True


def main() -> int:
    if not AFLAT.exists():
        print(f"aflat binary not found at {AFLAT}")
        return 1
    ok = True
    binary = build_program("main.af")
    if binary is None:
        ok = False
    else:
        ok = run_case(binary, "UNI_STRING_AT PASS",
                      "indexing default", {}) and ok
        ok = run_case(binary, "UNI_STRING_AT PASS",
                      "indexing malloc-perturb",
                      {"MALLOC_PERTURB_": "165"}) and ok
    json_binary = build_program("json_long.af")
    if json_binary is None:
        ok = False
    else:
        ok = run_case(json_binary, "UNI_STRING_AT_JSON PASS",
                      "json-long default", {}) and ok
    return 0 if ok else 1


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except SystemExit:
        raise
    except Exception as exc:
        annotate("uni_string_at harness", f"{type(exc).__name__}: {exc}")
        raise
