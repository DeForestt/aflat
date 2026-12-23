#!/usr/bin/env python3
"""Generate signature-verification cross-checks. All keys, signatures
and digests are produced by OpenSSL / hashlib — an implementation
independent of the AFlat one. Emits an AFlat program on stdout."""
import hashlib
import subprocess
import sys
from pathlib import Path

WORK = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent / "sigtest"
WORK.mkdir(parents=True, exist_ok=True)

def run(*args, inp=None):
    return subprocess.run(args, input=inp, capture_output=True, check=True).stdout

def read_tlv(buf, pos):
    tag = buf[pos]; pos += 1
    ln = buf[pos]; pos += 1
    if ln & 0x80:
        n = ln & 0x7F
        ln = int.from_bytes(buf[pos:pos+n], "big"); pos += n
    return tag, buf[pos:pos+ln], pos + ln

def parse_rsa_spki(der):
    _, body, _ = read_tlv(der, 0)
    _, _, p = read_tlv(body, 0)
    _, bits, _ = read_tlv(body, p)
    inner = bits[1:]
    _, rsaseq, _ = read_tlv(inner, 0)
    _, n, p2 = read_tlv(rsaseq, 0)
    _, e, _ = read_tlv(rsaseq, p2)
    return n.lstrip(b"\x00"), e.lstrip(b"\x00")

def parse_ec_spki(der):
    _, body, _ = read_tlv(der, 0)
    _, _, p = read_tlv(body, 0)
    _, bits, _ = read_tlv(body, p)
    return bits[1:]

def parse_ecdsa_sig(der):
    _, body, _ = read_tlv(der, 0)
    _, r, p = read_tlv(body, 0)
    _, s, _ = read_tlv(body, p)
    return r, s

HASH = {"sha256": (1, hashlib.sha256), "sha384": (2, hashlib.sha384), "sha512": (3, hashlib.sha512)}

def key(name, *genargs):
    pem = WORK / f"{name}.pem"
    if not pem.exists():
        run("openssl", "genpkey", "-out", str(pem), *genargs)
    pub = run("openssl", "pkey", "-in", str(pem), "-pubout", "-outform", "DER")
    return pem, pub

cases = []

def H(b):
    return b.hex()

msg = b"DeForestt's TLS stack signs nothing; it only verifies. 0123456789"

rsa_keys = {}
for bits in (2048, 4096):
    pem, pub = key(f"rsa{bits}", "-algorithm", "RSA", "-pkeyopt", f"rsa_keygen_bits:{bits}")
    n, e = parse_rsa_spki(pub)
    rsa_keys[bits] = (pem, n, e)

def emit_pkcs1(bits, alg, tamper=False, wrong_hash=False):
    pem, n, e = rsa_keys[bits]
    hid, hfn = HASH[alg]
    (WORK / "msg.bin").write_bytes(msg)
    sig = subprocess.run(["openssl", "dgst", f"-{alg}", "-sign", str(pem), str(WORK / "msg.bin")],
                         capture_output=True, check=True).stdout
    digest = hfn(msg).digest()
    if tamper:
        sig = sig[:-1] + bytes([sig[-1] ^ 1])
    if wrong_hash:
        digest = hashlib.sha384(msg).digest() if alg == "sha256" else hashlib.sha256(msg).digest()
        hid = 2 if alg == "sha256" else 1
    want = "false" if (tamper or wrong_hash) else "true"
    cases.append(
        f'  failures = failures + check(crypto.rsa_pkcs1_verify(unhex("{H(n)}"), unhex("{H(e)}"), {hid}, unhex("{H(digest)}"), unhex("{H(sig)}")) == {want}, "pkcs1 {bits} {alg} tamper={tamper} wrong={wrong_hash}");')

