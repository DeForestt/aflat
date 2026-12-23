#!/usr/bin/env python3
"""Generate a bignum cross-check program: random cases whose expected
results come from Python's built-in big integers (an implementation
independent of the AFlat one)."""
import random
import sys

random.seed(20261223)

def hx(b: bytes) -> str:
    return b.hex()

def rand_odd_int(bits):
    return random.getrandbits(bits) | (1 << (bits - 1)) | 1

def ib(v, nbytes=None):
    if nbytes is None:
        nbytes = max(1, (v.bit_length() + 7) // 8)
    return v.to_bytes(nbytes, "big")

cases = []

def add_case(kind, a, b, m, expected):
    cases.append((kind, ib(a) if isinstance(a, int) else a,
                  ib(b) if isinstance(b, int) else b,
                  ib(m) if isinstance(m, int) else m,
                  ib(expected) if isinstance(expected, int) else expected))

for bits in (8, 32, 64, 255, 256, 512, 1024, 2048):
    a = random.getrandbits(bits)
    b = random.getrandbits(bits)
    add_case("add", a, b, b"", a + b)
    add_case("sub", max(a, b), min(a, b), b"", max(a, b) - min(a, b))
    add_case("mul", a, b, b"", a * b)
    m = rand_odd_int(bits)
    add_case("mod", a * b + 12345, b"", m, (a * b + 12345) % m)
    add_case("modmul", a, b, m, (a * b) % m)

for bits in (256, 512, 1024, 2048, 4096):
    m = rand_odd_int(bits)
    base = random.getrandbits(bits + 64)
    add_case("modexp", base, 65537, m, pow(base, 65537, m))
for bits in (256, 1024):
    m = rand_odd_int(bits)
    base = random.getrandbits(bits)
    e = random.getrandbits(bits)
    add_case("modexp", base, e, m, pow(base, e, m))

P256 = int("FFFFFFFF00000001000000000000000000000000FFFFFFFFFFFFFFFFFFFFFFFF", 16)
N256 = int("FFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551", 16)
for prime in (P256, N256):
    for _ in range(3):
        a = random.randrange(2, prime)
        add_case("modinv", a, b"", prime, pow(a, -1, prime))

add_case("cmp", 5, 7, b"", b"")
add_case("cmp", 7, 5, b"", b"")
add_case("cmp", 2**256 - 1, 2**256 - 1, b"", b"")

lines = []
A = lines.append
A('.needs <std>')
A('.needs <asm>')
A('import {len, str_at} from "strings" under str;')
A('import {bn_from_bytes, bn_to_bytes, bn_cmp, bn_add, bn_sub, bn_mul, bn_mod, bn_modmul, bn_modexp, bn_modinv} from "Crypto" under bn;')
A('import vector from "Collections/Vector";')
A('import uni_string from "uni_string";')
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
A('fn hexof(const vector::<byte> v) -> local uni_string {')
A('  const let digits = uni_string("0123456789abcdef");')
A('  const let out = uni_string("");')
A('  for mutable usize i = 0; i < v.count(); i = i + 1 {')
A('    const let b = v.get(i).unwrap() as wrap i32;')
A('    const i32 hi = b / 16;')
A('    const i32 lo = b % 16;')
A('    out.push_in_place(digits.at(hi));')
A('    out.push_in_place(digits.at(lo));')
A('  };')
A('  return out;')
A('};')
A('')
A('fn strip0(const vector::<byte> v) -> local vector::<byte> {')
A('  const let out = vector::<byte>();')
A('  mutable usize i = 0;')
A('  mutable bool scanning = true;')
A('  while scanning {')
A('    if i + 1 >= v.count() { scanning = false; } else if v.get(i).unwrap() != 0 { scanning = false; } else { i = i + 1; };')
A('  };')
A('  while i < v.count() {')
A('    out.push_back(v.get(i).unwrap());')
A('    i = i + 1;')
A('  };')
A('  if out.count() == 0 { out.push_back(0 as wrap byte); };')
A('  return out;')
A('};')
A('')
A('fn expect_bytes(const vector::<u64> got, const adr want_hex, const adr label) -> i32 {')
A('  const let want = unhex(want_hex);')
A('  const let size = want.count();')
A('  const let raw = bn.bn_to_bytes(got, size);')
A('  const let a = strip0(raw);')
A('  const let b = strip0(want);')
A('  const let ha = hexof(a);')
A('  const let hb = hexof(b);')
A('  if ha.equals(hb) { return 0; };')
A('  io.print(`FAIL {label} got {ha} want {hb}\\n`);')
A('  return 1;')
A('};')
A('')
A('fn main() -> i32 {')
A('  mutable i32 failures = 0;')

for idx, (kind, a, b, m, want) in enumerate(cases):
    ah, bh, mh, wh = hx(a), hx(b), hx(m), hx(want)
    if kind == "cmp":
        av = int.from_bytes(a, "big"); bv = int.from_bytes(b, "big")
        wantc = -1 if av < bv else (1 if av > bv else 0)
        A(f'  const let x{idx} = bn.bn_from_bytes(unhex("{ah}")); const let y{idx} = bn.bn_from_bytes(unhex("{bh}")); const i32 c{idx} = bn.bn_cmp(x{idx}, y{idx}); if c{idx} != {wantc} {{ io.print("FAIL cmp {idx}\\n"); failures = failures + 1; }};')
    elif kind in ("add", "sub", "mul"):
        op = {"add": "bn_add", "sub": "bn_sub", "mul": "bn_mul"}[kind]
        A(f'  const let x{idx} = bn.bn_from_bytes(unhex("{ah}")); const let y{idx} = bn.bn_from_bytes(unhex("{bh}")); const let r{idx} = bn.{op}(x{idx}, y{idx}); failures = failures + expect_bytes(r{idx}, "{wh}", "{kind} {idx}");')
    elif kind == "mod":
        A(f'  const let x{idx} = bn.bn_from_bytes(unhex("{ah}")); const let y{idx} = bn.bn_from_bytes(unhex("{mh}")); const let r{idx} = bn.bn_mod(x{idx}, y{idx}); failures = failures + expect_bytes(r{idx}, "{wh}", "mod {idx}");')
    elif kind == "modmul":
        A(f'  const let x{idx} = bn.bn_from_bytes(unhex("{ah}")); const let y{idx} = bn.bn_from_bytes(unhex("{bh}")); const let z{idx} = bn.bn_from_bytes(unhex("{mh}")); const let r{idx} = bn.bn_modmul(x{idx}, y{idx}, z{idx}); failures = failures + expect_bytes(r{idx}, "{wh}", "modmul {idx}");')
    elif kind == "modexp":
        A(f'  const let x{idx} = bn.bn_from_bytes(unhex("{ah}")); const let y{idx} = bn.bn_from_bytes(unhex("{bh}")); const let z{idx} = bn.bn_from_bytes(unhex("{mh}")); const let r{idx} = bn.bn_modexp(x{idx}, y{idx}, z{idx}); failures = failures + expect_bytes(r{idx}, "{wh}", "modexp {idx}");')
    elif kind == "modinv":
        A(f'  const let x{idx} = bn.bn_from_bytes(unhex("{ah}")); const let y{idx} = bn.bn_from_bytes(unhex("{mh}")); const let r{idx} = bn.bn_modinv(x{idx}, y{idx}); failures = failures + expect_bytes(r{idx}, "{wh}", "modinv {idx}");')

A('  if failures == 0 {')
A('    io.print("bignum checks ok\\n");')
A('    return 0;')
A('  };')
A('  io.print(`bignum failures: {failures}\\n`);')
A('  return 1;')
A('};')

sys.stdout.write("\n".join(lines) + "\n")
print(f"# {len(cases)} cases", file=sys.stderr)
