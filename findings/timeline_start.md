# What starts the menu animation timeline (res551) — 2026-12-04
Read-only. Scratch: `/tmp/scan_calls.py`, `/tmp/calls.json`.
## 0. Method
`call.extern` = RPN `01 <fn>` (push imm fn) + arg pushes + `0D <frame> <argc>`; the
fn is the stack slot **below** the argc args, so a text match on `01 xx xx … 0D`
mis-attributes multi-arg sites. I simulated the RPN stack over every expression
record (tags 0x4C/0x4D/0x4F/0x59) of all **3,323** type-14 resources in all 13
containers; it reproduces the parent's 8 res551 sites exactly, all `argc=1`:
res543+0x22 (1005), res543+0x36 (583), res546+0x14 (1450), res568+0x27 (1525),
res568+0x3f (1510), res570+0x0d (582), res1003+0x00 (1006), res1454+0x14 (1456).
## 1. Call graph (container-local handles; uid = handle + 0x8ACF)
```
res0 (scene entry, 329 B)
  +0x012b callscript 62 argc0        (sprite table)
  +0x0138 callscript 55 argc0        (init: 11,53,13(60,10000),17(131),45(47),129,
                                      2265,1557,1743,1900,2429,533)
  +0x0127 tag 0x1D uid 0x8ADF -> res16      (focus script, already known)
  +0x0145 tag 0x15 uid 0x8AD0 = h1 = res1   *** ROOT EDGE ***
res1 (205 B: 16x tag 0x0C global hotkey binds, then one call)
  +0x00c0 callscript 57 argc0
res57 (38 B)
  +0x0000 tag 0x0C VK 0x1B (ESC) -> uid 0x8AEC (res29)
  +0x000c callscript 131 argc0       (audio)
  +0x0019 callscript 543 argc0
res543 (174 B)
  +0x0000 tag 0x0C VK 0x1B (ESC) -> uid 0x8D09 (res570)
  +0x000c IF !v0022 { IF !v0026 -> +0x0022 callscript 551 argc1 arg 1005
                                else +0x0036 callscript 551 argc1 arg 583 }
res551 (88 B)  <- parent's target
  +0x000e v0024 = v13fe ; +0x001a IF v0023==0 -> +0x0028 callscript 556 argc1
res556 -> tag 0x05 on uid 0x8D12 (res579) + callfn 91 579 21 559 v13fe
res559 (1472 B) -> 32 further callscript 556(argc1) sites: the frame table
```
Other five res551 callers (`argc=1`) with their entry edges:
```
res546 +0x0014  <- NO CALLER ANYWHERE (see 4)
res568 +0x0027,+0x003f <- NO CALLER ANYWHERE
res570 +0x000d  <- res543 +0x0000 tag 0x0C (ESC); AND res533 +0x007e tag 0x04
                   (stores uid 0x8D09 into object res117 payload+0)
res1003 +0x0000 <- NO CALLER ANYWHERE
res1454 +0x0014 <- res1451 +0x001f tag 0x04 (uid_a 0x90A6=res1495 <- uid_b 0x907D)
```
res533 (called from res55+0x009b, i.e. from res0) binds object->step-script for
nine objects, +0x0000..+0x007e and +0x0128: 126<-571, 104<-572, 120<-573, 108<-574,
123<-575, 114<-566, 111<-567, 117<-570, 579<-548. So the eight res551 sites are
step scripts of individual animated objects, not eight boot paths.
## 2. Which root mechanisms reach the targets
**(d) YES — that is the root:** `res0+0x0145 tag 0x15 -> res1 -> res57+0x0019 ->
res543+0x0022 -> res551(1005)`, at scene load, before any input. Structural proof:
all 13 containers have a byte-identical 329-byte res0 whose last record is
`15 00 d0 8a`, and a byte-identical 205-byte res1 whose last record is a
`callscript` to one screen script: JUNGMAIN 57, JUNGBURP 637, JUNGBUGD 989,
JUNGSHOT 607, JUNGPINB 594, JUNGHIPP 7017, JUNGOPTS 103, JUNGCRED 46, JUNGPRTY 62,
JUNGSCOR/INT1/INT2 55, JUNGLE 48. So tag 0x15 = `{0x15, u16 uid}` = execute script.

**(a) tag 0x13 timer — NO.** JUNGMAIN has exactly two: `res0012 +0x004b
13 00 00 00 dd 8a 08 00 00 00 01 00` (timer0 -> h14) and `res0142 +0x0029
13 00 01 00 5e 8b fe 13 00 00 01 00` (timer1 -> h143). Layout `{0x13, u16 idx,
u16 uid, u32 delay, u16 flags}`; res142's 0x000013FE is the *variable* uid written
one record earlier by `&v13fe 46 5000 15000`, which is why a literal 5118 ms
reading also parses. Corpus-wide, none of the 90 timer records targets
57/543/546/568/570/1003/1454.

