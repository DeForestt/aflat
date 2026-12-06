#!/usr/bin/env python3
"""Runtime checks for the async thread pool behind async_thread.

`async_thread` (libraries/std/src/concurrency.af) offloads a function to
a native worker through af_cpu_operation_begin in the async runtime.
That entry point used to create one pthread per call; it now enqueues
the operation on a lazily-initialized, fixed-size pool (online cores
clamped to [2, 32]) whose workers execute operations FIFO.

The cases pin the contract the pool must preserve:

    many       64 tasks offload concurrently; every result is correct.
    saturate   96 submissions against at most 32 workers: the excess
               queues and every result still lands correctly.
    sequential one task issues 8 offloads in a row (the one-pending-op
               rule is intact) plus one owned (non-primitive) result.
    starve     with the pool saturated by 600 ms operations, a 50 ms
               timer task and a yield-loop witness task both complete
               before the first long operation finishes: offloading
               never blocks the scheduler.
    threads    the process thread count during a 64-way burst stays at
               baseline + pool size, not baseline + submissions. This
               is the case that fails against a thread-per-call
               runtime.  Its sampler reads /proc/self/status through
               raw syscalls with O_RDONLY and closes the descriptor
               per sample: fs.openFile opens O_RDWR, which kernels
               that refuse write-mode opens of read-only /proc files
               reject on the first sample (the original CI failure),
               and an unclosed handle would leak one descriptor per
               sample for the whole burst.
    cancel     a task cancelled while its operation is still queued
               behind a saturated pool: the operation executes exactly
               once (its result is discarded by the existing scheduler
               cancellation paths), the task never resumes, and all
               other work completes. No crash, no hang, no leak of the
               operation into a second execution.

The separate af_worker_thread_* path (Transport's connection pool,
worker()/AsyncResult) is a different C API and is not touched by the
pool. It is covered by test/runtime/http_transport, which drives the
Transport worker pool end to end. Note that worker() itself cannot be
instantiated from a user program on unmodified main either — template
instantiation fails with "Cannot Find Function:
af_worker_thread_create" at concurrency.af:436 — and nothing in the
repo instantiates it; that pre-existing state is unchanged by the
pool and is not this suite's contract.

Run from anywhere:

    python3 test/runtime/async_thread_pool/run.py
"""
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
AFLAT = ROOT / "bin" / "aflat"
SUITE = Path(__file__).resolve().parent

CASE_TIMEOUT = 240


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


PRELUDE = """.needs <std>
import {print} from "uni_string" under uni;
import {async_thread} from "concurrency" under task;

fn busyValue(const int index, const int ms) -> int {
    sleep(ms / 1000, (ms % 1000) * 1000000);
    return index * index;
};
"""

MANY = PRELUDE + """
shared class Box {
    mutable int done;
    mutable int failures;
    fn init() -> Self {
        my.done = 0;
        my.failures = 0;
        return my;
    };
};

async fn runOne(const int index, const int ms, const Box box) -> void {
    const int result = await task.async_thread::<int>(busyValue, index, ms);
    if result != index * index {
        box.failures = box.failures + 1;
    };
    box.done = box.done + 1;
};

fn main() -> int {
    const Box box = new Box();
    for mutable int i = 0; i < 64; i = i + 1 {
        const let h = runOne(i, 50, box);
        detach h;
    };
    mutable int polls = 0;
    while (box.done < 64) & (polls < 8000) {
        sleep(0, 5000000);
        polls = polls + 1;
    };
    assert(box.done == 64, "all 64 offloads completed");
    assert(box.failures == 0, "all 64 results correct");
    uni.print("many ok\\n");
    return 0;
};
"""

SATURATE = PRELUDE + """
shared class Box {
    mutable int done;
    mutable int failures;
    fn init() -> Self {
        my.done = 0;
        my.failures = 0;
        return my;
    };
};

async fn runOne(const int index, const int ms, const Box box) -> void {
    const int result = await task.async_thread::<int>(busyValue, index, ms);
    if result != index * index {
        box.failures = box.failures + 1;
    };
    box.done = box.done + 1;
};

fn main() -> int {
    const Box box = new Box();
    for mutable int i = 0; i < 96; i = i + 1 {
        const let h = runOne(i, 100, box);
        detach h;
    };
    mutable int polls = 0;
    while (box.done < 96) & (polls < 12000) {
        sleep(0, 5000000);
        polls = polls + 1;
    };
    assert(box.done == 96, "all 96 queued offloads completed");
    assert(box.failures == 0, "all 96 results correct");
    uni.print("saturate ok\\n");
    return 0;
};
"""

