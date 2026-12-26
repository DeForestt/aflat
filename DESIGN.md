# Function-local IR — v1 design

**Status:** v1 built and verified locally on branch
`feat/function-local-ir` (base: `aflat-serialize-allocfree` HEAD
1d7894d0, aflat 0.11.7, main lineage through #740). Nothing pushed.

**Flag:** `--opt-ir` / `--no-opt-ir`.
**Default:** ON in the delivered tree — flipped from the development
opt-in only after every verification gate below passed, matching the
shipped asm passes (default ON with a `--no-opt-*` escape hatch).
**Flip criterion (explicit):** primes bench answers verified and
clean under `MALLOC_PERTURB_=165`; compiler unit + runtime suites at
baseline parity with the pass on; leak probes at baseline; flag-off
output byte-identical to the base compiler. If any gate had failed,
the tree would have shipped default-OFF with the failing gate named.

## Why this shape

The Dec 25 4-way bench (Python / AFlat / Node / C++) isolated the
remaining gap to C++ on array loops (12.9–15.2×) to one mechanism:
AFlat's codegen is stack-spilled — every local lives in a frame slot
(`-N(%rbp)`), every operation loads and re-stores it, and no loop
state stays in a register. AST-level strength reduction was measured
and rejected (−5% where it wins, +36% where it loses — a spilled
compiler charges per *operation*, so only register residency pays).
An LLVM backend was refused by DeForestt outright. What remains is
the smallest IR that can hold values across a loop back-edge and
assign them to registers: a **function-local** IR.

## IR form

The IR is built per function, at the asm stage (`src/ASM.cpp`,
`runIRPasses`, inside `File::optimize()` after the function-level
asm passes and before the peephole rules), from the function's
structured `asmc::Instruction` list — the same asm-as-IR substrate
the Dec 20 optimizer decision chose, now with the missing analyses
layered on it:

- **Basic blocks / CFG:** the segment CFG already used by the
  function passes (`buildSegCFG` over `segmentFunctions` segments
  with the exact codegen prologue).
- **Named values:** frame slots are the virtual registers. Each
  `-N(%rbp)` slot is a named, mutable vreg; instructions are
  three-address operations over vregs and physical registers. This
  is an SSA-*like* register IR without SSA construction: v1 does not
  rename on assignment or insert phi nodes, because the allocator
  below assigns whole-function intervals and the liveness analysis
  is exact without SSA. (SSA is the natural v2 if interval splitting
  is ever wanted.)
- **Liveness:** classic backward dataflow over the block CFG,
  per vreg, iterated to fixpoint, then refined to per-instruction
  live-before sets.
- **Register allocation:** priority linear scan degenerated to
  whole-function intervals — candidates are sorted by loop hotness
  (accesses inside backward-jump loop intervals) and the top *k* are
  assigned, in order, to the free callee-saved registers
  (pool: r12, r13, r14, r15, rbx). A register is "free" only if the
  function body never references it in any width. Promoted registers
  are saved to a small frame extension (the prologue `subq` is grown
  in 16-byte steps, preserving call alignment) right after the
  prologue, and restored before every `Return`/`TailJmp`, so a
  promoted function is ABI-clean for its caller.

## Eligibility — fallback is a feature

A function, or an individual slot, falls back to the untouched stack
codegen on *any* doubt:

- Function-level: exact codegen prologue required; no alternate
  entry points (interior roots, entry-label-targeted, or
  address-taken functions follow private compiler protocols); no
  `SysCall`; no call to — and no name resembling — async/task/frame
  machinery. **Async functions are ineligible in v1**: #731's typed
  frames mirror the native frame layout, and this pass must not
  disturb that.
- Slot-level: every access must be a full-width (QWord/AUTO) operand
  that the pass models, and the operand-field occurrence count must
  equal the printed-text occurrence count (any cmov/setcc/lea/
  partial-width/float access the pass cannot see disqualifies the
  slot); its inferred byte range must overlap no other referenced
  slot; it must have both a use and a definition; it must **not be
  live-in at function entry** (no use before a dominating def — so
  the register needs no initial load); it must **not be live across
  any Call** (AFlat-generated callees treat r12–r15 as bare scratch,
  so a value carried over a call could be clobbered — the sieve
  shape passes because `af_malloc`/`af_free` sit outside the loops
  and no loop slot is live at those calls); and it must be hot
  (≥3 accesses inside a loop interval).

With `--no-opt-ir`, output is byte-identical to the base compiler:
the pass is skipped entirely.

## What v1 deliberately does NOT do

- **No vectorization / SIMD.** Explicitly out of scope. C++ keeps a
  real edge on byte-array kernels even after this pass.
- No SSA construction, no interval splitting, no spilling of a
  promoted value mid-function (whole-function intervals only —
  a vreg that doesn't get a register keeps its stack slot for the
  whole function, exactly as today).
- No promotion across calls, no class/ownership-typed values (the
  IR only ever sees full-width frame slots; anything else is not a
  candidate), no option/result operand handling (compound operands
  are heap addresses in this codegen, never plain slots — and any
  shape the pass cannot model is rejected by the occurrence
  accounting rule).
- No interprocedural analysis; no changes to codegen, the AST, or
  the pipeline in `main.cpp` beyond plumbing the flag.
- No new targets: x86-64 only, like the existing asm passes.

## Pass ordering is load-bearing (measured, not guessed)

An experimental placement *before* the function-level passes was
tried and reverted: copy propagation synthesizes new frame-slot
loads as substitutes (observed: a constant `movq $0` to a promoted
slot was rewritten into a load from a *different* slot it had proved
equal), and the cmov pass creates new slot operands. Either,
applied after promotion, would read/write the stale memory copy of
a value whose live home is a register. The shipped order — inliner,
then function passes, then IR, then peephole — is the only sound
one with these passes as they are; the peephole rules after the IR
pass only delete instructions or rewrite register operands and
never synthesize a frame-slot reference.

## Measured results (Dec 25, 2026, this VM)

Primes bench (`bench-ir/`, aflat-adr shapes, 5 interleaved rounds,
answers and accumulators verified every round, harness run under
`MALLOC_PERTURB_=165`):

| Workload | IR off (median ms) | IR on (median ms) | Change |
|---|---|---|---|
| Sieve count 10⁷ | 171.9 [169.5–175.9] | 171.3 [166.9–177.7] | −0.3% |
| Sieve sum 2·10⁶ | 34.4 [33.3–35.4] | 31.4 [30.9–33.5] | −8.7% |
| Trial division π(200000) | 40.1 [39.5–42.1] | 39.6 [39.5–42.3] | −1.2% |

(An earlier identical run under heavier host load — absolutes
~305/57/70 ms — showed −0.7% / −0.9% / +2.1%: direction on sieve-sum
is consistent, sieve-count and trial are within noise of zero.)

**Honest reading:** the infrastructure works and is safe, but v1's
speedup is small. The reason is visible in the emitted code:
promotion removes the slot load/store, but this codegen evaluates
every expression through a push/pop register shuffle
(`push %rdi; push %rdx; mov …; add; pop …`), so the per-iteration
instruction count barely moves (sieveCount: 295 → 299 lines,
including the 4 save/restore lines). The slot traffic was L1-hot;
the shuffle is the cost. Register residency was a *necessary*
condition for closing the C++ gap, not a sufficient one — the next
lever is the expression-evaluation model itself (keeping operands
in the promoted registers across an expression instead of
re-deriving them through scratch registers), which is v2 work on
top of this IR, not a different IR.

Promotions on the target shapes (via `AFLAT_IR_STATS=1`):
`sieveCount`/`sieveSum`: buffer slot → `%r13`, index slot → `%r12`;
`piTrial`: `x` → `%r13`, `d` → `%r12`, plus one hot temp → `%r14`.

## Verification summary (all at the shipped default-ON state)

- Primes bench: answers + accumulators verified, `MALLOC_PERTURB_=165`
  clean, off vs on back-to-back in the same sessions.
- Runtime suites (`test/runtime/*/run.py`, 51 suites): **51/51** at
  base, 51/51 with the pass off in this tree, **51/51 at default-on**
  — including the leak-sensitive suites (box_lifecycle,
  heap_boxed_returns, vector allocation counts, raw_buffer).
- Unit tests (`a.test`, full run): 371/372 — the single failure
  ("signed integers wrap and use signed division, comparison and
  shift", `test_SizedTypes.cpp:167`, ran==2304) reproduces
  *identically on the unmodified base compiler* on this machine;
  it is pre-existing and unrelated (and a.test does not parse CLI
  flags, so the IR pass is inactive inside it). Main selector:
  346/346 cases, 1562 assertions.
- `--no-opt-ir` output is byte-identical to the base compiler on
  the bench file; default output differs exactly by the promotions.
- Fallback examples verified: a loop whose accumulator/index are
  live across a non-inlined `uni.print` call gets **zero**
  promotions (whole-function fallback); a loop calling a small
  helper promotes once the asm inliner has merged the callee (no
  call remains in the body, so no value is live across one).
