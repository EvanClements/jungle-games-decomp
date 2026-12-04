# Builtin 57 (`strcmp`) — implementation-ready port spec

Status: **analysis complete, implementation not started.** This is the
spec for the last string-cluster builtin that shipped content actually
calls (TODO.md:409-413). Everything below is either (a) read directly out
of the shipped containers, (b) already decoded in `PROJECT.md` /
`findings/builtin_port_status.md` / `findings/stream_builtins.csv`, or
(c) explicitly flagged as an open Ghidra question (§7). No guessing is
presented as fact.

Related: `findings/builtin_port_status.md:340-358` (resolver decode),
`findings/stream_builtins.csv:6` (id 57 → `1008:0e48`, imports
`USER.430=LSTRCMP`), `findings/descriptor_bank.md:63-97` (`resolve()`,
tag 0x3B/0x3C), `TODO.md:409`.

---

## 1. Summary of what the port needs

| item | verdict |
|---|---|
| Call sites in shipped content | **22**, in 6 of 13 containers |
| Distinct operand values | `8`,`9` (5 containers), `9`,`10` (SCOR), `11`, `0x803E` |
| Argument order | `args[0]` = leftmost = `a`; `args[1]` = `b` |
| Comparison | case-**sensitive** byte compare (Win16 `LSTRCMP`, USER.430; the insensitive one is id **58** = USER.471) |
| Result used by scripts | sign only: `strcmp(..) < 0` (12 sites), `!= 0` (11 sites, one of them stored first) |
| Needs a string table | **yes** — a 128-byte-slot pool addressed by 1-based handle, plus a resource-string namespace |
| Who fills the pool | **not decodable from the containers** → §7 Q1-Q4. Only candidate writer visible in shipped data: tag 0x3B `kind=1` (profile string load), and even that loads ≤ 5 slots |

Implementation footprint: one new `jg_runtime_ops` hook + a runtime-owned
string pool + `case 57` in `builtin_cb()` + a scene-side resolver (plus an
optional populator) + two unit tests and one corpus-gated test.

---

## 2. (a) All 22 call sites

Produced with:

```
python3 tools/builtin_usage.py /home/evan/Games/Jungle --sites 57
```

which prints `container resNNNN +0xOFF argc=2 [operand texts]`. Note the
tool prints the **raw unsigned** immediate in the text column (it sign
extends only the numeric value, `tools/builtin_usage.py:57-60`), so the
second operand of the `11`-sites is shown as `32830` = `0x803E` = `-32706`
as a signed 16-bit. The VM hands the builtin an `int32_t`, so the wrapper
must cast `(uint16_t)args[n]` to recover the handle word.

Site shape: every site is either an `IF` record (tag `0x4D`) or a `STMT`
record (tag `0x4C`); the RPN is laid out as
`push.imm 57, push.imm a, push.imm b, call.builtin(argc=2), [push.imm 0, lt|ne]
| [store]`.

### 2.1 Group A — `strcmp(pool_a, pool_b) < 0` (12 sites)

Raw record (identical in all five minigame containers, `+0x1d3`):

```
4d 00 | 81 00 | 19 00 | 01 39 00 01 08 00 01 09 00 0c 04 00 02 00 01 00 00 18 00
tag   | else  | size  | push 57, push 8, push 9, call(2), push 0, lt(0x18), end
```

