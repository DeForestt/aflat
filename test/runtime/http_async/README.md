# Aflat async HTTP server runtime tests

From the repository root, build the compiler with CMake and rebuild all standard
libraries, then run:

```sh
python3 test/runtime/http_async/run.py
```

The harness builds two isolated projects with the repository compiler and
libraries:

* `async_app.af` — `AsyncEndpoint` handlers served by `Server.listenAsync`,
  bounded with `setMaxConnections` so the process exits on its own. Routes
  cover an echo handler, a handler that suspends on a timer, an error-path
  handler (the error renders as a 500), and an "instant" handler that
  completes **without ever suspending** — the finding-#33 tripwire: awaiting
  an async function whose `result::<HTTPResponse>` is produced synchronously
  must still hand dispatch a valid result.
* `sync_app.af` — the same routes on the synchronous `listen()` path.

The same six requests are sent to both servers; each response must match its
expected status/body, and the sync and async responses (status line, headers,
body) must be identical — sync/async parity.