def emit_pss(bits, alg, mgf_alg, saltlen_sign, saltlen_arg, tamper=False):
    pem, n, e = rsa_keys[bits]
    hid, hfn = HASH[alg]
    mgf_id = HASH[mgf_alg][0]
    digest = hfn(msg).digest()
    (WORK / "digest.bin").write_bytes(digest)
    sig = subprocess.run(["openssl", "pkeyutl", "-sign", "-inkey", str(pem),
                          "-pkeyopt", f"digest:{alg}", "-pkeyopt", "rsa_padding_mode:pss",
                          "-pkeyopt", f"rsa_pss_saltlen:{saltlen_sign}", "-pkeyopt", f"rsa_mgf1_md:{mgf_alg}",
                          "-in", str(WORK / "digest.bin")], capture_output=True, check=True).stdout
    if tamper:
        sig = sig[:10] + bytes([sig[10] ^ 0x40]) + sig[11:]
    want = "false" if tamper else "true"
    cases.append(
        f'  failures = failures + check(crypto.rsa_pss_verify(unhex("{H(n)}"), unhex("{H(e)}"), {hid}, {mgf_id}, {saltlen_arg}, unhex("{H(digest)}"), unhex("{H(sig)}")) == {want}, "pss {bits} {alg} mgf={mgf_alg} salt={saltlen_arg} tamper={tamper}");')

ec_pem, ec_pub = key("ec256", "-algorithm", "EC", "-pkeyopt", "group:prime256v1")
point = parse_ec_spki(ec_pub)

def emit_ecdsa(alg, tamper=False):
    hid, hfn = HASH[alg]
    (WORK / "msg.bin").write_bytes(msg)
    sig = subprocess.run(["openssl", "dgst", f"-{alg}", "-sign", str(ec_pem), str(WORK / "msg.bin")],
                         capture_output=True, check=True).stdout
    r, s = parse_ecdsa_sig(sig)
    if tamper:
        s = s[:-1] + bytes([s[-1] ^ 2])
    digest = hfn(msg).digest()
    want = "false" if tamper else "true"
    cases.append(
        f'  failures = failures + check(crypto.ecdsa_p256_verify(unhex("{H(point)}"), unhex("{H(digest)}"), unhex("{H(r)}"), unhex("{H(s)}")) == {want}, "ecdsa {alg} tamper={tamper}");')

emit_pkcs1(2048, "sha256")
emit_pkcs1(2048, "sha384")
emit_pkcs1(2048, "sha512")
emit_pkcs1(4096, "sha256")
emit_pkcs1(2048, "sha256", tamper=True)
emit_pkcs1(2048, "sha256", wrong_hash=True)
emit_pss(2048, "sha256", "sha256", 32, 32)
emit_pss(2048, "sha512", "sha512", 64, 64)
emit_pss(2048, "sha384", "sha384", 20, -1)
emit_pss(4096, "sha256", "sha256", 32, 32)
emit_pss(2048, "sha256", "sha256", 32, 32, tamper=True)
emit_ecdsa("sha256")
emit_ecdsa("sha384")
emit_ecdsa("sha512")
emit_ecdsa("sha256", tamper=True)

out = []
A = out.append
A('.needs <std>')
A('.needs <asm>')
A('import {len, str_at} from "strings" under str;')
A('import {rsa_pkcs1_verify, rsa_pss_verify, ecdsa_p256_verify} from "Crypto" under crypto;')
A('import vector from "Collections/Vector";')
A('import {print} from "io" under io;')
A('')
A('fn hexval(const char c) -> i32 {')
A('  const i32 code = 0 + c;')
A('  if (code >= 48) & (code <= 57) return code - 48;')
A('  if (code >= 97) & (code <= 102) return code - 87;')
A('  return code - 55;')
A('};')
A('')
A('fn unhex(const adr s) -> local vector::<byte> {')
A('  const let out = vector::<byte>();')
A('  const i32 n = str.len(s);')
A('  mutable i32 i = 0;')
A('  while i + 1 < n {')
A('    const i32 hi = hexval(str.str_at(s, i));')
A('    const i32 lo = hexval(str.str_at(s, i + 1));')
A('    const i32 pair = hi * 16 + lo;')
A('    out.push_back(pair as wrap byte);')
A('    i = i + 2;')
A('  };')
A('  return out;')
A('};')
A('')
A('fn check(const bool cond, const adr label) -> i32 {')
A('  if !cond {')
A('    io.print(`FAIL {label}\\n`);')
A('    return 1;')
A('  };')
A('  return 0;')
A('};')
A('')
A('fn main() -> i32 {')
A('  mutable i32 failures = 0;')
out.extend(cases)
A('  if failures == 0 {')
A('    io.print("sign checks ok\\n");')
A('    return 0;')
A('  };')
A('  io.print(`sign failures: {failures}\\n`);')
A('  return 1;')
A('};')
sys.stdout.write("\n".join(out) + "\n")
print(f"# {len(cases)} cases", file=sys.stderr)