and at `+0xa4` (else = `0x01d4`, call's unused word is 3 instead of 4):

```
4d 00 d4 01 19 00 01 39 00 01 08 00 01 09 00 0c 03 00 02 00 01 00 00 18 00
```

| container | res (IF, `+0x1d3`) | res (IF, `+0x0a4`) | operands |
|---|---|---|---|
| JUNGBUGD.BIN | 133 | 134 | 8, 9 |
| JUNGBURP.BIN | 131 | 132 | 8, 9 |
| JUNGHIPP.BIN  | 132 | 133 | 8, 9 |
| JUNGPINB.BIN  | 133 | 134 | 8, 9 |
| JUNGSHOT.BIN  | 131 | 132 | 8, 9 |
| JUNGSCOR.BIN  | 327 | 328 | **9, 10** |

Token decode: `0x18` = decimal 24 = `lt` in `findings/stream_expr_tokens.csv`,
so the pushed condition is `strcmp(a,b) < 0` (RPN pops rhs=`0`, lhs=result).
The `else` word at record `+2` is a *relative* distance (`0x81` → `0x1d3+0x81
= 0x254`; `0x1d4` → `0xa4+0x1d4 = 0x278`), which is what `parse7l.py dis`
renders as `else goto L_0254 / L_0278`; `+4` is the total record size (25).

Why SCOR differs by one: the same shared library code was re-compiled per
scene by the 7th Level authoring tool, and the string variables were
renumbered. The *same* +1 shift shows up in the sibling tag-0x3C save that
follows the IF — BUGD/HIPP/PINB/BURP/SHOT save pool handle `7`
(`3c 00 07 00 5c 80 0e 00 00 01`), SCOR saves pool handle `8`
(`3c 00 08 00 29 81 02 00 00 01`). That is independent evidence that the
strcmp operands are *string variables of the current scene*, not fixed
global strings.

Context (JUNGBUGD res0133, from `parse7l.py dis`): two audio ops
(`alloc 08 00 58 80 01 00 05 00`, `alloc 09 00 58 80 01 00 06 00`), then
the `strcmp(8,9) < 0` IF, whose two arms play those two sounds in opposite
order, each followed by `3c` (save string handle 7 to profile) and
`callscript(134)`. So Group A is the **ordering/insertion decision of a
two-entry high-score list** — exactly what a `strcmp` is for.

### 2.2 Group B — `strcmp(11, <resource string 0x803E>)` (10 sites)

IF form (`+0x85`), condition `!= 0` (token `0x1b` = decimal 27 = `ne`):

```
4d 00 42 00 19 00 01 39 00 01 0b 00 01 3e 80 0c 02 00 02 00 01 00 00 1b 00
```

STMT form (`+0x88`), `v13ff = strcmp(11, 0x803E)`:

```
4c 00 17 00 04 ff 13 01 39 00 01 0b 00 01 3e 80 0c 02 00 02 00 08 00
```

| container | res (IF `+0x85`) | res (STMT `+0x88`) |
|---|---|---|
| JUNGBUGD.BIN | 418 | 424 |
| JUNGBURP.BIN | 416 | 422 |
| JUNGHIPP.BIN  | 417 | 423 |
| JUNGPINB.BIN  | 418 | 424 |
| JUNGSHOT.BIN  | 416 | 422 |

Operands are **identical in all five containers** (`11` and `0x803E`), which
is expected: `11` is a scene string variable that happens to get the same
number in each minigame, and `0x803E` is a *resource* string (bit 15 = the
resource-string form of the handle, §3).

Context: the immediately preceding record (`+0x7b`) of the same resource
(JUNGBUGD res0418, JUNGBURP res0416, JUNGHIPP res0417, JUNGPINB res0418,
JUNGSHOT res0416) is
`3b 00 0b 00 3d 81 0f 00 00 01` = tag 0x3B **`kind=1` (string) load** of
string handle `11` from profile (`key` = resource string `0x813D`, `file` =
string handle `0x000F`). So the compared string `11` was just read from
WIN.INI and is compared against a hard-coded resource string: the classic
"is the stored entry the default/empty marker?" test. The STMT form stores
the same comparison in `v13ff`, which the following record
(`+0x9f IF v13ff`) consumes (`res0424 +0x88 … 0x9f`).

### 2.3 What can and cannot be said about the string *contents*

* The two pool handles per site (`8/9`, `9/10`, `11`) resolve to slots
  `7/8`, `8/9`, `10` of the runtime pool (§3).
* `0x803E` resolves to the resource-string namespace, index `0x3E` = 62.
* **No container stores the compared text.** Whole-file ASCII scans of all
  13 `.BIN`s find only (i) the slot-4 name/INI table, (ii) `jung*.bin` scene
  names inside tag-0x4E prologues, and (iii) binary noise. Container
  resource 62 in every minigame container is a *type-14 command stream*
  (e.g. JUNGBUGD res62 = 13 bytes `4c 00 0d 00 01 5d 00 0d 01 00 00 00 00`),
  so `0x803E` is **not** a plain "container resource index → text" lookup.
  Treat the contents as unknown until §7 Q1/Q4 are answered.

---

## 3. (b) The string-handle model

### 3.1 The resolver (decoded 2026-12-02, `JUNGLE.EXE` seg2 `0xe9c0`)

```
handle == 0      -> null
handle & 0x8000  -> "resource string": clear bit 15, resource lookup
else             -> index = (handle & 0x7FFF) - 1  ->  pool slot
```

Source: `findings/builtin_port_status.md:342-358`, `TODO.md:109-113`.
Consequences worth writing down for the port:

* The pool namespace is **1-based** (`-1`), so slot `i` has handle `i+1`
  and `handle == 0` is the null string. `0xFFFF` has bit 15 set, so it takes
  the resource-string branch (index `0x7FFF`), not slot `0x7FFE` -- see section
  9.1, which corrects the earlier reading.
* The resource namespace is a **separate, flag-selected** namespace. Shipped
  content uses both forms in the same record fields (below), so the two must
  live behind one `resolve()`.
* The per-slot stride is **128 bytes**, and the getchar/setchar builtins
  bound string positions at `i < 0x7F` (`findings/stream_builtins.csv:30-31`)
  — i.e. 127 usable chars + NUL. That is why the slot size is 128.

### 3.2 The pool descriptor block

`[0x10A0]:[0x10A2]` (far pointer, i.e. offset in DS:0x10A0, segment in
DS:0x10A2) points at a block of **24-byte entries**, count in `[0x150C]`.
The resolver additionally reads a **limit word at `base + 24*count + 0x12`**
and the **string-data far pointer at `base + 24*count + 0x14/+0x16`**, then
returns `data + index*128`.

Two readings are consistent with that arithmetic; neither is proven:

* **R-a:** `count` = capacity, entries are `count` × 24 bytes, and the words
  at `base + 24*count + 0x12/0x14/0x16` are *the DS globals that follow the
  static table* (a pool byte-limit and the pool far pointer). Entries are
  then opaque 24-byte records.
* **R-b:** the block is `count` 24-byte entries *plus* a trailer entry at
  index `count` that carries the limit and pool pointer.

Either way the **entry field layout is unknown** (§7 Q3) and — importantly —
**nothing in the resolver's return path reads it**: the returned pointer is
`pool + index*128`, so `strcmp` is insensitive to the entry layout. The only
thing `strcmp` needs is: (1) the pool exists with ≥ 11 slots for the shipped
corpus, (2) each slot is a NUL-terminated ≤127-char string, (3) the limit
word bounds the index.

### 3.3 Who populates it

Everything the containers can prove:

* **Not the scripts.** Builtins 118 (`strcpy`), 116/117 (`get/setchar`),
  99/100 (`indexOf`), 58 (`stricmp`) all have **zero** call sites
  (`findings/builtin_port_status.md:288-292`). Record tag `0x77` ("copy
  payload into global string buffer `DS:0x5AAC`", `PROJECT.md:239`) occurs
  **0 times** in all 13 containers (verified by a full record walk). So no
  script can write a pool slot in shipped content.
* **Tag 0x3B / 0x3C *is* used with `kind=1` (the string variant)**, 50 loads
  and 65 saves across the corpus (`FUN_1008_aa68`, layout
  `{tag, slot, key, file, cipher, kind}`, `findings/descriptor_bank.md:88-97`).
  In these records all three words are *string handles*, e.g.

  | container | res/off | tag | slot | key | file | kind |
  |---|---|---|---|---|---|---|
  | JUNGBUGD | 418 `+0x7b` | 0x3B load | `11` | `0x813D` | `0x000F` | 1 |
  | JUNGBUGD | 424 `+0x56` | 0x3C save | `11` | `0x813D` | `0x000F` | 1 |
  | JUNGBUGD | 133 `+0x20c` | 0x3C save | `7` | `0x805C` | `0x000E` | 1 |
  | JUNGBUGD | 132 `+0x52` | 0x3C save | `0x803E` | `0x0002` | `0x000E` | 1 |
  | JUNGSCOR | 327 `+0x20c` | 0x3C save | `8` | `0x8129` | `0x0002` | 1 |
  | JUNGSCOR | 405 `+0x183` | 0x3B load | `4` | `0x8142` | `0x803E` | 1 |

  Note both namespaces appear in the *same* record; `slot` is sometimes a
  pool handle (`7`, `8`, `11`) and sometimes a resource handle (`0x803E`),
  which is the strongest evidence that one resolver serves both.
  (Caveat: the string variant never fires before the first pool strings
  exist, so this cannot bootstrap the table on its own; and `PROJECT.md:357`
  retracted the earlier "0x3B/0x3C binds uids" reading — the *numeric*
  variant `kind=0` writes a script uid slot, 99+99 records.)
* **Therefore the pool must be engine-initialised** (startup and/or scene
  load, probably from the slot-4 name/INI table — the only text in a
  container that contains exactly the INI keys the 0x3B records use:
  `SlowCpu`, `LoMem`, `FreeSpace`, `Hyena`, `LASTSCORE`, `Name%d`,
  `Score%d`, `%d`, `%d%04d`, `%9s` …). None of those strings exist in
  `JUNGLE.EXE` or any DLL, so the containers' slot 4 is their only source.
  **Which routine copies what into which slot is not decodable here**
  (§7 Q2/Q4).
* Lifetime: unknown whether the pool survives a scene switch (§7 Q8).
  Shipped use is within a single scene's lifetime, so a per-scene pool is
  sufficient for the port.

### 3.4 Bonus evidence: handle values seen in shipped data

All `0x80xx` words used as `key`/`file`/`slot` in tag 0x3B/0x3C records
(41 distinct: `0x8000, 0x8008, 0x8028, 0x802E, 0x803E, 0x8047, 0x8052,
0x805C, 0x8065, 0x8066, 0x808D, 0x80B6, 0x80DE, 0x8108, 0x810E, 0x811B,
0x8128, 0x8129, 0x8133, 0x813D, 0x8142, 0x8148, 0x814C, 0x824B, 0x8253,
0x8259, 0x825B, 0x8260-0x8269, 0x826B, 0x826F, 0x8274, 0x827A, 0x827D,
0x8281, 0x8282, 0x828B, 0x828F`) — a resource-string index space reaching
at least `0x28F` = 655. That rules out "index into the slot-4 name table"
(≤ 86 entries) as the resource namespace's backing store, and it is the main
reason §7 Q1 matters.

---

## 4. (c) Exact `strcmp` semantics

What the repo proves:

1. **Import identity** (`findings/stream_builtins.csv:6-7`): id 57 →
   `1008:0e48` → `USER.430` = **LSTRCMP**; id 58 → `USER.471` = LSTRCMPI.
   Two different imports ⇒ **57 is the case-sensitive** member. (The other
   direction — "57 is insensitive" — is excluded because that would make 58
   redundant.)
2. **Argument order**: `engine/src/script/expr.c:151-163` pops
   `argc` values right-to-left into `args[k]`, so `args[0]` is the
   **leftmost** pushed operand. `findings/descriptor_bank.md:104-105`
   confirms the same order in the original wrappers.
3. **Return value is only used as a sign** at all 22 sites:
   `< 0` (12) and `!= 0` (11 uses; the STMT form stores it and a later
   `IF v13ff` tests non-zero). No site uses the magnitude, and none compares
   with `> 0`.
4. **16-bit at the boundary**: the handle operands arrive as `int32_t`
   immediates (`0x803E` arrives as `-32706`), so the wrapper must use
   `(uint16_t)args[n]`.

Not proven here (must not be invented): whether the wrapper returns the full
`strcmp` byte difference or a normalized `-1/0/1`; whether the VM widens the
16-bit `AX` result with `CWD` (sign) or `XOR AH,AH`; what the wrapper does
with a null handle. All three are invisible to shipped content because only
the sign is consumed. §7 Q5/Q6.

Port contract (safe for every shipped site, documented as a divergence
otherwise):

```c
/* Compare as unsigned bytes, stop at the first difference or a NUL.
   Returns <0, 0, >0; the magnitude is the first differing byte difference
   (C strcmp / Win16 LSTRCMP shape). Case-sensitive. */
static int32_t jg_strcmp(const char *a, const char *b) {
    for (;; a++, b++) {
        unsigned char ca = (unsigned char)*a, cb = (unsigned char)*b;
        if (ca != cb) return (int32_t)ca - (int32_t)cb;
        if (ca == 0)  return 0;
    }
}
```

Null / unresolvable handles resolve to `""` in the port (the alternative is
a fault; the original's behaviour is unknown — §7 Q5). All 22 shipped sites
pass non-zero literals, so this never fires on real content.

---

## 5. (d) Port plan

### 5.1 `engine/include/jungle/runtime.h`

New hook on `jg_runtime_ops` (next to `builtin`, ~line 124), so the scene can
own the resource-string namespace without the runtime knowing about
containers:

```c
    /* String resolution for the string cluster (builtin 57 today). Called
       with the raw handle word. Return true and set *out to a stable
       NUL-terminated string to take over resolution (used for the bit-15
       "resource string" namespace); return false to fall through to the
       runtime's own 128-byte slot pool. *out must stay valid for the
       duration of the builtin call. May be NULL. */
    bool (*string_get)(void *ctx, uint16_t handle, const char **out);
```

Runtime-side pool API (public so tests and a future loader can populate it):

```c
#define JG_STRING_SLOTS     32u    /* pool capacity; shipped content needs > 10 */
#define JG_STRING_SLOT_SIZE 128u   /* setchar bound is 0x7F -> 127 chars + NUL */

/* Pool slot i (0-based) is addressed by handle i+1 (bit 15 clear). Copies at
   most JG_STRING_SLOT_SIZE-1 chars plus NUL; truncates. */
void        jg_runtime_string_set(jg_runtime *rt, uint16_t index, const char *s);
const char *jg_runtime_string_get(const jg_runtime *rt, uint16_t index);

/* Full resolver: handle 0 -> NULL; ops.string_get first; else the pool; an
   out-of-range index or a NULL hook yields "". */
const char *jg_runtime_string_resolve(jg_runtime *rt, uint16_t handle);
```

### 5.2 `engine/src/script/runtime.c`

1. `struct jg_runtime`: add `char strings[JG_STRING_SLOTS][JG_STRING_SLOT_SIZE];`
   (zero-initialised by the existing `calloc` in `jg_runtime_create`).
2. Implement the three functions above next to the existing variable-store
   helpers; `jg_runtime_string_resolve` is the only place that knows the
   `handle == 0` / `-1` rules — mirror the decoded resolver exactly so the
   doc and the code cannot drift.
3. `builtin_cb()` (`runtime.c:1005`), immediately before `case 46`:

```c
    case 57: {                       /* strcmp(a,b) — USER.430 LSTRCMP */
        if (argc < 2) return 0;
        const char *a = jg_runtime_string_resolve(rt, (uint16_t)args[0]);
        const char *b = jg_runtime_string_resolve(rt, (uint16_t)args[1]);
        return jg_strcmp(a ? a : "", b ? b : "");
    }
```

Leave 58/99/100/116/117/118 as stubs (zero call sites) but add a `case 58`
comment pointing at this one, so the shared resolver is not duplicated later.

### 5.3 `engine/src/script/scene.c`

* `scene_string_get(void *ctx, uint16_t handle, const char **out)`:
  * `handle & 0x8000` → resource namespace: index `handle & 0x7FFF`. Fetch
    the payload through `jg_container_resource()`; accept it only if it
    contains a NUL inside `size` (or is short enough to copy); return a
    pointer into a scene-owned cache — **not** a temporary, since two
    resource handles can be compared in one call. A fixed
    `char res_str_cache[8][JG_STRING_SLOT_SIZE]` with round-robin reuse is
    enough (all shipped sites use at most one resource handle).
  * bit 15 clear → `return false` (runtime pool handles it).
  * Until §7 Q1 is answered, the resource branch must be **conservative**:
    if the payload is not text-like, return `true` with `""` rather than
    feeding a command stream's bytes to `strcmp` (documented divergence,
    §6 R2).
* Wire `ops.string_get = scene_string_get;` in `jg_scene_open()`
  (`scene.c:311-321`, next to `ops.builtin`).
* Populator (call from `jg_scene_open`, after `jg_scene_load_inits`):
  `jg_scene_load_strings(jg_scene *s, jg_error *e)` — declared in
  `scene.h`, documented as **conditional on §7 Q2**. Two candidate policies,
  selectable by a single `#define`/field so a future decode can flip it
  without touching builtin 57:
  * *default (shipped today):* populate nothing; every slot is `""`.
  * *names-table hypothesis:* copy the container's slot-4 strings into pool
    slots `0..n-1` (needs a new
    `bool jg_container_name(const jg_container *, size_t i, const char **s,
    size_t *len)` in `engine/include/jungle/container.h` +
    `src/res/container.c`; slot 4 is already parsed by
    `tools/parse7l.py:parse_names`, but the C container has no accessor).

### 5.4 Tests

`engine/tests/test_runtime.c` (register in `engine/CMakeLists.txt` — the file
already lists `test_runtime`; no CMake change needed for tests added to
existing executables):

* `test_builtin_strcmp` — no container, uses the new pool API and the
  **verbatim expression bytes from the shipped records** via the existing
  `buf_t`/`e_imm` helpers and `expr_eval()`:
  1. replay BUGD res0133 `+0x1d3`'s RPN
     (`01 39 00 01 08 00 01 09 00 0c 04 00 02 00 01 00 00 18 00`) with
     slot 7 = `"abc"`, slot 8 = `"abd"` → result **< 0** (the shipped
     "taken" arm).
  2. same bytes with slot 7 = slot 8 → result `== 0`.
  3. `"ab"` vs `"abc"` → `< 0` (prefix rule).
  4. `"abc"` vs `"ABC"` → `> 0` (case sensitivity: `0x61 > 0x41`).
  5. handle 0 vs slot 7 (`"abc"`) → `< 0`; both handle 0 → `== 0`.
  6. replay res0418 `+0x85`'s RPN
     (`01 39 00 01 0b 00 01 3e 80 0c 02 00 02 00 01 00 00 1b 00`) with slot
     10 = `"x"` and a `string_get` stub that answers `0x803E` with `"y"` →
     result `!= 0`; then with `"x"`/`"x"` → `== 0`.
  7. replay res0424 `+0x88`'s STMT
     (`04 ff 13 01 39 00 01 0b 00 01 3e 80 0c 02 00 02 00 08 00`) and check
     `jg_runtime_var_get(rt, 0x13FF)` carries the sign.
* `test_strcmp_pool_bounds` — `jg_runtime_string_set(rt, 200, "x")` is
  ignored (capacity), `jg_runtime_string_set(rt, 0, <130 chars>)` truncates
  to 127 + NUL, and `jg_runtime_string_resolve(rt, 0)` is NULL while
  `handle 1` is slot 0 (the 1-based rule).

`engine/tests/test_corpus.c` (already `SKIP_RETURN_CODE 77` when
`JUNGLE_DATA` is unset):

* `test_strcmp_sites` — walk the 22 sites listed in §2 (container, resource
  index, offset, operand words are a hard-coded table) and assert
  `builtin_usage`-equivalent parsing still finds exactly id 57 with argc 2
  and those operands. This is the regression gate if a container or the
  operand-stack model ever changes.
* Optional once §7 Q4 is answered: assert the actual compared strings.

### 5.5 Docs to update when the code lands

`findings/builtin_port_status.md` §"remaining" (move 57 out of the TODO
list, record the divergence), `TODO.md:409-413` (tick with the test names),
`PROJECT.md:390-399` (note 57 ported + the pool model). Not part of this
change — listed so the next session does not forget.

---

## 6. (e) Risks and divergences

* **R1 — pool contents unknown.** Default-port behaviour: every pool slot is
  `""`, so all 12 Group-A sites take the `else` arm (`strcmp == 0`, not
  `< 0`) and all 10 Group-B sites take the `else`/false arm
  (`strcmp == 0`). That is a *silent* behavioural divergence in the
  high-score paths of 6 minigames. It must be called out in the commit
  message and in `builtin_port_status.md`; do not "fix" it by inventing
  strings.
* **R2 — the resource-string branch has no confirmed backing store.**
  `0x803E` → container resource 62 is a type-14 stream in every minigame
  container, so a naive "resource index → payload as text" implementation
  would compare script opcodes. Conservative fallback (§5.3) is required.
* **R3 — result magnitude / sign extension unproven** (§7 Q6). Safe today
  (sign-only use), unsafe if future content compares with `> 1` or does
  arithmetic on the result.
* **R4 — null handling unproven** (§7 Q5). Port maps null to `""`.
* **R5 — case sensitivity is inferred from the import split**, not from a
  decompile of `1008:0e48`. Low risk (58 exists separately), but if someone
  later finds 57 forwarding to `LSTRCMPI`, Group A's ordering flips for
  mixed-case names.
* **R6 — pool persistence across scene switches** (§7 Q8). A per-scene pool
  reproduces all 22 shipped sites, but if the original keeps one pool for the
  whole session, a scene that saves a handle and a later scene that compares
  the same handle would diverge. No shipped site does this (all sites are
  intra-scene), so it is untestable from content.
* **R7 — slot count.** Shipped content addresses handles up to `15`
  (`file = 0x000F`) and `11`; capacity `JG_STRING_SLOTS = 32` covers it, and
  out-of-range indices must resolve to `""` rather than fault, because a
  future corpus could use larger handles.
* **R8 — the 24-byte entry table is not modelled.** Fine for `strcmp`
  (never read on the return path), but builtins 116/117/118 and a real
  populator will need it (§7 Q3).

---

## 7. Ghidra questions (do not guess these)

Q1. **`1008:e9c0` full body.** Exact bounds check and index math for both
    branches; is the bit-15 branch `index = handle & 0x7FFF` (0-based, no
    `-1`) as the wording suggests; which loader supplies the text
    (`RESLOADRESOURCE`? a string resource type? another table?) and is the
    result copied into the same 128-byte pool on first use? This decides
    what `0x803E` means (its container resource 62 is a type-14 stream).

Q2. **The populator of the 24-byte-entry table + 128-byte pool.** Which
    routine allocates it, which increments `[0x150C]`, and what it copies in
    (startup? scene load? the slot-4 name table? profile strings?). Also:
    where is `[0x10A0]:[0x10A2]` initialised.

Q3. **24-byte entry field layout** (offsets `0x00`..`0x17`), and whether the
    words at `base + 24*count + 0x12/0x14/0x16` are a trailer entry or the
    adjacent static DS globals (readings R-a/R-b in §3.2).

Q4. **Runtime dump of the compared strings.** Break after the pool is
    populated and read the six operands actually used by shipped content:
    pool slots 7, 8 (BUGD/HIPP/PINB/BURP/SHOT), 8, 9 (SCOR), 10 (all), and
    resource string `0x803E`. This is the single most valuable datum — it
    would let the port ship real strings and turn R1 into a fixed behaviour.

Q5. **Null handling in `1008:0e48`** (builtin 57's wrapper): does it test
    the resolved pointers before calling LSTRCMP, and what does it return
    when a handle resolves to null?

Q6. **Return-value width / sign extension.** Does `1008:0e48` return the raw
    LSTRCMP difference in `AX` (and does the `call.builtin` case at
    `1008:1bf2` widen it with `CWD` or clear `AH`)? I.e. is a
    `strcmp("abc","abd")` result `-1` or some other magnitude?

Q7. **Tag 0x3B/0x3C field encoding for `kind=1`.** Are `slot`, `key` and
    `file` string *handles* resolved through `e9c0` (my working model, §3.3),
    or uids of string variables, or far pointers? Records such as
    `3b 00 0b 00 3d 81 0f 00 00 01` (slot=11, key=`0x813D`, file=`0x000F`)
    mix both namespaces in one record, so one of the three words must be
    reinterpreted. This also tells us whether the string slots are per-scene
    or global (see Q8).

Q8. **Pool lifetime.** Is the table allocated once per process or per scene
    load, and are slots cleared between scenes?

---

## 8. Reproduction / evidence commands

```
python3 tools/builtin_usage.py /home/evan/Games/Jungle --sites 57
python3 tools/parse7l.py dis /home/evan/Games/Jungle/JUNGBUGD.BIN | grep -A3 -B3 '57 8 9'
python3 tools/parse7l.py dis /home/evan/Games/Jungle/JUNGSCOR.BIN | sed -n '/res0327/,/res0329/p'
```

Raw-record and slot-4 name dumps used above were produced with short
throwaway scripts over `tools/parse7l.py` (`parse_header`, `parse_index`,
`resource_bytes`, `dis_resource`, `parse_names`); they are 10-line
variations of `tools/builtin_usage.py:scan()`, so no new tool is needed.


---

## 9. Ghidra answers (resolved 2026-12-03, JUNGLE.EXE)

This closes Q1, Q2, Q3, Q5, Q6 and Q8.

### 9.1 The resolver is `1008:e9c2` (not `e9c0`)

`FUN_1008_e9c2(handle)` — 39 instructions, `RETF 2`:

```
if (handle == 0) return far(0);                       // DX:AX = 0
if (handle & 0x8000)
    return CALLF 1110:022c(handle & 0x7FFF, DS:0x0E12); // resource-library string
descriptor = [DS:0x10A2]:[DS:0x10A0] + 0x18 * DS:0x150C
idx        = (handle & 0x7FFF) - 1
if (descriptor->count@+0x12 <= idx) return far(0)
return far(descriptor->seg@+0x16 : descriptor->ofs@+0x14 + (idx << 7))
```

So bit-15 handles are resolved by the resource library (a *resource string*,
no `-1` adjustment), and ordinary handles are `0x8000-free` indices into the
**current** descriptor's 128-byte slots, 1-based.

### 9.2 The 24-byte descriptor array and its loader `FUN_1008_bb7e(file)`

`FUN_1008_bb7e(filename)` is the populator, called with a *resource file
name*:

1. Case-insensitive lookup of `filename` over `[0x14FC]` descriptors at
   `[0x10A2]:[0x10A0]`, stride `0x18`. Hit -> `[0x150C] = index`, activate.
2. Miss -> `WINREALLOC` the array to `([0x14FC]+1)*0x18`; new descriptor:
   - `+0x00` filename (LSTRCPY; 14 bytes fit before the next field),
   - `+0x0E/+0x10` far pointer to a `WINMALLOC(1, 0x2712)` **resource-uid
     table**,
   - `+0x12` u16 string count from `RESCOUNTSTRINGS(hInstance, DS:0x0E12,
     filename)`,
   - `+0x14/+0x16` far pointer to `WINMALLOC(1, count << 7)` = the
     **128-byte slot buffer**,
   - `RESENUMVARIABLES(hInstance, 1008:be9a)` fills the slots (callback),
   - `[0x14FC]++`, `[0x150C] = new index`.
3. Activation: copy the 14 filename bytes to `DS:0x5ABA`, copy the 0x2712-byte
   uid table to `DS:0x151E` (the runtime uid->handle table!) and call
   `S_052(ctx, 0x151E)`.

`[0x150C] = 0` and `[0x14FC]` untouched on scene reset (`FUN_1008_b82e`).

**Consequences for the port.** There is one descriptor **per resource file**,
created on first use and kept for the process lifetime — the pool is global,
not per scene, and is activated by filename. `FUN_1008_bb7e` is also the
routine that installs a resource file's uid table at `DS:0x151E`, i.e. the
same call that makes a container's resources resolvable. The engine can model
one string table per `jg_container`, populated at open from the container's
type-1?/string resources, with the same `0x8000 | (slot+1)` handle encoding;
`strcmp` only needs the current container's table.

### 9.3 Builtin 57 in `FUN_1008_0c52` (case 0x39) and 58 (case 0x3A)

```
pop -> FUN_e9c2 -> (ptr1 off, seg1)      // leftmost argument (args[0])
pop -> FUN_e9c2 -> (ptr2 off, seg2)
if (ptr2 == 0) return;                  // no result written
if (seg1 == 0 && ptr1 == 0) return;     // no result written
AX = LSTRCMP(seg1:ptr1, seg2:ptr2)      // case-sensitive, raw difference
MOV word ptr [BX+0x70C], AX             // 16-bit store into the freed slot
```

Verified at `1008:1ac1` (bytes `89 87 0c 07` = `MOV word ptr [BX+0x70C],AX`).
So: **null on either side returns without writing a result** (the freed slot
keeps whatever it held — a real divergence to document), the return is the
**raw signed 16-bit `LSTRCMP` difference** (not normalised to +/-1, no CWD
widening), and 58 is the same with `LSTRCMPI`.

### 9.4 Still open

- Q4 (runtime dump of the six compared strings) — needs the original running;
  the string resources are enumerable from the containers, but which slots the
  compared handles map to depends on `RESENUMVARIABLES` ordering.
- Q7 (tag 0x3B/0x3C kind=1 field namespace): `FUN_1008_aa68` is the next read.
