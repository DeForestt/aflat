# task_panic

Pins panic behavior inside async tasks. `panic()` and `assert()`
end in `sys_exit`, which issued syscall 60 (`exit`) — terminating
only the calling thread. Inside a task body that thread is the
async scheduler: the task was stranded mid-body, its completion
never fired, and `run`/`await` hung forever. `sys_exit` now issues
syscall 231 (`exit_group`) in `libraries/std/asm.s`, so a panic is
process-fatal from any thread, exactly like a synchronous panic.

- `run_panics.af` — `run` on a panicking task: message printed,
  process exits promptly with code 1 (previously: hang).
- `await_panics.af` — a panicking task awaited from another async
  function: the process exits at the panic site; the awaiting body
  never resumes.
- `detached_panics.af` — a spawned, never-awaited task panics with
  unrelated work in flight: the process still exits 1.

Each program runs under a subprocess timeout in `run.py`, so a
regression to the hang fails fast instead of hanging CI.

Run with `python3 test/runtime/task_panic/run.py`.
