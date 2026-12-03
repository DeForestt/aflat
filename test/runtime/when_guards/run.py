#!/usr/bin/env python3
"""Regression suite for finding #22: statement-level when guards in
generic code. Builds and runs each case against the local compiler and
standard library; any crash or nonzero exit fails the suite."""
from pathlib import Path
import os
import resource
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]


def limits():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    resource.setrlimit(resource.RLIMIT_AS, (2 * 1024**3, 2 * 1024**3))
    resource.setrlimit(resource.RLIMIT_CPU, (120, 120))
    os.nice(10)


def main():
    with tempfile.TemporaryDirectory(prefix="aflat-when-guards-") as temporary:
        project = Path(temporary)
        (project / "src").mkdir()
        (project / "bin").mkdir()
        (project / "aflat.cfg").write_text("[build]\nmain = main\n")
        for suite in ["main.af", "schema.af", "branches.af"]:
            shutil.copyfile(HERE / suite, project / "src/main.af")
            subprocess.run([ROOT / "bin/aflat", "--no-cache", "build"],
                           cwd=project, check=True, timeout=180,
                           preexec_fn=limits)
            subprocess.run([project / "bin/a.out"], cwd=project,
                           check=True, timeout=60, preexec_fn=limits)
            print(f"when_guards {suite}: passed", flush=True)


if __name__ == "__main__":
    main()
