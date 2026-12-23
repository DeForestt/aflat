#!/usr/bin/env python3
"""End-to-end checks for the HTTPS client library.

Builds a local PKI with OpenSSL (a root CA and a localhost leaf,
plus an unrelated "evil" root), starts two `openssl s_server`
TLS 1.3 instances limited to TLS_CHACHA20_POLY1305_SHA256 (the
one suite the client offers), and runs main.af against them:
a verified GET, two concurrent requests to the two servers,
an untrusted-root failure, a connection-refused failure, and a
final good GET. Everything is local and offline. Run from
anywhere:

    python3 test/runtime/https_client/run.py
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

EXPECTED = "https client checks ok"
CIPHERSUITES = "TLS_CHACHA20_POLY1305_SHA256"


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
    openssl("req", "-new", "-key", "leaf.key.pem", "-subj",
            "/CN=localhost", "-out", "leaf.csr", cwd=work)
    openssl("x509", "-req", "-in", "leaf.csr", "-CA", "root.crt.pem",
            "-CAkey", "root.key.pem", "-CAcreateserial", "-days",
            "3650", "-extensions", "ext", "-extfile", "leaf.cnf",
            "-out", "leaf.crt.pem", cwd=work)
    openssl("genpkey", "-algorithm", "RSA", "-pkeyopt",
            "rsa_keygen_bits:2048", "-out", "evil.key.pem", cwd=work)
    openssl("req", "-x509", "-key", "evil.key.pem", "-out",
            "evil.crt.pem", "-days", "3650", "-subj", "/CN=Evil Root",
            cwd=work)
    (work / "bundle.pem").write_text((work / "root.crt.pem").read_text())
    (work / "evil-bundle.pem").write_text(
        (work / "evil.crt.pem").read_text())


def free_port_pair() -> int:
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        base = probe.getsockname()[1]
    return base if base < 60000 else 18443


def start_server(work: Path, port: int, accepts: int) -> subprocess.Popen:
    log = open(work / f"sserver-{port}.log", "wb")
    return subprocess.Popen(
        ["openssl", "s_server", "-accept", f"127.0.0.1:{port}",
         "-cert", "leaf.crt.pem", "-key", "leaf.key.pem", "-tls1_3",
         "-ciphersuites", CIPHERSUITES, "-www", "-naccept",
         str(accepts)],
        cwd=work, stdout=log, stderr=subprocess.STDOUT)


def write_project(project: Path, source: str) -> None:
    (project / "src").mkdir(parents=True)
    (project / "bin").mkdir(parents=True)
    (project / "aflat.cfg").write_text("[build]\nmain = main\n")
    (project / "src" / "main.af").write_text(source)


def build(project: Path) -> subprocess.CompletedProcess:
    return subprocess.run(
        [str(AFLAT), "--no-cache", "build"],
        cwd=project,
        capture_output=True,
        text=True,
    )


def run_pass() -> bool:
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        make_pki(work)
        port_a = free_port_pair()
        (work / "ports.txt").write_text(f"{port_a}\n")
        project = work / "proj"
        write_project(project, (SUITE / "main.af").read_text())
        for name in ("bundle.pem", "evil-bundle.pem", "ports.txt"):
            (project / name).write_bytes((work / name).read_bytes())
        built = build(project)
        if built.returncode != 0:
            print(f"FAIL main: build failed\n{built.stdout}{built.stderr}")
            annotate("https_client main build",
                     built.stdout + built.stderr)
            return False
        if not (project / "bin" / "a.out").exists():
            print("FAIL main: build produced no bin/a.out")
            annotate("https_client main build",
                     "build exited 0 but produced no bin/a.out")
            return False
        servers = [start_server(work, port_a, 8),
                   start_server(work, port_a + 1, 8)]
        try:
            time.sleep(1.0)
            ran = subprocess.run(
                [str(project / "bin" / "a.out")],
                cwd=project,
                capture_output=True,
                text=True,
                timeout=180,
            )
        finally:
            for server in servers:
                server.kill()
        if ran.returncode != 0:
            print(f"FAIL main: exited {ran.returncode}\n"
                  f"{ran.stdout}{ran.stderr}")
            annotate(f"https_client main run (exit {ran.returncode})",
                     ran.stdout + ran.stderr)
            return False
        if EXPECTED not in ran.stdout:
            print(f"FAIL main: expected output missing {EXPECTED!r}\n"
                  f"{ran.stdout}{ran.stderr}")
            annotate("https_client main output", ran.stdout + ran.stderr)
            return False
    print("PASS main")
    return True


def main() -> int:
    if not AFLAT.exists():
        print(f"aflat binary not found at {AFLAT}; build the compiler first")
        return 1
    ok = run_pass()
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
