#!/usr/bin/env python3
"""Regression suite for finding #23: returning NULL from a function
whose return type is an optional union crashed inside
option.optionWrapper -- the wrapper's sink-parameter disposal ran the
payload destructor on address 0 while producing None. Builds and runs
each case against the local compiler and standard library; any crash
or nonzero exit fails the suite."""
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
    with tempfile.TemporaryDirectory(prefix="aflat-option-none-") as temporary:
        project = Path(temporary)
        (project / "src").mkdir()
        (project / "bin").mkdir()
        (project / "aflat.cfg").write_text("[build]\nmain = main\n")
        for suite in ["union_null.af", "json_blank.af"]:
            shutil.copyfile(HERE / suite, project / "src/main.af")
            subprocess.run([ROOT / "bin/aflat", "--no-cache", "build"],
                           cwd=project, check=True, timeout=180,
                           preexec_fn=limits)
            subprocess.run([project / "bin/a.out"], cwd=project,
                           check=True, timeout=60, preexec_fn=limits)
            print(f"option_none_union {suite}: passed", flush=True)


if __name__ == "__main__":
    main()
