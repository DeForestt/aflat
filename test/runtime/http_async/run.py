#!/usr/bin/env python3
"""Runtime checks for the async HTTP server (listenAsync).

Builds two fixture projects with the repository compiler:

* async_app.af -- AsyncEndpoints served by listenAsync, bounded with
  setMaxConnections so the process exits on its own. Routes cover an
  echo handler, a handler that suspends on a timer, an error-path
  handler, and an "instant" handler that completes WITHOUT ever
  suspending -- the finding-#33 tripwire: awaiting an async function
  whose result is produced synchronously must still hand dispatch a
  valid result::<HTTPResponse>.
* sync_app.af -- the same routes on the synchronous listen() path.
* mw_app.af -- middleware on the async path: an async before hook
  that suspends before stamping (the stamp proves the dispatcher
  awaited it), a sync-only hook whose stamp must still land, a
  duel-registered hook pair where the async key must win, and an
  async after hook that marks the response. Its main is synchronous
  and crosses with an explicit `run`; async_app's main is async and
  awaits listenAsync directly.

The same requests are sent to both servers; status line, headers
and body must match exactly between the sync and async paths
(sync/async parity), and each response must match its expected
status/body.

Run from anywhere:

    python3 test/runtime/http_async/run.py
"""
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
AFLAT = ROOT / "bin" / "aflat"
SUITE = Path(__file__).resolve().parent

ASYNC_PORT = 18081
SYNC_PORT = 18082
MW_PORT = 18083

MW_BODY = "async=yes;sync=yes;duel=async;"

# (method, path, body, expected_status, expected_body)
REQUESTS = [
    ("POST", "/echo", "hello async", "200", "hello async"),
    ("GET", "/wait", None, "200", "waited"),
    ("GET", "/instant", None, "200", "instant 4950"),
    ("GET", "/fail", None, "500", None),
    ("GET", "/error/notFound", None, "404", "notFound"),
    ("GET", "/error/forbidden", None, "403", "forbidden"),
    ("GET", "/error/badRequest", None, "400", "badRequest"),
    ("GET", "/error/notImplemented", None, "501", "notImplemented"),
    ("GET", "/error/internal", None, "500", "internal"),
    ("GET", "/error/other", None, "500", "other"),
    ("GET", "/missing", None, "501", None),
    ("GET", "/custom", None, "200", "custom exact"),
    ("GET", "/custom/tail", None, "200", "custom tail"),
    ("GET", "/instant", None, "200", "instant 4950"),
]


def annotate(title: str, text: str) -> None:
    def esc(s: str) -> str:
        return (s.replace("%", "%25").replace("\r", "%0D")
                 .replace("\n", "%0A"))
    def esc_prop(s: str) -> str:
        return esc(s).replace(":", "%3A").replace(",", "%2C")
    lines = [ln for ln in text.splitlines() if ln.strip()][:10] or ["(no output)"]
    for ln in lines:
        print(f"::error title={esc_prop(title)}::{esc(ln[:400])}", flush=True)


def build_project(project: Path, source_name: str) -> bool:
    (project / "src").mkdir(parents=True)
    (project / "bin").mkdir(parents=True)
    (project / "aflat.cfg").write_text("[build]\nmain = main\n")
    (project / "src" / "main.af").write_text((SUITE / source_name).read_text())
    built = subprocess.run(
        [str(AFLAT), "--no-cache", "build"],
        cwd=project, capture_output=True, text=True,
    )
    if built.returncode != 0:
        print(f"FAIL build {source_name}\n{built.stdout}{built.stderr}")
        annotate(f"http_async build {source_name}", built.stdout + built.stderr)
        return False
    if not (project / "bin" / "a.out").exists():
        print(f"FAIL build {source_name}: no bin/a.out produced")
        annotate(f"http_async build {source_name}", "no bin/a.out")
        return False
    return True


def wait_for_port(port: int, proc: subprocess.Popen, timeout: float = 15.0) -> bool:
    deadline = time.time() + timeout
    while time.time() < deadline:
        if proc.poll() is not None:
            return False
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.25):
                return True
        except OSError:
            time.sleep(0.05)
    return False


def send_request(port: int, method: str, path: str, body: str | None) -> tuple[str, list[str], str]:
    payload = body.encode() if body else b""
    req = f"{method} {path} HTTP/1.1\r\nHost: localhost\r\nContent-Length: {len(payload)}\r\n\r\n".encode() + payload
    with socket.create_connection(("127.0.0.1", port), timeout=10) as sock:
        sock.sendall(req)
        # The server frames responses with Content-Length and keeps
        # the connection open (HTTP/1.1 keep-alive); read exactly one
        # framed response, then close.
        raw_bytes = b""
        while True:
            head, sep, body = raw_bytes.partition(b"\r\n\r\n")
            if sep:
                length = None
                for line in head.split(b"\r\n")[1:]:
                    if line.lower().startswith(b"content-length:"):
                        length = int(line.split(b":", 1)[1].strip())
                if length is not None and len(body) >= length:
                    raw_bytes = head + sep + body[:length]
                    break
            data = sock.recv(65536)
            if not data:
                break
            raw_bytes += data
    raw = raw_bytes.decode("utf-8", "replace")
    head, _, resp_body = raw.partition("\r\n\r\n")
    lines = head.split("\r\n")
    status_line = lines[0]
    headers = sorted(lines[1:])
    return status_line, headers, resp_body


