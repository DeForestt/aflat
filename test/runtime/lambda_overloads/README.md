# lambda_overloads

Pins overload selection when a call argument is a lambda literal and
the candidates' parameters differ by function type. A sync lambda has
type `R<args...>`, an `async fn` literal has task-factory type
`task<R><args...>`; the resolver classifies candidates by lambda kind
before generating any argument code.

- `sync_first.af` / `task_first.af` — a `void<>` / `task<void><>`
  candidate pair in both declaration orders; each lambda kind must
  select its own overload and run.
- `adr_and_task.af` — an `adr` candidate declared first must not
  swallow an async lambda that a later `task<void><>` candidate
  matches exactly.
- `adr_fallback.af` — a lone `adr` parameter still accepts both
  lambda kinds.
- `sync_to_task_only.af` / `async_to_sync_only.af` — negative cases:
  a lambda of the wrong kind for the only candidate is a clean
  compile error naming the mismatch.

Run with `python3 test/runtime/lambda_overloads/run.py`.
