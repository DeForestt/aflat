#!/usr/bin/env python3
"""Build and run the option/result intrinsics + dead-del regression."""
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
    with tempfile.TemporaryDirectory(prefix="aflat-optres-") as temporary:
        project = Path(temporary)
        (project / "src").mkdir()
        (project / "bin").mkdir()
        (project / "aflat.cfg").write_text("[build]\nmain = main\n")
        shutil.copyfile(HERE / "main.af", project / "src/main.af")
        subprocess.run([ROOT / "bin/aflat", "--no-cache", "build"],
                       cwd=project, check=True, timeout=180, preexec_fn=limits)
        subprocess.run([project / "bin/a.out"], cwd=project,
                       check=True, timeout=60, preexec_fn=limits)
        print("optres main.af: passed", flush=True)


if __name__ == "__main__":
    main()
