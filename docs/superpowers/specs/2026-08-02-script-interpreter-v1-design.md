# Script Interpreter v1 — Design

**Date:** 2026-08-02
**Status:** approved for planning
**Phase:** 3 (portable C11 + SDL3 rewrite)
**Depends on:** engine-scaffold-v1 (landed 2026-08-02), `dis --trace` oracle (`tools/parse7l.py`, commit `b8895f8`)

## Purpose

Timon & Pumbaa's Jungle Games ships its game logic as a bytecode script embedded
in the type-14 resources of each `.BIN` scene container. The original engine runs
this through three machines:

1. **Record executor** (`0xD904`) — walks a tag stream, one variable-length record
   at a time, sized by a per-tag table at `0xD478`, dispatching each record to a
   handler and following control-flow records (jump / if / switch / end).
2. **RPN expression VM** (`0x2DD2`) — a stack machine over 40 opcodes, embedded in
   statement/if/expr records, that reads and writes script variables and calls
   builtins.
3. **Builtin library** (`0x1E32`) — 114 native functions (random, trig, string
   compare, sprite/audio/object ops) callable from the VM.

Reimplementing these three, plus their effect handlers, is the bulk of Phase 3.
This spec covers **v1 only**: a *structural walk* — the executor skeleton and the
VM built and proven correct in isolation, with no live value execution and no
effect handlers. It establishes the architecture and a corpus-wide equivalence
proof against the existing Python disassembler, so that v2 (live execution) is a
well-factored increment rather than a rewrite.

## Scope

### In scope (v1)

- **`stream` module** — the record size table (port of Python `record_size`) and
  the branch-following CFG walk (port of Python `disassemble_stream`). Emits an
  ordered record list `{offset, tag, size, branch_targets}`.
- **`expr` module** — the RPN VM: all 40 opcodes, a callback-based environment for
  variable access and builtin dispatch. Fully built and unit-tested on
  hand-assembled bytecode. **Not driven by the walk in v1.**
- **Oracle test** — `test_walk_corpus`: walk every type-14 resource in every `.BIN`
  in C, diff against the `dis --trace` golden trace. Pass = zero mismatches, zero
  unknown tags, across the whole corpus. Env-gated (`JUNGLE_DATA`), SKIP (exit 77)
  when data absent.
- **Synthetic unit tests** — `test_stream` (size table on hand-built records),
  `test_expr` (VM golden values).

### Out of scope (deferred to v2+)

- Live value execution: real variable store wired to the walk, runtime branch
  decisions (if-taken / switch-case selection by evaluated guard).
