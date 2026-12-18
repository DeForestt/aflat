#!/usr/bin/env python3
"""Build and run list-literal (raw_buffer) regressions: python3 test/runtime/list_literal/run.py."""
from pathlib import Path
import os
import resource
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]


def limits():
    # Keep regression builds sequential and bounded on small development hosts.
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    resource.setrlimit(resource.RLIMIT_AS, (2 * 1024**3, 2 * 1024**3))
    resource.setrlimit(resource.RLIMIT_CPU, (120, 120))
    os.nice(10)


def annotate(title, text):
    """Emit failure details as GitHub workflow annotations."""
    def esc(s):
        return s.replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")

    def esc_prop(s):
        return esc(s).replace(":", "%3A").replace(",", "%2C")

    lines = [ln for ln in text.splitlines() if ln.strip()][:10]
    if not lines:
        lines = ["(no output)"]
    for ln in lines:
        print(f"::error title={esc_prop(title)}::{esc(ln[:400])}", flush=True)


def build_and_run(project, source, env_extra=None):
    shutil.copyfile(HERE / source, project / "src/main.af")
    built = subprocess.run([ROOT / "bin/aflat", "--no-cache", "build"],
                           cwd=project, text=True, capture_output=True,
                           timeout=300, preexec_fn=limits)
    if built.returncode != 0:
        annotate(f"list_literal {source} build", built.stdout + built.stderr)
    built.check_returncode()
    env = dict(os.environ)
    if env_extra:
        env.update(env_extra)
    result = subprocess.run([project / "bin/a.out"], cwd=project,
                            text=True, capture_output=True, timeout=60,
                            env=env, preexec_fn=limits)
    if result.returncode != 0:
        annotate(f"list_literal {source} exit {result.returncode}",
                 result.stdout + result.stderr)
    result.check_returncode()
    print(f"list_literal {source}: passed", flush=True)


def expect_rejected(project, title, source, needle):
    (project / "src/main.af").write_text(source)
    rejected = subprocess.run([ROOT / "bin/aflat", "--no-cache", "build"],
                              cwd=project, text=True, capture_output=True,
                              timeout=300, preexec_fn=limits)
    assert rejected.returncode != 0, f"{title} compiled"
    assert needle in rejected.stdout + rejected.stderr, (
        f"{title}: expected {needle!r} in output", rejected)
    print(f"list_literal {title}: rejected", flush=True)


def main():
    with tempfile.TemporaryDirectory(prefix="aflat-list-literal-") as temporary:
        project = Path(temporary)
        (project / "src").mkdir()
        (project / "bin").mkdir()
        (project / "aflat.cfg").write_text("[build]\nmain = main\n")

        build_and_run(project, "main.af")
        build_and_run(project, "ownership.af")
        # The ownership suite under allocator perturbation: perturbed
        # frees surface use-after-free and double-free in the literal's
        # construction window and transfer paths.
        build_and_run(project, "ownership.af", {"MALLOC_PERTURB_": "165"})

        # An empty literal with no type anywhere is still an error,
        # with its historical message.
        expect_rejected(
            project, "empty literal without a type",
            '.needs <std>\n'
            'fn main() -> int {\n'
            '    let x = [];\n'
            '    return 0;\n};\n',
            "List is empty, cannot determine the type of an empty list")

        # A unique lvalue element is still rejected: literals move
        # their elements, and an lvalue must be sold explicitly.
        expect_rejected(
            project, "unique lvalue element",
            '.needs <std>\n'
            'import raw_buffer from "Collections/raw_buffer";\n'
            'unique class Box { mutable int value = 0; };\n'
            'fn main() -> int {\n'
            '    let b = Box();\n'
            '    const raw_buffer::<Box> items = [b];\n'
            '    return 0;\n};\n',
            "Attempted to pass an lvalue")


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        annotate("list_literal harness", f"{type(exc).__name__}: {exc}")
        raise
