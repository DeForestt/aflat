# async_lambda

Runtime coverage for async anonymous functions: `async fn` in
expression position.

`main.af` exercises an async lambda in every position a sync lambda
can occupy:

- bound to an inferred local, driven with `run`
- passed inline as an argument to a `task<...>`-typed parameter
- bound to a declared `task<...>` local
- awaited from inside an async function
- passed as a bare `adr` and re-typed at the use site (the shape
  hook tables and endpoint registries store)
- a `-> void` async lambda mutating through its argument (the async
  middleware hook shape)

plus a sync lambda in the same program, unchanged. The program
prints `async lambda ok` only when every result matches.

`run.py` also carries two negative checks: an async lambda without
an explicit return type is a compile error (its task type cannot be
synthesized), and `pause` inside a sync lambda is still rejected.
