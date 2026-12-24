#!/usr/bin/env python3
"""Runtime checks for owned match-scrutinee cleanup.

The pass program matches directly on owned temporaries (call results,
method results, union constructors) in every exit shape -- early
return, fallthrough, break, continue, loop return -- plus the control
shapes that must not gain a destruction (bound locals, borrowed
parameters) and a consuming match that moves its payload out. Every
case runs 100 times between af_live_blocks/af_live_bytes snapshots and
must leave a zero delta. The binary runs twice: once normally and
once under MALLOC_PERTURB_=165. Run from anywhere:

    python3 test/runtime/match_scrutinee/run.py
"""
import os
import subprocess
import sys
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


def write_project(project: Path, source: str) -> None:
    (project / "src").mkdir(parents=True)
    (project / "bin").mkdir(parents=True)
    (project / "aflat.cfg").write_text("[build]\nmain = main\n")
    (project / "src" / "main.af").write_text(source)


def run_case(binary: Path, label: str, env_extra: dict) -> bool:
    env = dict(os.environ)
    env.update(env_extra)
    ran = subprocess.run(
        [str(binary)], capture_output=True, text=True, env=env,
        timeout=120,
    )
    output = ran.stdout + ran.stderr
    if ran.returncode != 0 or "MATCH_SCRUTINEE PASS" not in output:
        print(f"FAIL {label}: exit {ran.returncode}\n{output}")
        annotate(f"match_scrutinee {label}", output)
        return False
    print(f"PASS {label}")
    return True


def main() -> int:
    if not AFLAT.exists():
        print(f"aflat binary not found at {AFLAT}")
        return 1
    source = (SUITE / "main.af").read_text()
    with tempfile.TemporaryDirectory() as tmp:
        project = Path(tmp)
        write_project(project, source)
        built = subprocess.run(
            [str(AFLAT), "--no-cache", "build"],
            cwd=project, capture_output=True, text=True,
        )
        if built.returncode != 0:
            print(f"FAIL main: build failed\n{built.stdout}{built.stderr}")
            annotate("match_scrutinee build", built.stdout + built.stderr)
            return 1
        binary = project / "bin" / "a.out"
        if not binary.exists():
            print("FAIL main: build produced no bin/a.out")
            annotate("match_scrutinee build",
                     "build exited 0 but produced no bin/a.out")
            return 1
        ok = run_case(binary, "default", {})
        ok = run_case(binary, "malloc-perturb",
                      {"MALLOC_PERTURB_": "165"}) and ok
    return 0 if ok else 1


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except SystemExit:
        raise
    except Exception as exc:  # harness bug: surface it as an annotation
        annotate("match_scrutinee harness", f"{type(exc).__name__}: {exc}")
        raise