SEQUENTIAL = PRELUDE + """
import uni_string from "uni_string";

fn encode(const int value) -> uni_string {
    return new uni_string(`value-{value}`);
};

async fn main() -> i32 {
    mutable int total = 0;
    for mutable int i = 0; i < 8; i = i + 1 {
        const int v = await task.async_thread::<int>(busyValue, i, 10);
        assert(v == i * i, "sequential offload result");
        total = total + v;
    };
    assert(total == 140, "sequential offload sum");
    const uni_string s = await task.async_thread::<uni_string>(encode, 5);
    assert(s.equals(new uni_string("value-5")), "owned result round trips");
    uni.print("sequential ok\\n");
    return 0;
};
"""

STARVE = PRELUDE + """
// The runtime exports beginTimer as a native; like System.af's
// getenv, it is bound with a body-less declaration.
private int beginTimer(const int milliseconds);

shared class Stamps {
    mutable int seq;
    mutable int timerStamp;
    mutable int witnessStamp;
    mutable int firstLong;
    mutable int lastLong;
    mutable int longDone;
    fn init() -> Self {
        my.seq = 0;
        my.timerStamp = 0;
        my.witnessStamp = 0;
        my.firstLong = 0;
        my.lastLong = 0;
        my.longDone = 0;
        return my;
    };
};

fn longWork(const int index) -> int {
    sleep(0, 600000000);
    return index;
};

async fn longTask(const int index, const Stamps st) -> void {
    const int r = await task.async_thread::<int>(longWork, index);
    assert(r == index, "long op result");
    st.seq = st.seq + 1;
    if st.firstLong == 0 {
        st.firstLong = st.seq;
    };
    st.lastLong = st.seq;
    st.longDone = st.longDone + 1;
};

async fn timerTask(const Stamps st) -> void {
    pause beginTimer(50);
    st.seq = st.seq + 1;
    st.timerStamp = st.seq;
};

async fn witnessTask(const Stamps st) -> void {
    for mutable int i = 0; i < 300; i = i + 1 {
        yield;
    };
    st.seq = st.seq + 1;
    st.witnessStamp = st.seq;
};

fn main() -> int {
    const Stamps st = new Stamps();
    for mutable int i = 0; i < 24; i = i + 1 {
        const let h = longTask(i, st);
        detach h;
    };
    const let t = timerTask(st);
    detach t;
    const let w = witnessTask(st);
    detach w;
    mutable int polls = 0;
    while ((st.longDone < 24) | (st.timerStamp == 0)
            | (st.witnessStamp == 0)) & (polls < 12000) {
        sleep(0, 5000000);
        polls = polls + 1;
    };
    assert(st.longDone == 24, "long ops completed");
    assert(st.timerStamp != 0, "timer task completed");
    assert(st.witnessStamp != 0, "witness task completed");
    assert(st.timerStamp < st.firstLong,
           "timer finished before the first long op");
    assert(st.witnessStamp < st.firstLong,
           "witness finished before the first long op");
    uni.print("starve ok\\n");
    return 0;
};
"""