def exercise(port: int, label: str) -> list[tuple[str, list[str], str]] | None:
    results = []
    for method, path, body, want_status, want_body in REQUESTS:
        try:
            status_line, headers, resp_body = send_request(port, method, path, body)
        except OSError as exc:
            print(f"FAIL {label} {method} {path}: {exc}")
            annotate(f"http_async {label}", str(exc))
            return None
        status = status_line.split(" ", 2)[1] if " " in status_line else ""
        if status != want_status:
            print(f"FAIL {label} {method} {path}: status {status_line!r}, want {want_status}")
            annotate(f"http_async {label}", status_line)
            return None
        if want_body is not None and resp_body != want_body:
            print(f"FAIL {label} {method} {path}: body {resp_body!r}, want {want_body!r}")
            annotate(f"http_async {label}", resp_body)
            return None
        results.append((status_line, headers, resp_body))
    print(f"PASS {label}: {len(REQUESTS)} requests as expected")
    return results


def run_async(project: Path) -> list | None:
    proc = subprocess.Popen(
        [str(project / "bin" / "a.out")],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
    )
    try:
        if not wait_for_port(ASYNC_PORT, proc):
            out = proc.stdout.read() if proc.stdout else ""
            print(f"FAIL async server did not start\n{out}")
            annotate("http_async async start", out)
            return None
        results = exercise(ASYNC_PORT, "async")
        try:
            rc = proc.wait(timeout=15)
        except subprocess.TimeoutExpired:
            print("FAIL async server did not exit after maxConnections requests")
            annotate("http_async async exit", "still running after bound reached")
            return None
        if rc != 0:
            out = proc.stdout.read() if proc.stdout else ""
            print(f"FAIL async server exited {rc}\n{out}")
            annotate(f"http_async async exit {rc}", out)
            return None
        return results
    finally:
        if proc.poll() is None:
            proc.kill()


def run_sync(project: Path) -> list | None:
    proc = subprocess.Popen(
        [str(project / "bin" / "a.out")],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
    )
    try:
        if not wait_for_port(SYNC_PORT, proc):
            print("FAIL sync server did not start")
            annotate("http_async sync start", "port never opened")
            return None
        return exercise(SYNC_PORT, "sync")
    finally:
        proc.kill()
        proc.wait(timeout=10)


def run_mw(project: Path) -> bool:
    proc = subprocess.Popen(
        [str(project / "bin" / "a.out")],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
    )
    try:
        if not wait_for_port(MW_PORT, proc):
            out = proc.stdout.read() if proc.stdout else ""
            print(f"FAIL mw server did not start\n{out}")
            annotate("http_async mw start", out)
            return False
        try:
            status_line, headers, resp_body = send_request(MW_PORT, "GET", "/mw", None)
        except OSError as exc:
            print(f"FAIL mw GET /mw: {exc}")
            annotate("http_async mw", str(exc))
            return False
        status = status_line.split(" ", 2)[1] if " " in status_line else ""
        if status != "200":
            print(f"FAIL mw GET /mw: status {status_line!r}, want 200")
            annotate("http_async mw", status_line)
            return False
        if resp_body != MW_BODY:
            print(f"FAIL mw GET /mw: body {resp_body!r}, want {MW_BODY!r}")
            annotate("http_async mw", resp_body)
            return False
        if not any(h.lower() == "x-mw-after: async" for h in headers):
            print(f"FAIL mw GET /mw: missing 'X-Mw-After: async' header in {headers!r}")
            annotate("http_async mw", str(headers))
            return False
        for path, expected_status, expected_body in [("/stop", "401", "stopped"), ("/error", "500", "blocked error")]:
            line, short_headers, body = send_request(MW_PORT, "GET", path, None)
            if line.split(" ")[1] != expected_status or expected_body not in body:
                print(f"FAIL {path}: {line!r}, {body!r}")
                return False
            lowered = [h.lower() for h in short_headers]
            if "x-mw-after: async" not in lowered or "x-stop-after: yes" not in lowered or "x-late-after: yes" in lowered:
                print(f"FAIL {path}: missing reached after hooks: {short_headers!r}")
                return False
        try:
            rc = proc.wait(timeout=15)
        except subprocess.TimeoutExpired:
            print("FAIL mw server did not exit after maxConnections requests")
            annotate("http_async mw exit", "still running after bound reached")
            return False
        if rc != 0:
            out = proc.stdout.read() if proc.stdout else ""
            print(f"FAIL mw server exited {rc}\n{out}")
            annotate(f"http_async mw exit {rc}", out)
            return False
        print("PASS mw: async hooks awaited, sync hook stamped inline, async key wins")
        return True
    finally:
        if proc.poll() is None:
            proc.kill()


def main() -> int:
    if not AFLAT.exists():
        print(f"aflat binary not found at {AFLAT}; build the compiler first")
        return 1
    ok = True
    with tempfile.TemporaryDirectory() as tmp:
        async_project = Path(tmp) / "async_app"
        sync_project = Path(tmp) / "sync_app"
        mw_project = Path(tmp) / "mw_app"
        if not build_project(async_project, "async_app.af"):
            ok = False
        if not build_project(sync_project, "sync_app.af"):
            ok = False
        if not build_project(mw_project, "mw_app.af"):
            ok = False
        if not ok:
            return 1
        if not run_mw(mw_project):
            ok = False
        async_results = run_async(async_project)
        if async_results is None:
            ok = False
        sync_results = run_sync(sync_project)
        if sync_results is None:
            ok = False
        if ok:
            if async_results != sync_results:
                for i, (a, s) in enumerate(zip(async_results, sync_results)):
                    if a != s:
                        print(f"FAIL parity request {i}: async={a!r} sync={s!r}")
                        annotate("http_async parity", f"async={a} sync={s}")
                ok = False
            else:
                print("PASS parity: sync and async responses identical")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
