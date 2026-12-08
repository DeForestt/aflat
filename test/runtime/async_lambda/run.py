#!/usr/bin/env python3
"""Runtime checks for async anonymous functions (`async fn` in
expression position).

Program mode: main.af exercises an async lambda in every position a
sync lambda can occupy -- bound to an inferred local and driven with
`run`, passed inline to a task-typed parameter, bound to a declared
task<...> local, awaited from inside an async function, passed as a
bare adr and re-typed at the use site (the hook-table shape), and as
a void lambda mutating through its argument (the async middleware
hook shape) -- alongside a sync lambda, unchanged. The program prints
its marker only when every value is the expected one.

Negative checks: an async lambda without an explicit return type is
rejected at compile time (its task type cannot be synthesized), and
`pause` inside a sync lambda is still rejected (the lambda parse
must not leak async context into sync bodies).

Run from anywhere:

    python3 test/runtime/async_lambda/run.py
"""
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
AFLAT = ROOT / "bin" / "aflat"
SUITE = Path(__file__).resolve().parent

EXPECTED = "async lambda ok"

NO_RETURN_TYPE = """.needs <std>
.needs <Async.gs>

fn main() -> i32 {
    const let g = async fn (const i32 v) {
        return v * 2;
    };
    return 0;
};
"""

SYNC_PAUSE = """.needs <std>
.needs <Async.gs>

fn main() -> i32 {
    const let g = fn (const i32 v) -> i32 {
        pause beginTimer(1);
        return v * 2;
    };
    return g(21);
};
"""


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


def build_project(source: str) -> subprocess.CompletedProcess:
    tmp = tempfile.TemporaryDirectory()
    project = Path(tmp.name)
    write_project(project, source)
    built = subprocess.run(
        [str(AFLAT), "--no-cache", "build"],
        cwd=project,
        capture_output=True,
        text=True,
    )
    built._tmp = tmp  # keep the directory alive for the caller
    built._project = project
    return built


def run_program() -> bool:
    built = build_project((SUITE / "main.af").read_text())
    if built.returncode != 0:
        print(f"FAIL main: build failed\n{built.stdout}{built.stderr}")
        annotate("async_lambda main build", built.stdout + built.stderr)
        return False
    aout = built._project / "bin" / "a.out"
    if not aout.exists():
        print("FAIL main: build produced no bin/a.out")
        annotate("async_lambda main build",
                 "build exited 0 but produced no bin/a.out")
        return False
    ran = subprocess.run(
        [str(aout)],
        capture_output=True,
        text=True,
    )
    if ran.returncode != 0:
        print(f"FAIL main: exited {ran.returncode}\n"
              f"{ran.stdout}{ran.stderr}")
        annotate(f"async_lambda main run (exit {ran.returncode})",
                 ran.stdout + ran.stderr)
        return False
    if EXPECTED not in ran.stdout:
        print(f"FAIL main: expected output missing {EXPECTED!r}\n"
              f"{ran.stdout}{ran.stderr}")
        annotate("async_lambda main output", ran.stdout + ran.stderr)
        return False
    print("PASS main: async lambdas run, await, and store like named async fns")
    return True


def expect_build_failure(name: str, source: str, needle: str = "") -> bool:
    built = build_project(source)
    output = built.stdout + built.stderr
    if built.returncode == 0:
        print(f"FAIL {name}: build unexpectedly succeeded")
        annotate(f"async_lambda {name}", "build exited 0; rejection expected")
        return False
    if needle and needle not in output:
        print(f"FAIL {name}: rejected, but without {needle!r}\n{output}")
        annotate(f"async_lambda {name}", output)
        return False
    print(f"PASS {name}: rejected at compile time")
    return True


def main() -> int:
    if not AFLAT.exists():
        print(f"aflat binary not found at {AFLAT}; build the compiler first")
        return 1
    ok = run_program()
    ok = expect_build_failure(
        "no-return-type", NO_RETURN_TYPE,
        "async anonymous functions require an explicit return type") and ok
    ok = expect_build_failure("sync-pause", SYNC_PAUSE) and ok
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
