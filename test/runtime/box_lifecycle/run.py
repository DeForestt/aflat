#!/usr/bin/env python3
"""Runtime checks for shared-class Box field destruction.

Two programs:

- main.af -- the Box lifecycle cases: explicit delete and scope
  exit of Box::<int> and Box::<JSON>, the sink-get patterns JSON's
  deleteBox relies on, an aliased binding (exactly-once
  destruction), and the borrowed-temporary owner for implicit
  literal-to-uni_string conversion arguments. It runs twice: once
  normally and once under MALLOC_PERTURB_=165, which poisons freed
  memory so a double destroy faults instead of passing silently.

- json_shapes.af -- the parser-level shapes: a map-of-boxes
  teardown and parse+delete over the JSON sweep's core documents,
  plus a parse with a field lookup. It runs in default mode only:
  under MALLOC_PERTURB_ this workload faults for a pre-existing
  reason that predates the Box fix (reproduced on the toolchain
  this change is stacked on), a latent poisoned read in the
  parser/map machinery that the old leaks masked by never freeing
  the memory it reads. See the header of json_shapes.af and the
  change notes.

Every case runs 100 times between af_live_blocks/af_live_bytes
snapshots and must leave a zero delta.

    python3 test/runtime/box_lifecycle/run.py
"""
import os
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
AFLAT = ROOT / "bin" / "aflat"
SUITE = Path(__file__).resolve().parent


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


def build_program(source_name: str, marker: str) -> Path | None:
    """Build one suite program in a temp project; return its binary."""
    source = (SUITE / source_name).read_text()
    tmp = tempfile.mkdtemp(prefix="box_lifecycle_")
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
        annotate(f"box_lifecycle {source_name} build",
                 built.stdout + built.stderr)
        return None
    binary = project / "bin" / "a.out"
    if not binary.exists():
        print(f"FAIL {source_name}: build produced no bin/a.out")
        annotate(f"box_lifecycle {source_name} build",
                 "build exited 0 but produced no bin/a.out")
        return None
    return binary


def run_case(binary: Path, marker: str, label: str,
             env_extra: dict) -> bool:
    env = dict(os.environ)
    env.update(env_extra)
    ran = subprocess.run(
        [str(binary)], capture_output=True, text=True, env=env,
        timeout=120,
    )
    output = ran.stdout + ran.stderr
    if ran.returncode != 0 or marker not in output:
        print(f"FAIL {label}: exit {ran.returncode}\n{output}")
        annotate(f"box_lifecycle {label}", output)
        return False
    print(f"PASS {label}")
    return True


def main() -> int:
    if not AFLAT.exists():
        print(f"aflat binary not found at {AFLAT}")
        return 1
    ok = True
    box_binary = build_program("main.af", "BOX_LIFECYCLE PASS")
    if box_binary is None:
        ok = False
    else:
        ok = run_case(box_binary, "BOX_LIFECYCLE PASS",
                      "box default", {}) and ok
        ok = run_case(box_binary, "BOX_LIFECYCLE PASS",
                      "box malloc-perturb",
                      {"MALLOC_PERTURB_": "165"}) and ok
    json_binary = build_program("json_shapes.af",
                                "BOX_LIFECYCLE_JSON PASS")
    if json_binary is None:
        ok = False
    else:
        ok = run_case(json_binary, "BOX_LIFECYCLE_JSON PASS",
                      "json-shapes default", {}) and ok
    return 0 if ok else 1


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except SystemExit:
        raise
    except Exception as exc:  # harness bug: surface it as an annotation
        annotate("box_lifecycle harness", f"{type(exc).__name__}: {exc}")
        raise
