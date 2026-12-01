#!/usr/bin/env python3
"""Runtime checks for the Slice D expression and emission fixes.

Finding #9: a literal-only compound used as an operand
(`size + (4 + 1 + 8)`) was classified with i32 provenance, so the
common type of (u32, i32) became i64 and the assignment was
rejected. Literal compounds now fold to their exact value before
classification; a run whose value genuinely does not fit still
gets the i64 -> u32 diagnostic (the fail program pins that
boundary).

Finding #10: an integer literal outside the signed 32-bit range
passed as a call argument was stored to its stack slot with an
imm32-only movq form the assembler cannot encode. Oversized
immediates now stage through a register; the pass program checks
the exact values end to end (2^62, -1 as wrap usize, -2^62,
2^32-1).

Finding #12: the automatic __invalidate__ body assigned NULL to
every non-local, non-primitive field, so a unique class with an
enum-typed field failed generation ("symbol of type Mode cannot
be assigned to type generic"). Enum fields are inline value
fields and are now skipped; the pass programs construct, mutate,
drop, and move such a class.

Finding #15: string literals containing a double quote were
emitted unescaped into .asciz directives (assembler: junk at end
of line), and the output sanitizer's quote tracking then ate
spaces that were inside the string ("MilesDavis"). Emission now
escapes bare quotes and raw control bytes while passing the
scanner's pre-escaped sequences through, and an escaped backslash
is stored doubled so it survives as one backslash at runtime. The
pass program checks lengths and individual characters.

    python3 test/runtime/expressions/run.py [name-filter ...]
"""
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
AFLAT = ROOT / "bin" / "aflat"
SUITE = Path(__file__).resolve().parent

PASS_PROGRAMS = [
    "literal_run_compounds",
    "big_literal_args",
    "quoted_strings",
    "enum_field_class",
    "enum_field_move",
]

# name -> (source, required needles, forbidden needles)
FAIL_PROGRAMS = {
    "literal_run_too_big": (
        ".needs <std>\n"
        "fn f(u32 x) -> u32 { mutable u32 size = x;"
        " size = size + (2000000000 * 3); return size; };\n"
        "fn main() -> i32 { return 0; };\n",
        ["cannot implicitly convert i64 to u32"],
        [],
    ),
}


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


def build(project: Path) -> subprocess.CompletedProcess:
    return subprocess.run(
        [str(AFLAT), "--no-cache", "build"],
        cwd=project,
        capture_output=True,
        text=True,
    )


def run_pass(name: str) -> bool:
    source = (SUITE / f"{name}.af").read_text()
    with tempfile.TemporaryDirectory() as tmp:
        project = Path(tmp)
        write_project(project, source)
        built = build(project)
        if built.returncode != 0:
            print(f"FAIL {name}: build failed\n{built.stdout}{built.stderr}")
            annotate(f"expressions {name} build",
                     built.stdout + built.stderr)
            return False
        if not (project / "bin" / "a.out").exists():
            print(f"FAIL {name}: build produced no bin/a.out")
            annotate(f"expressions {name} build",
                     "build exited 0 but produced no bin/a.out")
            return False
        ran = subprocess.run(
            [str(project / "bin" / "a.out")],
            capture_output=True,
            text=True,
        )
        if ran.returncode != 0:
            print(f"FAIL {name}: exited {ran.returncode}\n"
                  f"{ran.stdout}{ran.stderr}")
            annotate(f"expressions {name} run (exit {ran.returncode})",
                     ran.stdout + ran.stderr)
            return False
    print(f"PASS {name}")
    return True


def run_fail(name: str, source: str, needles: list,
             forbidden: list) -> bool:
    with tempfile.TemporaryDirectory() as tmp:
        project = Path(tmp)
        write_project(project, source)
        built = build(project)
        output = built.stdout + built.stderr
        if built.returncode == 0:
            print(f"FAIL {name}: expected a compile error, build succeeded")
            annotate(f"expressions {name}",
                     "expected a compile error, build succeeded")
            return False
        missing = [n for n in needles if n not in output]
        if missing:
            print(f"FAIL {name}: diagnostic missing {missing}\n{output}")
            annotate(f"expressions {name} missing {missing}", output)
            return False
        present = [n for n in forbidden if n in output]
        if present:
            print(f"FAIL {name}: forbidden diagnostic present {present}\n"
                  f"{output}")
            annotate(f"expressions {name} forbidden {present}", output)
            return False
    print(f"PASS {name}")
    return True


def main() -> int:
    if not AFLAT.exists():
        print(f"aflat binary not found at {AFLAT}")
        return 1
    filters = sys.argv[1:]
    ok = True
    for name in PASS_PROGRAMS:
        if filters and not any(f in name for f in filters):
            continue
        ok = run_pass(name) and ok
    for name, (source, needles, forbidden) in FAIL_PROGRAMS.items():
        if filters and not any(f in name for f in filters):
            continue
        ok = run_fail(name, source, needles, forbidden) and ok
    return 0 if ok else 1


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except SystemExit:
        raise
    except Exception as exc:  # harness bug: surface it as an annotation
        annotate("expressions harness", f"{type(exc).__name__}: {exc}")
        raise
