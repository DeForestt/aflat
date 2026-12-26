#!/usr/bin/env python3
"""End-to-end checks for the HTTPS keep-alive session (HttpsSession).

Builds a local PKI with OpenSSL (a root CA and a localhost leaf,
plus an unrelated "evil" root), starts a small Python TLS 1.3
server (ChaCha suite only, matching the one suite the client
offers) that answers a scripted path table over keep-alive
connections and counts how many connections it accepts, and runs
main.af against it. The script walks Content-Length, chunked
(with a trailer), Connection: close, and read-to-close responses;
a correct session run accepts exactly 3 connections. Everything
is local and offline. Run from anywhere:

    python3 test/runtime/https_session/run.py
"""
import socket
import ssl
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
AFLAT = ROOT / "bin" / "aflat"
SUITE = Path(__file__).resolve().parent

EXPECTED = "https session checks ok"
EXPECTED_CONNECTIONS = 3


def annotate(title: str, text: str) -> None:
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


def openssl(*args, cwd) -> None:
    subprocess.run(["openssl", *args], cwd=cwd, capture_output=True,
                   check=True)


def make_pki(work: Path) -> None:
    (work / "leaf.cnf").write_text(
        "[ext]\nbasicConstraints=CA:FALSE\n"
        "keyUsage=digitalSignature,keyEncipherment\n"
        "extendedKeyUsage=serverAuth\n"
        "subjectAltName=DNS:localhost\nsubjectKeyIdentifier=hash\n")
    openssl("genpkey", "-algorithm", "RSA", "-pkeyopt",
            "rsa_keygen_bits:2048", "-out", "root.key.pem", cwd=work)
    openssl("req", "-x509", "-key", "root.key.pem", "-out",
            "root.crt.pem", "-days", "3650", "-subj", "/CN=Test Root",
            cwd=work)
    openssl("genpkey", "-algorithm", "RSA", "-pkeyopt",
            "rsa_keygen_bits:2048", "-out", "leaf.key.pem", cwd=work)
    openssl("req", "-new", "-key", "leaf.key.pem", "-out", "leaf.csr.pem",
            "-subj", "/CN=localhost", cwd=work)
    openssl("x509", "-req", "-in", "leaf.csr.pem", "-CA", "root.crt.pem",
            "-CAkey", "root.key.pem", "-CAcreateserial", "-out",
            "leaf.crt.pem", "-days", "3650", "-extensions", "ext",
            "-extfile", "leaf.cnf", cwd=work)
    openssl("genpkey", "-algorithm", "RSA", "-pkeyopt",
            "rsa_keygen_bits:2048", "-out", "evil.key.pem", cwd=work)
    openssl("req", "-x509", "-key", "evil.key.pem", "-out",
            "evil.crt.pem", "-days", "3650", "-subj", "/CN=Evil Root",
            cwd=work)


RESPONSES = {
    "/one": b"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nfirst",
    "/two": (b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n"
             b"Trailer: X-Sum\r\n\r\n6\r\nsecond\r\n0\r\n"
             b"X-Sum: abc\r\n\r\n"),
    "/three": (b"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n"
               b"Connection: close\r\n\r\nthird"),
    "/four": b"HTTP/1.1 200 OK\r\nContent-Length: 6\r\n\r\nfourth",
    "/five": b"HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n\r\nfifth",
    "/six": b"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nsixth",
}
CLOSE_AFTER = {"/three", "/five"}


class Server:
    def __init__(self, ctx):
        self.ctx = ctx
        self.connections = 0
        self.stop = False
        self.sock = socket.socket()
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(8)
        self.sock.settimeout(0.5)
        self.port = self.sock.getsockname()[1]

    def serve(self):
        while not self.stop:
            try:
                raw, _ = self.sock.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            try:
                conn = self.ctx.wrap_socket(raw, server_side=True)
            except (ssl.SSLError, OSError):
                # Includes clients that reject our certificate
                # (the untrusted-root check) and reset mid-flight.
                raw.close()
                continue
            self.connections += 1
            threading.Thread(target=self.handle, args=(conn,),
                             daemon=True).start()

    def handle(self, conn):
        conn.settimeout(15)
        buf = b""
        try:
            while True:
                while b"\r\n\r\n" not in buf:
                    chunk = conn.recv(65536)
                    if not chunk:
                        return
                    buf += chunk
                head, buf = buf.split(b"\r\n\r\n", 1)
                lines = head.split(b"\r\n")
                parts = lines[0].split(b" ")
                if len(parts) < 2:
                    return
                path = parts[1].decode()
                length = 0
                for line in lines[1:]:
                    if line.lower().startswith(b"content-length:"):
                        length = int(line.split(b":", 1)[1].strip())
                while len(buf) < length:
                    chunk = conn.recv(65536)
                    if not chunk:
                        return
                    buf += chunk
                body, buf = buf[:length], buf[length:]
                if path == "/echo":
                    resp = (b"HTTP/1.1 200 OK\r\nContent-Length: "
                            + str(len(body)).encode() + b"\r\n\r\n" + body)
                elif path in RESPONSES:
                    resp = RESPONSES[path]
                else:
                    resp = (b"HTTP/1.1 404 Not Found\r\n"
                            b"Content-Length: 0\r\n\r\n")
                conn.sendall(resp)
                if path in CLOSE_AFTER:
                    return
        except (ssl.SSLError, OSError):
            return
        finally:
            try:
                conn.close()
            except OSError:
                pass


def main() -> int:
    work = Path(tempfile.mkdtemp(prefix="https-session-"))
    make_pki(work)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_3
    ctx.maximum_version = ssl.TLSVersion.TLSv1_3
    if hasattr(ctx, "set_ciphersuites"):
        ctx.set_ciphersuites("TLS_CHACHA20_POLY1305_SHA256")
    # Otherwise the client's single offered suite decides anyway.
    ctx.load_cert_chain(work / "leaf.crt.pem", work / "leaf.key.pem")
    server = Server(ctx)
    thread = threading.Thread(target=server.serve, daemon=True)
    thread.start()
    session_txt = (
        f"{server.port}\n{work / 'root.crt.pem'}\n{work / 'evil.crt.pem'}\n")
    # Build the suite file in a scratch project dir.
    proj = work / "proj"
    (proj / "src").mkdir(parents=True)
    (proj / "bin").mkdir()
    (proj / "aflat.cfg").write_text('[build]\nmain = "main"\n')
    (proj / "src" / "main.af").write_text((SUITE / "main.af").read_text())
    (proj / "session.txt").write_text(session_txt)
    built = subprocess.run([str(AFLAT), "build"], cwd=proj,
                           capture_output=True, text=True)
    if built.returncode != 0:
        annotate("https session build", built.stdout + built.stderr)
        return 1
    try:
        run = subprocess.run([str(proj / "bin" / "a.out")], cwd=proj,
                             capture_output=True, text=True, timeout=120)
        out = run.stdout + run.stderr
    except subprocess.TimeoutExpired:
        annotate("https session run", "timed out")
        return 1
    finally:
        server.stop = True
        server.sock.close()
    if EXPECTED not in out:
        annotate("https session run", out)
        return 1
    time.sleep(0.3)
    if server.connections != EXPECTED_CONNECTIONS:
        annotate("https session connections",
                 f"accepted {server.connections}, "
                 f"expected {EXPECTED_CONNECTIONS}")
        return 1
    print(EXPECTED)
    return 0


if __name__ == "__main__":
    sys.exit(main())
