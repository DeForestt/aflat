#!/usr/bin/env python3
"""Build and run compile-time `.embed` regressions.

Run from anywhere:

    python3 test/runtime/embed/run.py
"""
import os
import resource
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
AFLAT = ROOT / "bin" / "aflat"

BASIC = b"Embedded text\n"
GAUNTLET = (
    b'Quote: "yes"\n'
    b"Backslash: C:\\temp\\file\n"
    b"JS escape: \\n and \\t\n"
    b"Tab:\t\n"
    b"CRLF line\r\n"
    b"Last line\n"
)
assert len(GAUNTLET) == 85, len(GAUNTLET)


def limits():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    resource.setrlimit(resource.RLIMIT_AS, (2 * 1024**3, 2 * 1024**3))
    resource.setrlimit(resource.RLIMIT_CPU, (120, 120))
    os.nice(10)


def annotate(title, text):
    def esc(s):
        return s.replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")

    def esc_prop(s):
        return esc(s).replace(":", "%3A").replace(",", "%2C")

    lines = [ln for ln in text.splitlines() if ln.strip()][:10]
    if not lines:
        lines = ["(no output)"]
    for ln in lines:
        print(f"::error title={esc_prop(title)}::{esc(ln[:400])}", flush=True)


def write_project(project, source_name, fixtures):
    (project / "src" / "assets").mkdir(parents=True)
    (project / "bin").mkdir(parents=True)
    (project / "aflat.cfg").write_text("[build]\nmain = main\n")
    (project / "src" / "main.af").write_text((HERE / source_name).read_text())
    for name, data in fixtures.items():
        (project / "src" / "assets" / name).write_bytes(data)


def build(project, use_cache=False):
    command = [str(AFLAT)]
    if not use_cache:
        command.append("--no-cache")
    command.append("build")
    return subprocess.run(command, cwd=project, text=True, capture_output=True,
                          timeout=300, preexec_fn=limits)


def run_program(project):
    return subprocess.run([str(project / "bin" / "a.out")], cwd=project,
                          text=True, capture_output=True, timeout=60,
                          preexec_fn=limits)


def expect_pass(name, source_name, fixtures):
    with tempfile.TemporaryDirectory(prefix="aflat-embed-") as temporary:
        project = Path(temporary)
        write_project(project, source_name, fixtures)
        built = build(project)
        if built.returncode != 0:
            annotate(f"embed {name} build", built.stdout + built.stderr)
            built.check_returncode()
        result = run_program(project)
        if result.returncode != 0:
            annotate(f"embed {name} exit {result.returncode}",
                     result.stdout + result.stderr)
            result.check_returncode()
    print(f"embed {name}: passed", flush=True)


def expect_failure(name, source, fixtures, needles):
    with tempfile.TemporaryDirectory(prefix="aflat-embed-") as temporary:
        project = Path(temporary)
        (project / "src" / "assets").mkdir(parents=True)
        (project / "bin").mkdir(parents=True)
        (project / "aflat.cfg").write_text("[build]\nmain = main\n")
        (project / "src" / "main.af").write_text(source)
        for fixture_name, data in fixtures.items():
            (project / "src" / "assets" / fixture_name).write_bytes(data)
        built = build(project)
        output = built.stdout + built.stderr
        assert built.returncode != 0, f"{name} compiled unexpectedly"
        for needle in needles:
            assert needle in output, f"{name}: expected {needle!r} in output:\n{output}"
    print(f"embed {name}: rejected", flush=True)


def expect_cache_invalidation():
    with tempfile.TemporaryDirectory(prefix="aflat-embed-cache-") as temporary:
        project = Path(temporary)
        fixture = project / "src" / "assets" / "cache.txt"
        write_project(project, "cache.af", {"cache.txt": b"first\n"})

        built = build(project, use_cache=True)
        if built.returncode != 0:
            annotate("embed cache first build", built.stdout + built.stderr)
            built.check_returncode()
        first = run_program(project)
        assert first.returncode == 11, (
            f"cache fixture: expected exit 11, got {first.returncode}\n"
            f"{first.stdout}{first.stderr}")

        fixture.write_bytes(b"second\n")
        later = time.time() + 2
        os.utime(fixture, (later, later))
        built = build(project, use_cache=True)
        if built.returncode != 0:
            annotate("embed cache second build", built.stdout + built.stderr)
            built.check_returncode()
        second = run_program(project)
        assert second.returncode == 22, (
            "cache was not invalidated by the embedded file change: "
            f"expected exit 22, got {second.returncode}\n"
            f"{second.stdout}{second.stderr}")
    print("embed cache invalidation: passed", flush=True)


def main():
    if not AFLAT.exists():
        print(f"aflat binary not found at {AFLAT}")
        return 1

    expect_pass("basic", "basic.af", {"basic.txt": BASIC})
    expect_pass("round-trip gauntlet", "gauntlet.af",
                {"gauntlet.txt": GAUNTLET, "empty.txt": b""})
    expect_pass("inline argument", "argument.af", {"basic.txt": BASIC})
    expect_pass("non-firing contexts", "nonfiring.af", {})

    expect_failure(
        "missing file",
        '.needs <std>\n'
        'import uni_string from "uni_string";\n'
        'fn main() -> i32 {\n'
        '    const uni_string text = .embed "assets/not-there.txt";\n'
        '    return text.len();\n'
        '};\n',
        {},
        [".embed", "not-there.txt"],
    )
    expect_failure(
        "NUL file",
        '.needs <std>\n'
        'import uni_string from "uni_string";\n'
        'fn main() -> i32 {\n'
        '    const uni_string text = .embed "assets/nul.txt";\n'
        '    return text.len();\n'
        '};\n',
        {"nul.txt": b"before\x00after"},
        [".embed", "NUL", "nul.txt"],
    )

    expect_cache_invalidation()
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as exc:
        annotate("embed harness", f"{type(exc).__name__}: {exc}")
        raise
