# atest_async

Runtime coverage for the typed ATest signatures and the async
overloads of the test DSL.

ATest callbacks used to be untyped `adr` — any value could be
passed whether or not it was callable. The signatures now ask for
the types they mean: `void<>` for sync bodies and hooks,
`task<void><>` for async bodies and hooks, `any<>` for a sync
fixture setUp, and `task<any><>` for an async one. Overload
selection (see the lambda_overloads suite) picks the overload
matching each lambda's kind.

`main.af` exercises:

- a sync test with async beforeAll/beforeEach/afterEach hooks,
  driven to completion with `run` before each phase proceeds
- an async test with a real `pause`/`await` inside, hooks and
  body composed into a single task
- an async fixture setUp consumed through `getFixture` from both
  a sync and an async test, with a sync teardown. `run` cannot be
  called from inside a task (it blocks the scheduler thread), so
  pending async setUps are driven on the caller's thread before
  any task that might request the data starts -- before an async
  test's flow, and before the async hooks of a sync test; in a
  purely sync describe nothing is pre-built and the setUp stays
  lazy, driven by `getFixture` itself
- an async hook registered on a parent describe running for a
  nested describe's test
- an async afterAll driven when its describe block ends
- a deliberately failing async assertion, counted as failed in
  the summary

Within a phase, sync hooks run in registration order before async
hooks in registration order; after-hooks unwind in reverse, the
same traversal the sync-only framework always used.
