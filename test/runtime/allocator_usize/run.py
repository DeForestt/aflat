#!/usr/bin/env python3
"""Runtime checks for the usize allocator interface.

The pass program holds every allocator size in a usize variable end to
end; it only builds against the widened af_malloc / af_realloc /
af_memcpy signatures. The fail programs pin the other direction: a
typed int byte count no longer converts implicitly to the usize
parameters. Run from anywhere:

    python3 test/runtime/allocator_usize/run.py
"""
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
AFLAT = ROOT / "bin" / "aflat"
SUITE = Path(__file__).resolve().parent

FAIL_PROGRAMS = {
    "arg_int_to_af_malloc": (
        ".needs <std>\n"
        "fn main() -> int {\n"
        "    const int n = 64;\n"
        "    const adr p = af_malloc(n);\n"
        "    return 0;\n"
        "};\n",
        ["cannot implicitly convert"],
    ),
    "arg_int_to_af_memcpy": (
        ".needs <std>\n"
        "fn main() -> int {\n"
        "    const int n = 64;\n"
        "    const adr dst = af_malloc(64);\n"
        "    const adr src = af_malloc(64);\n"
        "    af_memcpy(dst, src, n);\n"
        "    return 0;\n"
        "};\n",
        ["cannot implicitly convert"],
    ),
    "arg_int_to_af_realloc": (
        ".needs <std>\n"
        "fn main() -> int {\n"
        "    const int n = 64;\n"
        "    const adr p = af_malloc(64);\n"
        "    const adr q = af_realloc(p, n);\n"
        "    return 0;\n"
        "};\n",
        ["cannot implicitly convert"],
    ),
}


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
            annotate("allocator_usize main build",
                     built.stdout + built.stderr)
            return False
        if not (project / "bin" / "a.out").exists():
            print("FAIL main: build produced no bin/a.out")
            annotate("allocator_usize main build",
                     "build exited 0 but produced no bin/a.out")
            return False
        ran = subprocess.run(
            [str(project / "bin" / "a.out")],
            capture_output=True,
            text=True,
        )
        if ran.returncode != 0:
            print(f"FAIL main: exited {ran.returncode}\n"
                  f"{ran.stdout}{ran.stderr}")
            annotate(f"allocator_usize main run (exit {ran.returncode})",
                     ran.stdout + ran.stderr)
            return False
    print("PASS main")
    return True


def run_fail(name: str, source: str, needles: list) -> bool:
    with tempfile.TemporaryDirectory() as tmp:
        project = Path(tmp)
        write_project(project, source)
        built = build(project)
        output = built.stdout + built.stderr
        if built.returncode == 0:
            print(f"FAIL {name}: expected a compile error, build succeeded")
            annotate(f"allocator_usize {name}",
                     "expected a compile error, build succeeded")
            return False
        missing = [n for n in needles if n not in output]
        if missing:
            print(f"FAIL {name}: diagnostic missing {missing}\n{output}")
            annotate(f"allocator_usize {name} missing {missing}", output)
            return False
    print(f"PASS {name}")
    return True


def main() -> int:
    if not AFLAT.exists():
        print(f"aflat binary not found at {AFLAT}")
        return 1
    ok = run_pass()
    for name, (source, needles) in FAIL_PROGRAMS.items():
        ok = run_fail(name, source, needles) and ok
    return 0 if ok else 1


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except SystemExit:
        raise
    except Exception as exc:  # harness bug: surface it as an annotation
        annotate("allocator_usize harness", f"{type(exc).__name__}: {exc}")
        raise
