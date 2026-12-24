# ATest

`ATest.af` is the AFlat test library. Compiler C++ tests instead use the bundled
Catch2 v2 header in `test/catch.hpp`; do not link a second Catch2 implementation.

## Structure and fixtures

Callbacks are typed function values, not `adr`: a synchronous body or hook
has type `void<>`, an asynchronous one has type `task<void><>`, a fixture
setUp returning its data has type `any<>` (sync) or `task<any><>` (async).
Overload selection picks the overload matching the kind of lambda passed,
so the same names serve both kinds.

- `describe(const adr text, const void<> implementation)` groups test callbacks.
- `it(const adr text, const void<> implementation)` runs a case and tears down its fixtures.
- `it(const adr text, const task<void><> implementation)` runs a case with an
  async body.
- `itSkip(const uni_string text, const uni_string reason)` reports a skipped case.
- `beforeEach`, `afterEach`, `beforeAll`, and `afterAll` each register a
  callback, in a `const void<>` form and a `const task<void><>` form.
- `fix(const adr name, const any<> setUp, *const any<any> tearDown)` registers a lazy fixture.
- `fix(const adr name, const task<any><> setUp, *const any<any> tearDown)`
  registers a fixture whose setUp is an async factory; teardown stays
  synchronous.
- `getFixture(const uni_string name) -> loan any` borrows fixture data. Assign it
  an explicit type and keep its use within the fixture's lifetime; it is not a
  new owner to sell or delete.
- `tearDownFixtures()` runs fixture teardown; `it` calls it automatically.
- `summary()` prints accumulated pass/fail/skip counts.

Set up and tear down resource ownership explicitly; a fixture handle does
not infer how to free its resource.

## Async bodies and hooks

Tests still execute immediately inside `it` while the enclosing `describe`
body runs, and assertions record failure the same way in both kinds of
body. The driving rule is: **hooks are always driven to completion before
the phase proceeds, regardless of the test body's kind.**

- A sync `it` drives any pending async `beforeAll` hooks with `run` (once
  per describe, as with the sync ones), drives async `beforeEach` hooks
  with `run` before the body, and async `afterEach` hooks with `run`
  after it.
- An async `it` composes one async flow -- async `beforeAll`/`beforeEach`
  awaited in order, the body awaited, async `afterEach` awaited -- and
  drives it with a single `run`. Sync hooks are called inline at the
  right points in that flow.
- When a `describe` body ends, its async `afterAll` hooks are driven with
  `run`.
- Within a phase, sync hooks run first in registration order, then async
  hooks in registration order; cross-kind interleaving is not tracked.
  After-hooks unwind in reverse within a context, child contexts before
  parents, as the sync-only framework always did.

There is no async `describe`: registration is inherently synchronous, and
passing an `async fn` body to `describe` is a compile-time error.

Async fixture setUps are subject to one more rule. `run` cannot be called
from inside a task -- it blocks the scheduler thread -- so a pending async
setUp cannot be driven lazily from within a test task. Instead, pending
async setUps are driven on the caller's thread before any task that might
request the data starts: before an async test's flow, and before the
async hooks of a sync test. In a purely sync describe nothing is
pre-built and async setUps stay as lazy as sync ones; `getFixture` then
drives them with `run` on first request. Register fixtures at describe
level (the normal pattern), not inside hooks.

## Assertions

`assertEqual` and `assertNotEqual` compare values. `assertTrue`, `assertFalse`,
`assertNull`, and `assertNotNull` check booleans or pointers. For typed wrappers,
use `assertSome`, `assertNone`, `assertSomeValue`, `assertOk`, `assertErr`, and
`assertOkValue`. The old `assertSuccess`/`assertError` names are not exported.
`fail(message)` records an explicit failure.

## Example

```aflat
.needs <std>
import {describe, it, assertTrue, assertFalse, summary} from "ATest" under test;

fn main() -> int {
    test.describe("Arithmetic", fn () {
        test.it("adds integers", fn () {
            test.assertTrue(2 + 2 == 4);
            test.assertFalse(2 + 2 == 5);
        });
    });
    test.summary();
    return 0;
};
```

Put tests at the `[build] test` path in `aflat.cfg` and run `aflat test`.
`aflat test --coverage` also reports production-line coverage. Inspect the
printed ATest summary: returning zero from `main` is not itself proof that its
recorded assertions passed.

## Current generic-helper limitation

The generic assertion helpers are present in the module, but standalone
imports of `assertEqual`, `assertOk`, and `assertOkValue` currently expose
compiler errors resolving their internal `markFailure` call. Result helpers
can additionally report a borrowed-receiver error for `unwrapErr`. The example
above uses the working non-generic boolean assertions. A comparison or explicit
result match followed by `assertTrue` is an alternative while those generic
imports are unresolved.