- Any effect handler (sprite draw, audio, window, timer, object create/destroy).
- Real builtins (v1 exercises the VM's builtin *dispatch* via a fake env only).
- The external-function and script-call paths (`call.extern`, tag `0x4E` scene
  linkage) beyond parsing their record sizes.

## Why "structural walk only"

The Python `dis` tool already accounts for 100% of every type-14 resource by doing
a **CFG traversal** — it follows jump/if/switch targets and visits both arms of
each branch — and it never evaluates anything. It gets record *sizes* for
statement/if/expr records straight from a `u16` length field in the record header,
not by parsing the expression. Therefore:

- The v1 executor needs **no values and makes no runtime branch decisions**; it
  reproduces the same static CFG traversal.
- The RPN VM is **genuinely decoupled** from the walk — the walk never calls it.
- The walk's output is directly diffable against `dis --trace`, giving a
  corpus-wide C-vs-Python equivalence proof over ~24,000 records across 13
  containers.

The live executor in v2 differs from the v1 walk in exactly one structural way:
branch decisions become value-driven (follow one arm) instead of visit-both, and
records dispatch to real effect handlers. Same skeleton, so v1 is a true
foundation, not throwaway.

## Architecture

Two new modules under `engine/src/script/`, one public header each, following the
existing one-module-per-header convention (`rle.h`, `palette.h`, …). The engine
library stays SDL-free; the interpreter is pure data-in/data-out.

```
engine/
  include/jungle/
    stream.h        # record size table + CFG walk
    expr.h          # RPN VM + env interface
  src/script/
    stream.c
    expr.c
  tests/
    test_stream.c        # synthetic: size table
    test_expr.c          # synthetic: VM golden values
    test_walk_corpus.c   # gated: walk vs dis --trace
```

### Module 1 — `stream`

**Record sizing.** A pure, table-driven function that returns the total byte size
of the record at a given offset, plus its tag:

```c
// Returns JG_OK and sets *tag, *size for the record at buf[pos].
// JG_ERR on out-of-bounds or an unknown/zero-size tag.
jg_status jg_record_size(const uint8_t *buf, size_t len, size_t pos,
                         uint16_t *tag, uint16_t *size, jg_error *e);
```

Ports Python `record_size` (`tools/parse7l.py`). It serves the **non-control**
tags: the size comes from the fixed 120-entry table at `0xD478` (values enumerated
in `findings/stream_tag_sizes.csv`) except for these variable rules:

| Tag (dec / hex) | Meaning        | Size rule       |
|-----------------|----------------|-----------------|
| 1               | draw/composite | `(buf[pos+5] + 3) * 2` |
| 76 / 0x4C       | stmt           | `u16 @ pos+2`   |
| 78 / 0x4E       | scene linkage  | `u16 @ pos+6`   |
| 89 / 0x59       | expr           | `u16 @ pos+2`   |

**Control tags are sized by the walk, not by `jg_record_size`.** As in Python
`disassemble_stream`, `jg_stream_walk` computes their sizes inline, and those are
the values the `--trace` oracle records:

| Tag (dec / hex) | Meaning    | Size the walk records                     |
|-----------------|------------|-------------------------------------------|
| 37 / 0x25       | jmp        | `4`                                       |
| 38 / 0x26       | if-compare | `10` (header only — operands sit beyond)  |
| 43 / 0x2B       | switch     | `10` (header only — case table is a data region) |
| 77 / 0x4D       | if         | `u16 @ pos+4`                             |
| 79 / 0x4F       | if variant | `u16 @ pos+4`                             |
| 44 / 0x2C, 0    | end / null | `2` / `4`                                 |

Note the recorded size for if-compare (38) and switch (43) is the **header size**,
deliberately smaller than the record's full extent — this is what `disassemble_stream`
records and therefore what the oracle expects. (Python `record_size` returns the
*total* size for those two, `u16@+2` and `u16@+6`; the walk does not use it for
control tags.)

**CFG walk.** Reproduces Python `disassemble_stream`:

```c
typedef struct {
    size_t   offset;      // record start within the resource
    uint16_t tag;
    uint16_t size;
    size_t   succ[JG_MAX_SUCC];   // branch targets, in engine order
    uint8_t  succ_count;
} jg_walk_rec;

// Walk from `entry`, following control flow, visiting each record once.
// Calls `emit(ctx, &rec)` per record in traversal order.
// Returns JG_ERR and sets *e on an unknown tag / bad size (a "stop").
jg_status jg_stream_walk(const uint8_t *buf, size_t len, size_t entry,
                         void (*emit)(void *ctx, const jg_walk_rec *r),
                         void *ctx, jg_error *e);
```

Control-flow semantics (all branch distances are **signed int16**, relative to the
record start — backward distances are loops):

- **jmp (0x25):** size 4; one successor at `pos + (int16)@+2`; no fall-through.
- **if / if-variant (0x4D / 0x4F):** size = `u16 @+4`; successor (false arm) at
  `pos + (int16 skip)@+2`; fall-through (true arm) at `pos + size`.
- **if-compare (0x26):** size 10; successor at `pos + (int16 else)@+2`;
  fall-through at `pos + 10`.
- **switch (0x2B):** header size 10; table at `pos + (u16 tbl)@+4`, `cnt = buf[+8]`
  entries of 6 bytes each; successors = default `pos + (int16)@+6` plus each case
  distance `pos + (int16)@(tbl+4+6k)`; fall-through at `pos + 10`. The table region
  `[tbl, tbl + 6·cnt)` is a data region, not walked.
- **end (0x2C) / null (0x00):** path terminator; falls through only if the next
  bytes form a plausible record (mirrors the Python `plausible_record` check).
- **all other tags:** size from `jg_record_size`; single fall-through at
  `pos + size`.

A worklist dedups by offset (each record visited once); targets equal to `len` are
one-past-the-end and end the path.

The corpus test provides the diff oracle; the size table and control-flow math are
additionally unit-tested on synthetic hand-built records so failures localize
without needing game data.

### Module 2 — `expr`

The RPN VM: a stack machine over the 40 opcodes in `findings/stream_expr_tokens.csv`.
Kept pure — no game state inside — via a callback environment:

```c
typedef struct jg_expr_env {
    int32_t (*var_read)  (void *ctx, uint16_t uid);
    void    (*var_write) (void *ctx, uint16_t uid, int32_t val);
    int32_t (*call_builtin)(void *ctx, uint16_t fn_id,
                            const int32_t *args, uint16_t argc);
    void *ctx;
} jg_expr_env;

// Evaluate the expression bytecode in buf[..len]. Result (top of stack at the
// terminating `end` opcode) in *out. JG_ERR on stack over/underflow, div-by-0,
// or malformed bytecode.
jg_status jg_expr_eval(const uint8_t *buf, size_t len,
                       const jg_expr_env *env, int32_t *out, jg_error *e);
```

**Opcode groups** (full list in the findings CSV):

- **Stack/immediate:** `push.imm` (1), `push.var` (2), `push.addr` (4), `deref`
  (5), `dup.deref` (39), `end` (0).
- **Arithmetic/logic:** neg, not, bnot, add, sub, mul, div (div-by-0 error path),
  mod, eq/le/lt/ge/gt/ne, land, lor, band, bor, xor (14–32).
- **Increment/decrement:** pre/post inc/dec on an lvalue (33–36).
- **Short-circuit:** `sc.or` (37) and `sc.and` (38), each with a `u16` skip
  distance — the one place the VM's instruction pointer jumps.
- **Lvalue/array:** `store` (8), `idx.addr` (6), `arr.read` (3).
- **Calls:** `call.builtin` (12) — pops `argc`, pops the fn id, gathers args, calls
  `env->call_builtin`. `call.extern` (13) — the script-function path; **v1 parses
  and validates it but treats it as a no-op through the env** (real frame/locals
  handling is v2).

**Lvalue model.** The original works on DS-relative slot addresses. For portability
the VM represents an lvalue as its **uid slot index** (an abstract token), not a
raw pointer: `push.addr uid` pushes the encoded slot; `store` pops value + slot and
calls `env->var_write`; `deref` reads via `env->var_read`. Array ops (`idx.addr`,
`arr.read`) compute `base + idx*2` over the same abstract space. `var_read`/
`var_write` therefore fully define the variable semantics, and v1 tests supply a
small array-backed fake env.

**v1 testing.** Golden-value unit tests on hand-assembled bytecode: arithmetic,
comparisons, precedence via the RPN order, both short-circuit forms (the trickiest
opcodes), a `call.builtin` against a stub env, and the error paths (div-by-0,
underflow). No game data required.

## Test oracle

**`dis --trace`** (landed, commit `b8895f8`) emits one TSV line per walked record:

```
<res_index>\t<offset>\t<tag>\t<size>\t<comma-separated succ offsets>
```

Verified: trace line count equals the `dis` record count on all 13 containers, and
jmp/if/switch records carry their branch targets. This is the golden reference.

**`test_walk_corpus`** (env-gated, SKIP 77 when `JUNGLE_DATA` unset):

1. For each `.BIN` under `JUNGLE_DATA`, read the golden trace from
   `$JUNGLE_DATA/traces/<BIN>.trace` (generated once by `parse7l.py dis --trace`).
2. Walk every type-14 resource in C via `jg_stream_walk`, collecting the same
   `{res, offset, tag, size, succ}` tuples.
3. Diff. **Pass = identical record set, identical order within each resource, zero
   walk stops.** The `succ` column is compared too, so branch-following logic is
   proven, not just the size table.

Decoupling the C test from live Python (via pre-generated trace files) keeps ctest
self-contained; trace generation is a documented one-time setup step, not a test
dependency.

## File layout & build

- New sources added to `engine/CMakeLists.txt` library list: `src/script/stream.c`,
  `src/script/expr.c`.
- New tests via the existing `jg_add_test()` helper: `test_stream`, `test_expr`,
  `test_walk_corpus` (with `SKIP_RETURN_CODE 77`).
- No new third-party dependencies. Builds clean under the existing
  `-Wall -Wextra -Werror` / MSVC `/W4 /WX` and the ASan/UBSan CI job — the latter
  is the key safety net, since the walk indexes into untrusted `.BIN` bytes.

## Risks & mitigations

- **Signed branch distances.** Reading a distance unsigned mostly "works" but
  corrupts loops. Mitigation: the `succ`-column diff against the oracle catches any
  sign error immediately (a backward loop target would mismatch).
- **Faithful port of `plausible_record` / gap handling.** The 0x2C/0x00
  fall-through heuristic is subtle. Mitigation: it is exercised directly by the
  corpus diff; any divergence surfaces as a record-count mismatch.
- **VM lvalue abstraction drift.** The abstract-slot model must still round-trip
  the store/deref/array opcodes the corpus uses. Mitigation: v1 unit tests cover
  each; v2's live env validates against real variable behavior. Array ops are
  lower-frequency and may be finished in v2 if v1 tests reveal ambiguity — noted,
  not assumed.

## Definition of done (v1)

- `jg_record_size` and `jg_stream_walk` implemented; `test_stream` passes.
- `jg_expr_eval` implemented for all 40 opcodes; `test_expr` passes including
  short-circuit and error paths.
- `test_walk_corpus` passes on the full 13-container corpus (or SKIPs cleanly with
  no data): zero mismatches, zero stops.
- All CI jobs green (3 OS × compilers + sanitizers).
- `PROJECT.md` Phase 3 checkbox for the interpreter updated to reflect the landed
  structural walk + isolated VM; v2 (live execution) noted as the next item.

## v2-forward notes (carried from the v1 final review)

These do not affect v1 (the VM is never executed by the walk), but must be
resolved before the live executor lands:

- **Array element stride / uid address space.** v1 implements `idx.addr`/`arr.read`
  with `base + idx*2`, matching `findings/stream_expr_tokens.csv` (the real
  `0x2DD2` handler addresses 2-byte words). But the VM's abstract lvalue model
  treats a uid as a *slot index*, and the two only agree if `push.addr`/`store`
  also operate in byte-offset space. Pin the whole uid address model (slot-index
  vs byte-offset, and therefore the stride) against the real `0x2DD2` handler and
  the `0x151E`/`0x27FC` variable tables when wiring live execution. The `test_array`
  unit test locks the current `*2` choice so a v2 change is a deliberate, visible edit.
- **`call.builtin` argc cap.** v1 caps builtin argc at 16 (fixed `args[16]`). Verify
  against the real builtin library `0x1E32`; widen if any builtin takes more.
- **`call.extern` frame operand.** The v1 stub reads `argc` but ignores the
  `frame_size` word; v2's locals-frame push (`0x2D3E`, DS:0x10AC) needs it.
```
