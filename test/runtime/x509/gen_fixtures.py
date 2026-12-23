#!/usr/bin/env python3
"""Build the X.509 test fixtures with OpenSSL: a root CA (RSA), an
intermediate CA (EC P-256) signed by the root, and a leaf (RSA)
signed by the intermediate, plus a second unrelated root + leaf for
the untrusted case. Writes DER files and a PEM bundle of the root."""
import subprocess
import sys
from pathlib import Path

WORK = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent / "x509test"
WORK.mkdir(parents=True, exist_ok=True)

def run(*args):
    subprocess.run(args, capture_output=True, check=True, cwd=WORK)

def ext(name, text):
    (WORK / name).write_text(text)

ext("root.cnf", "[ext]\nbasicConstraints=critical,CA:TRUE,pathlen:1\nkeyUsage=critical,keyCertSign,cRLSign\nsubjectKeyIdentifier=hash\n")
ext("inter.cnf", "[ext]\nbasicConstraints=critical,CA:TRUE,pathlen:0\nkeyUsage=critical,keyCertSign,cRLSign\nsubjectKeyIdentifier=hash\n")
ext("leaf.cnf", "[ext]\nbasicConstraints=CA:FALSE\nkeyUsage=digitalSignature,keyEncipherment\nextendedKeyUsage=serverAuth\nsubjectAltName=DNS:www.example.com,DNS:example.com\nsubjectKeyIdentifier=hash\n")

def key(name, *args):
    if not (WORK / f"{name}.key.pem").exists():
        run("openssl", "genpkey", "-out", f"{name}.key.pem", *args)

def csr(name, cn):
    run("openssl", "req", "-new", "-key", f"{name}.key.pem", "-out", f"{name}.csr",
        "-subj", f"/CN={cn}")

def sign(csrname, ca, cakey, extfile, days="365"):
    run("openssl", "x509", "-req", "-in", f"{csrname}.csr", "-CA", ca, "-CAkey", cakey,
        "-CAcreateserial", "-out", f"{csrname}.crt.pem", "-days", days, "-extfile", extfile,
        "-extensions", "ext")
    run("openssl", "x509", "-in", f"{csrname}.crt.pem", "-outform", "DER", "-out", f"{csrname}.der")

key("root", "-algorithm", "RSA", "-pkeyopt", "rsa_keygen_bits:2048")
key("inter", "-algorithm", "EC", "-pkeyopt", "group:prime256v1")
key("leaf", "-algorithm", "RSA", "-pkeyopt", "rsa_keygen_bits:2048")
key("evil", "-algorithm", "RSA", "-pkeyopt", "rsa_keygen_bits:2048")
key("evil-leaf", "-algorithm", "RSA", "-pkeyopt", "rsa_keygen_bits:2048")

run("openssl", "req", "-x509", "-key", "root.key.pem", "-out", "root.crt.pem",
    "-days", "3650", "-subj", "/CN=Test Root",
    "-addext", "basicConstraints=critical,CA:TRUE,pathlen:1",
    "-addext", "keyUsage=critical,keyCertSign,cRLSign")
run("openssl", "req", "-x509", "-key", "evil.key.pem", "-out", "evil.crt.pem",
    "-days", "3650", "-subj", "/CN=Evil Root",
    "-addext", "basicConstraints=critical,CA:TRUE,pathlen:1",
    "-addext", "keyUsage=critical,keyCertSign,cRLSign")

csr("inter", "Test Intermediate")
sign("inter", "root.crt.pem", "root.key.pem", "inter.cnf")
csr("leaf", "www.example.com")
sign("leaf", "inter.crt.pem", "inter.key.pem", "leaf.cnf")
csr("evil-leaf", "www.example.com")
sign("evil-leaf", "evil.crt.pem", "evil.key.pem", "leaf.cnf")

(WORK / "bundle.pem").write_text((WORK / "root.crt.pem").read_text())
print("fixtures ok")
