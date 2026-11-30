#!/usr/bin/env python3
"""Run the imported stdlib raw_buffer tests: python3 test/runtime/raw_buffer/run.py."""
from pathlib import Path
import re
import shutil
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]


def annotate(title, text):
    """Emit failure details as GitHub workflow annotations (::error::
    lines become check-run annotations, which stay readable even when
    step logs are not)."""
    def esc(s):
        return s.replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")

    def esc_prop(s):
        return esc(s).replace(":", "%3A").replace(",", "%2C")

    lines = [ln for ln in text.splitlines() if ln.strip()][:10]
    if not lines:
        lines = ["(no output)"]
    for ln in lines:
        print(f"::error title={esc_prop(title)}::{esc(ln[:400])}", flush=True)


def main():
    with tempfile.TemporaryDirectory(prefix="aflat-raw-buffer-") as temporary:
        project = Path(temporary)
        (project / "src").mkdir()
        (project / "bin").mkdir()
        (project / "aflat.cfg").write_text("[build]\nmain = main\n")
        for suite in ["main.af", "movement.af"]:
            shutil.copyfile(HERE / suite, project / "src/main.af")
            built = subprocess.run([ROOT / "bin/aflat", "--no-cache", "build"],
                                   cwd=project, text=True, capture_output=True,
                                   timeout=300)
            if built.returncode != 0:
                annotate(f"raw_buffer {suite} build",
                         built.stdout + built.stderr)
            built.check_returncode()
            result = subprocess.run([project / "bin/a.out"], cwd=project,
                                    text=True, capture_output=True, timeout=60)
            print(result.stdout, end="")
            print(result.stderr, end="")
            if result.returncode != 0:
                annotate(f"raw_buffer {suite} exit {result.returncode}",
                         result.stdout + result.stderr)
            result.check_returncode()
            # ATest reports failures without changing the program's exit status.
            summary = re.search(r"Summary: (\d+) passed, (\d+) failed", result.stdout)
            if not (summary and int(summary[1]) > 0 and int(summary[2]) == 0):
                failing = "\n".join(
                    ln for ln in result.stdout.splitlines()
                    if "fail" in ln.lower() or "Summary" in ln)
                annotate(f"raw_buffer {suite} failures", failing)
            assert summary and int(summary[1]) > 0 and int(summary[2]) == 0, result.stdout
        # A negative capacity no longer compiles: the parameter is
        # usize, so the literal is rejected by the compiler.
        (project / "src/main.af").write_text(
            '.needs <std>\nimport raw_buffer from "Collections/raw_buffer";\n'
            'fn main() -> int {\n'
            '    let buffer = raw_buffer::<int>(-1);\n'
            '    return 0;\n};\n')
        rejected = subprocess.run([ROOT / "bin/aflat", "--no-cache", "build"],
                                  cwd=project, text=True, capture_output=True,
                                  timeout=60)
        assert rejected.returncode != 0, "negative capacity compiled"
        assert "does not fit in usize" in rejected.stdout + rejected.stderr, rejected
        # An element count whose byte size exceeds the limit
        # validate_capacity enforces is rejected at runtime by the
        # constructor assert. (Byte counts above INT_MAX are
        # allocatable now that af_malloc takes usize, so the probe
        # uses an element count that cannot fit the byte-size limit.)
        (project / "src/main.af").write_text(
            '.needs <std>\nimport raw_buffer from "Collections/raw_buffer";\n'
            'fn main() -> int {\n'
            '    const usize maxAll = -1 as wrap usize;\n'
            '    const usize capacity = maxAll / 4 + 1;\n'
            '    let buffer = raw_buffer::<int>(capacity);\n'
            '    return 0;\n};\n')
        probed = subprocess.run([ROOT / "bin/aflat", "--no-cache", "build"],
                                cwd=project, text=True, capture_output=True,
                                timeout=60)
        if probed.returncode != 0:
            annotate("raw_buffer constructor probe build",
                     probed.stdout + probed.stderr)
        probed.check_returncode()
        invalid = subprocess.run([project / "bin/a.out"], cwd=project,
                                 text=True, capture_output=True, timeout=10)
        if "Buffer capacity exceeds byte-size limit" not in (
                invalid.stdout + invalid.stderr):
            annotate("raw_buffer constructor probe",
                     invalid.stdout + invalid.stderr)
        assert invalid.returncode != 0, "invalid capacity was accepted"
        assert "Buffer capacity exceeds byte-size limit" in (
            invalid.stdout + invalid.stderr), invalid
        print("Constructor checks: negative capacity is a compile error; "
              "overflowing capacities rejected")


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        annotate("raw_buffer harness", f"{type(exc).__name__}: {exc}")
        raise