THREADS = PRELUDE + """
// The sys_* syscall wrappers are bound with body-less declarations,
// like beginTimer in the starve case: they are not exported through
// a module for user code.
private int sys_open(const adr path, const int flags, const int mode);
private int sys_read(const int fd, const adr buffer, const int count);
private int sys_close(const int fd);

shared class Box {
    mutable int done;
    mutable int failures;
    fn init() -> Self {
        my.done = 0;
        my.failures = 0;
        return my;
    };
};

async fn runOne(const int index, const int ms, const Box box) -> void {
    const int result = await task.async_thread::<int>(busyValue, index, ms);
    if result != index * index {
        box.failures = box.failures + 1;
    };
    box.done = box.done + 1;
};

fn byteVal(const adr base, const i64 index) -> int {
    const adr cursor = base + index;
    return (cursor as byte) as int;
};

fn isThreadsLine(const adr line) -> bool {
    return (byteVal(line, 0) == 84) & (byteVal(line, 1) == 104)
        & (byteVal(line, 2) == 114) & (byteVal(line, 3) == 101)
        & (byteVal(line, 4) == 97) & (byteVal(line, 5) == 100)
        & (byteVal(line, 6) == 115) & (byteVal(line, 7) == 58);
};

fn parseCount(const adr line) -> int {
    mutable int i = 8;
    mutable int value = 0;
    while (byteVal(line, i) == 32) | (byteVal(line, i) == 9) {
        i = i + 1;
    };
    while (byteVal(line, i) >= 48) & (byteVal(line, i) <= 57) {
        value = value * 10 + (byteVal(line, i) - 48);
        i = i + 1;
    };
    return value;
};

fn threadCount() -> int {
    // Sample through the raw syscalls, not fs.openFile.  openFile
    // opens with O_RDWR (files.af), and kernels that refuse O_RDWR
    // opens of read-only /proc files make the very first sample
    // fail -- that is the environment CI runs in, and it is what
    // killed this case there while it passed on more tolerant
    // kernels.  Flag 0 is O_RDONLY, accepted everywhere; the
    // descriptor is closed after every sample (an unclosed handle
    // would also leak one descriptor per sample for the whole
    // burst: File has no close-on-scope-exit).
    const int fd = sys_open("/proc/self/status", 0, 0);
    if fd < 0 {
        return -1;
    };
    const char[4096] buffer;
    mutable int total = 0;
    mutable int n = sys_read(fd, buffer + total, 4096 - total);
    while (n > 0) & (total < 4096) {
        total = total + n;
        n = sys_read(fd, buffer + total, 4096 - total);
    };
    sys_close(fd);
    mutable int count = -1;
    mutable int lineStart = 0;
    while (lineStart < total) & (count < 0) {
        if isThreadsLine(buffer + lineStart) {
            count = parseCount(buffer + lineStart);
        };
        mutable int i = lineStart;
        while (i < total) & (byteVal(buffer, i) != 10) {
            i = i + 1;
        };
        lineStart = i + 1;
    };
    return count;
};

fn main() -> int {
    const int baseline = threadCount();
    const Box box = new Box();
    for mutable int i = 0; i < 64; i = i + 1 {
        const let h = runOne(i, 300, box);
        detach h;
    };
    mutable int maxThreads = baseline;
    mutable int polls = 0;
    while (box.done < 64) & (polls < 20000) {
        const int now = threadCount();
        if now > maxThreads {
            maxThreads = now;
        };
        sleep(0, 5000000);
        polls = polls + 1;
    };
    assert(box.done == 64, "burst completed");
    assert(box.failures == 0, "burst results correct");
    assert(maxThreads >= baseline + 2, "pool workers engaged");
    assert(maxThreads <= baseline + 36,
           "threads bounded by pool size, not submissions");
    const uni_string line = new uni_string(
        `baseline {baseline} max {maxThreads}`);
    uni.print(line);
    uni.print("\\n");
    uni.print("threads ok\\n");
    return 0;
};
"""

CANCEL = PRELUDE + """
shared class CBox {
    mutable int satDone;
    mutable int satFailures;
    mutable bool victimBegan;
    mutable bool victimRan;
    mutable bool victimResumed;
    fn init() -> Self {
        my.satDone = 0;
        my.satFailures = 0;
        my.victimBegan = false;
        my.victimRan = false;
        my.victimResumed = false;
        return my;
    };
};

fn satWork(const int index) -> int {
    sleep(0, 200000000);
    return index * 3;
};

async fn satTask(const int index, const CBox box) -> void {
    const int r = await task.async_thread::<int>(satWork, index);
    if r != index * 3 {
        box.satFailures = box.satFailures + 1;
    };
    box.satDone = box.satDone + 1;
};

fn victimWork(const CBox box) -> int {
    box.victimRan = true;
    sleep(0, 100000000);
    return 7;
};

async fn victimTask(const CBox box) -> void {
    box.victimBegan = true;
    const int r = await task.async_thread::<int>(victimWork, box);
    box.victimResumed = true;
};

fn main() -> int {
    const CBox box = new CBox();
    for mutable int i = 0; i < 36; i = i + 1 {
        const let h = satTask(i, box);
        detach h;
    };
    const let victim = victimTask(box);
    spawn victim;
    mutable int polls = 0;
    while (box.victimBegan == false) & (polls < 4000) {
        sleep(0, 1000000);
        polls = polls + 1;
    };
    assert(box.victimBegan, "victim began its offload");
    cancel victim;
    polls = 0;
    while ((box.satDone < 36) | (box.victimRan == false))
            & (polls < 20000) {
        sleep(0, 5000000);
        polls = polls + 1;
    };
    assert(box.satDone == 36, "saturators completed");
    assert(box.satFailures == 0, "saturator results correct");
    assert(box.victimRan, "cancelled queued op still executed once");
    assert(box.victimResumed == false, "cancelled task never resumed");
    uni.print("cancel ok\\n");
    return 0;
};
"""

