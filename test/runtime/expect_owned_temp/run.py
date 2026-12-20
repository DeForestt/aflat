#!/usr/bin/env python3
"""Build and run the expect(owned temporary) retry-loop regression.

Each case is compiled as its own project. Hang protection: every build
runs under a subprocess timeout (180s) and an RLIMIT_CPU cap (120s) in
the child, so if the overload-retry loop ever regresses to spinning,
the build is killed and the case fails -- the suite cannot hang.
"""
from pathlib import Path
import os
import resource
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]

# (source file, build should succeed, run exit must be 0,
#  required substring in combined build/run output)
CASES = [
    ("some.af", True, True, ""),
    ("result_ok.af", True, True, ""),
    ("bound.af", True, True, ""),
    ("panic.af", True, False, "missing here"),
    ("reject.af", False, False, "cannot be passed to non-consuming argument"),
]


def limits():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    resource.setrlimit(resource.RLIMIT_AS, (2 * 1024**3, 2 * 1024**3))
    resource.setrlimit(resource.RLIMIT_CPU, (120, 120))
    os.nice(10)


def build_project(project, source_name):
    (project / "src").mkdir()
    (project / "bin").mkdir()
    (project / "aflat.cfg").write_text("[build]\nmain = main\n")
    shutil.copyfile(HERE / source_name, project / "src/main.af")
    return subprocess.run([ROOT / "bin/aflat", "--no-cache", "build"],
                          cwd=project, timeout=180, preexec_fn=limits,
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          text=True)


def main():
    for source_name, builds, run_ok, needle in CASES:
        with tempfile.TemporaryDirectory(
                prefix="aflat-expect-owned-temp-") as temporary:
            project = Path(temporary)
            built = build_project(project, source_name)
            if builds:
                assert built.returncode == 0, \
                    f"{source_name}: build failed:\n{built.stdout}"
                ran = subprocess.run([project / "bin/a.out"], cwd=project,
                                     timeout=60, preexec_fn=limits,
                                     stdout=subprocess.PIPE,
                                     stderr=subprocess.STDOUT, text=True)
                if run_ok:
                    assert ran.returncode == 0, \
                        f"{source_name}: run exited {ran.returncode}:\n" \
                        f"{ran.stdout}"
                else:
                    assert ran.returncode != 0, \
                        f"{source_name}: run should have failed:\n" \
                        f"{ran.stdout}"
                output = ran.stdout
            else:
                assert built.returncode != 0, \
                    f"{source_name}: build should have been rejected"
                output = built.stdout
            assert needle in output, \
                f"{source_name}: expected {needle!r} in output:\n{output}"
            print(f"expect_owned_temp {source_name}: passed", flush=True)


if __name__ == "__main__":
    main()
