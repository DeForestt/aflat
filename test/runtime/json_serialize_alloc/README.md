# json_serialize_alloc

Regression suite for allocation-flat JSON serialization.

`JSON.stringify()` / `stringify(indent)` now cost exactly the
returned value's allocations — the returned `uni_string` object
plus its single reserved buffer (2 allocations), with **zero
per-node cost** for objects and lists of any size or depth:

- the builder is a buffer-less `uni_string` (new no-arg `init()`)
  reserved once to the exact serialized size (a private
  `serializedSize` pass in JSON.af mirrors `stringifyInto`), instead
  of a `""` starter buffer grown by a doubling `af_realloc` chain;
- object iteration no longer pays a heap-boxed `option` per
  entry: `unordered_map.next()` returns a `local` option, mirroring
  `Vector.next()` and the `ParseCursor` change in the stacked
  cursor PR;
- object iteration no longer pays two heap `LockGuard`s per node
  either: JSON.af binds the additive
  `unordered_map.localIterationGuard()` (a `local LockGuard`,
  released at scope exit, never deleted) in both the size pass and
  the write pass. The heap `iterationGuard()` and its established
  bind-and-delete caller pattern are untouched;
- additive `stringify() -> local uni_string` overloads (added with
  DeForestt's permission) let a caller that binds the result
  `local` pay only the single buffer allocation (1).

Measured per stringify, original base → first pass → this pass:
flat 11 → 4 → **2**, wide (200 objects × 4 fields) 1,211 → 402 →
**2**, deep (40 levels) 126 → 82 → **2**, 16 KiB string 16 → 4 →
**2**, pretty 21 → 10 → **2**; local-bound stringify: **1** (the
buffer alone — the bytes of a dynamically sized owned string have
to live in exactly one allocation).

`JsonSerializable` serialize + stringify of the pinned 3-field DTO
(adr/int/bool): **77**, and a hand-built JSON tree with the same
three `set`s measures the identical 77 — `serialize()` itself adds
zero over the tree-build floor, which decomposes as: unordered_map
construction 6 (buckets are now built lazily on first insert; an
empty map used to cost ~47 in pre-built bucket shells), one-time
bucket materialization 44 on the first `set`, ~8 per field
(JSON node + Box + entry/key copies), plus stringify's 2.

The DTO in this suite has no `uni_string` field on purpose: the
`uni_string` `@json_field` path is a documented pre-existing bug
(Dec 5 findings; a uni_string field serializes aliased bytes —
`"name"`, `"label"`, or `null` depending on allocation layout —
and under this branch's layout a 200-iteration serialize loop over
a 4-field DTO segfaults inside that read). Its output is not
deterministic, so no deterministic suite can pin it; the 4-field
shape is measured single-shot in the PR (87) instead. When that
upstream bug is fixed, add the field back and re-pin.

`main.af` pins deterministic per-workload allocation bounds
(measured + headroom), exact output-length checksums, and zero
retention. The long escaped-string fixture also compares serialized
bytes exactly for both heap and local results, including escaped object
keys, every supported escape, and raw UTF-8. No wall-clock timing
is asserted.