**(b) tag 0x1E post — NO.** 17 in JUNGMAIN, `{0x1E, u16 uid, 0,0, 0,0}`. Targets:
h133 x4 (res135/141/149/155), h547 (res547+0x1b), h31 & h30 (res569+0x0a,+0x16),
h1560, h1746 x4, h2431, plus non-uid words 0x0007 (res16+0x17), 0x0021 x2
(res558+0x46,res559+0x24), 0x13FF (res576+0x1b). None is a target.

**(c) tag 0x4E scene-link — NO.** Only `res0032 +0x000c` (154 B): `4e 00 00 00
7c 00 9a 00 05 00 02 fe 13 00` then `12 00 "jungburp.bin\0" 00 01 00 25 00 7a 00
"jungbugd.bin" … "junghipp/jungpinb/jungshot.bin"` + a 5-entry 0x71 table (values
1..5 -> branch distances). Filenames and counts only; no script uid.

**(e) tag 0x14 — audio, not a timer-group enable.** See 3.
## 3. Tag 0x14's payload
6 bytes `{0x14, u16, u16}` (`RECORD_SIZES[0x14]=6`; `stream_tag_sizes.csv` says 4 —
stale, res143 walks 6+18+8=32 B at 100 %). Handler `0xb5ee`, labelled audio /
`A_037`. Corpus-wide the first word is a tiny enumeration (0,2,3,4,6,7,8,9,10,11,
15,19), the second 0/1 (one `00 00 01 00` = (0,1)) — never a uid. JUNGMAIN:
`res0011 +0x0000 14 00 00 00 00 00` = (0,0); `res143 +0x0000` and `res144 +0x000a
14 00 01 00 00 00` = (1,0). Correlation is exact and 1:1 with the timer table:
res143 *is* the timer-1 callback (armed by res142) and res11 is reached from res14
*the* timer-0 callback (res14+0x16). Best reading: **u16 music/sequence index +
u16 flag** — the two timers rotate the idle music. (Correction to the brief:
res551 starts with a 14-byte `11 00 …`, not 0x14; res144's 0x14 is its 3rd record.)
## 4. Dead ends and ranked conclusion
res546/res568/res1003 have **no** callscript caller and no 0x04/0x13/0x1E/0x15
reference in JUNGMAIN beyond data tables: res546 <- only `res0545` (type 9)
`01 00 f1 8c 00 01 4e 90` (+0x0002/+0x000e/+0x001c); res568 <- only `res0566
+0x0002` / `res0567 +0x0002` (`01 00 07 8d 00 01 d0 8a`, the tag-0x01 bindings
res533 gives objects 114/111); res1003 <- only `res1005` (type 13) kind-0x14 uid
list `14 00 0a 00 01 00 ba 8e 00 00` at +0x0718. They are bound as object
payloads/step scripts, reached only *through* the host-callback machinery of
`animation_timeline.md` §2, never at boot.

Ranked:
1. **Most likely, and needs no new engine feature:** res551 is first entered from
   the scene entry script — `res0+0x0145 tag 0x15 -> res1 -> res57+0x0019 ->
   res543+0x0022 -> res551(1005)`. Settled by `parse7l.py dis` of res 0/1/57/543
   plus the 13-container res0/res1 template (all done). Only open link: tag 0x15's
   handler body `0xb602`/`A_039`.
2. res570 and res1454 are step scripts of objects 117 and 1455/1495, wired by
   res533+0x007e / res1451+0x001f; they fire when those objects run, not at boot.
3. res546/res568/res1003 are unreferenced by execution in the shipped menu.
4. Idle re-triggering after the first step is not script-driven: res559 drives the
   cycle with its 32 internal `callscript 556` sites.

Missing decisive evidence (one Ghidra question, parent's lock): decompile JUNGLE.EXE
tag handler `0xb602` / JUNGA01 `A_039` to confirm tag 0x15 = execute-script, and
`0xb5ee` / `A_037` to fix tag 0x14's two words.
## 5. Re-run
```
cd /home/evan/Games/Jungle && python3 /tmp/scan_calls.py    # -> /tmp/calls.json
python3 -c "import json;d=json.load(open('/tmp/calls.json'));[print(f,'res%04d'%e['res'],'+%#06x'%e['rec_off'],e['fn'],e['argc']) for f,es in d.items() for e in es if e['kind']=='script' and e['fn'] in (551,543,57,546,568,570,1003,1454)]"
cd jungle-games-decomp && for r in 0 1 57 543 551 556 559 533 1451 1005; do
  python3 tools/parse7l.py dis ../JUNGMAIN.BIN --res $r; done
```
Edge kinds: 0x15 run-script (4 B), 0x1E post (8 B, uid@+2), 0x13 timer (12 B),
0x04 store-script-into-object (18 B, uid_a@+2, uid_b@+4), 0x0C event bind (12 B),
type-13 kinds 0x01/0x02/0x14 uid tables, type-15 uid lists.
