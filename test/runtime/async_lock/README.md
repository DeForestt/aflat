# async_lock

Runtime suite for `AsyncLock` (libraries/std/src/concurrency.af).

Pins the task-ownership fix: the OS lock under `AsyncLock` is a
recursive pthread mutex, which keys ownership to the thread — and every
task on one scheduler thread is the same thread to it, so a second task
used to "re-enter" the first task's hold and walk straight in.

- Phase 1: four detached tasks share one counter under one lock,
  yielding inside the guard between read and write. The final count
  must be exact (1000); the old implementation loses updates.
- Phase 2: nested holds across an await boundary. The owner is the head
  of the await chain (`af_task_root_waker`), so a helper task awaited
  under a held guard re-enters by count, while an independent task
  waits for both holds to release. Event order must be exactly 12345.
- Phase 3: after all holds release, the lock is reusable.

Run with `python3 test/runtime/async_lock/run.py`.