CASES = {
    "many": (MANY, "many ok"),
    "saturate": (SATURATE, "saturate ok"),
    "sequential": (SEQUENTIAL, "sequential ok"),
    "starve": (STARVE, "starve ok"),
    "threads": (THREADS, "threads ok"),
    "cancel": (CANCEL, "cancel ok"),
}


def write_project(project: Path, source: str) -> None:
    (project / "src").mkdir(parents=True)
    (project / "bin").mkdir(parents=True)
    (project / "aflat.cfg").write_text("[build]\nmain = main\n")
    (project / "src" / "main.af").write_text(source)


def check_threads_output(name: str, stdout: str) -> bool:
    """Tighter, machine-aware bound for the threads case.

    The program asserts the universal bound (pool clamp 32 + slack).
    Here we also check the count against this machine's expected pool
    size (online CPUs clamped to [2, 32]) with a small slack, so a
    regression to thread-per-call fails even on many-core machines
    where 64 extra threads might slip under the universal bound.
    """
    m = re.search(r"baseline (\d+) max (\d+)", stdout)
    if not m:
        print(f"FAIL {name}: thread counts missing from output")
        annotate("async_thread_pool threads output", stdout)
        return False
    baseline, peak = int(m.group(1)), int(m.group(2))
    cpus = os.cpu_count() or 2
    pool = min(32, max(2, cpus))
    if peak > baseline + pool + 4:
        print(f"FAIL {name}: peak threads {peak} exceeds baseline "
              f"{baseline} + pool {pool} + slack 4")
        annotate("async_thread_pool threads bound",
                 f"baseline {baseline} max {peak} pool {pool}")
        return False
    print(f"threads detail: baseline {baseline} max {peak} "
          f"(pool bound {pool})")
    return True


def run_case(name: str, source: str, expected: str) -> bool:
    with tempfile.TemporaryDirectory() as tmp:
        project = Path(tmp)
        write_project(project, source)
        built = subprocess.run(
            [str(AFLAT), "--no-cache", "build"],
            cwd=project, capture_output=True, text=True,
            timeout=CASE_TIMEOUT,
        )
        if built.returncode != 0:
            print(f"FAIL {name}: build failed\n{built.stdout}{built.stderr}")
            annotate(f"async_thread_pool {name} build",
                     built.stdout + built.stderr)
            return False
        if not (project / "bin" / "a.out").exists():
            print(f"FAIL {name}: build produced no bin/a.out")
            annotate(f"async_thread_pool {name} build",
                     "build exited 0 but produced no bin/a.out")
            return False
        try:
            ran = subprocess.run(
                [str(project / "bin" / "a.out")],
                capture_output=True, text=True, timeout=CASE_TIMEOUT,
            )
        except subprocess.TimeoutExpired:
            print(f"FAIL {name}: timed out after {CASE_TIMEOUT}s")
            annotate(f"async_thread_pool {name} timeout",
                     f"no completion within {CASE_TIMEOUT}s")
            return False
        if ran.returncode != 0:
            print(f"FAIL {name}: exited {ran.returncode}\n"
                  f"{ran.stdout}{ran.stderr}")
            annotate(f"async_thread_pool {name} run (exit {ran.returncode})",
                     ran.stdout + ran.stderr)
            return False
        if expected not in ran.stdout:
            print(f"FAIL {name}: expected output missing {expected!r}\n"
                  f"{ran.stdout}{ran.stderr}")
            annotate(f"async_thread_pool {name} output",
                     ran.stdout + ran.stderr)
            return False
        if name == "threads" and not check_threads_output(name, ran.stdout):
            return False
    print(f"PASS {name}")
    return True


def main() -> int:
    if not AFLAT.exists():
        print(f"aflat binary not found at {AFLAT}; build the compiler first")
        return 1
    selected = sys.argv[1:] or list(CASES)
    ok = True
    for name in selected:
        if name not in CASES:
            print(f"unknown case {name!r}; known: {', '.join(CASES)}")
            return 1
        source, expected = CASES[name]
        if not run_case(name, source, expected):
            ok = False
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
