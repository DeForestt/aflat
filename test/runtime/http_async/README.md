# Aflat async HTTP server runtime tests

From the repository root, build the compiler with CMake and rebuild all standard
libraries, then run:

```sh
python3 test/runtime/http_async/run.py
```

The harness builds three isolated projects with the repository compiler and
libraries:

* `async_app.af` — `AsyncEndpoint` handlers served by `Server.listenAsync`,
  bounded with `setMaxConnections` so the process exits on its own. Routes
  cover an echo handler, a handler that suspends on a timer, an error-path
  handler (the error renders as a 500), and an "instant" handler that
  completes **without ever suspending** — the finding-#33 tripwire: awaiting
  an async function whose `result::<HTTPResponse>` is produced synchronously
  must still hand dispatch a valid result. Its `main` is async and awaits
  `listenAsync` directly.
* `sync_app.af` — the same routes on the synchronous `listen()` path.
* `mw_app.af` — middleware on the async path: an async `beforeMetaAsync`
  hook that suspends on a timer before stamping the message (the stamp
  proves the dispatcher awaited the hook), a sync-only hook whose stamp
  must still land inline, a middleware registering both sync and async
  before hooks where the async key must win, and an async `afterMetaAsync`
  hook that marks the response with a header. Its `main` is synchronous
  and crosses into the async serve path with an explicit `run`.

Both fixtures exercise default dispatch and custom endpoint methods, including
exact and wildcard matches. The same eight requests are sent to both servers; each response must match its
expected status/body, and the sync and async responses (status line, headers,
body) must be identical — sync/async parity.
