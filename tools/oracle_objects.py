#!/usr/bin/env python3
"""Read the live Sprite-library object table from a running oracle instance.

Why this exists: `findings/oracle.md` has the capture/diff recipe, but some
questions ("does this object exist yet?", "how many objects is the scene
holding?") are about the guest's *running state*, not a frame. The engine's
per-frame loop is `S_001(ctx)` (JUNGS01 1000:0024), and `ctx` is a 64 KB
segment whose header is documented in `findings/sprite_object_struct.md`:

    ctx+0x000  u16  list cursor (offset; S_001 adds 2 per object per frame)
    ctx+0x002  u16  list end   (offset; == base + 2*count)
    ctx+0x004  u16  list base  (offset; the list holds u16 object offsets)
    ctx+0x1FE  u16  reset cursor (S_001 restores it after the walk)
    ctx+0x462  u8[256*4]  the palette S_005 wrote (pixel value v -> entry v,
                          i.e. container index v-10)
    ctx+0x87C  u16  object count
    ctx+0x882  u16  frame counter

**Find the context with the palette.** JUNGS01 is a Win16 DLL, so `ctx` has no
selector base that the API can report (the REST memory route treats a selector
as a real-mode paragraph). The context is reachable anyway: it lives in the
first 1 MB (`~0x6C1CA` on the 2026-12-08 instance), so the **Lua sandbox**
(`/script/load` + `/script/start`, `dosbox.mem_read(segment, offset, len)`,
16-bit segments) can read it, and the active container palette at ctx+0x462 is
a unique 16-byte signature. Pass the scene's container; the tool scans
0..1 MB in 64 KB chunks.

Do **not** use the REST linear memory route on a running game: a single read
that has to wait (64 KB at the animated menu wedged it in this session) never
completes and blocks every later emulation-thread request until the next cold
boot. The Lua route runs on the emulation thread and is reliable.

Usage:

  tools/oracle_objects.py --container JUNGBUGD.BIN
  tools/oracle_objects.py --container JUNGBUGD.BIN --fields
  tools/oracle_objects.py --container JUNGBUGD.BIN --watch 120 --seconds 30
  tools/oracle_objects.py --container JUNGMAIN.BIN --json /tmp/objects.json

`--watch` prints the count and (with --fields) each object line only when the
snapshot changes, which is how the Bug Drop card question was settled: the
count is 51 at the menu, 22 for the whole pre-roll and 28 after the reveal
(+6 = the card assembly; findings/bugdrop_intro_timeline.md section 11).

Caveat: the u16 list entries are documented as object offsets and the count is
solid (51 at the menu matches the engine's 51, entries 116 bytes apart, group
sort visible), but in some states the array holds repeated offsets and zero
holes (28 slots as 13 x 0x1ECC, 3 x 0x159C, 12 x 0 on the card page) and the
field offsets do not reproduce a sprite object (+0/+2 read 0, +4 reads
0x0101). The list can therefore be stale in a transitional state: trust the
count (which S_001/S_072 also use) and the offsets, treat `--fields` as
exploratory, and prefer sampling while the scene is running.

Environment: ORACLE_PORT (default 8387), ORACLE_DIR (default
~/.cache/jungle-oracle) for the API token.
"""
import argparse
import json
import os
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import parse7l  # noqa: E402

CTX_OFF = 0x4A   # ctx's offset inside JUNGS01's DGROUP (build constant)

SCAN = r'''
hits = {}
local pat = __PAT__
for k = 0, 15 do
  local seg = k * 0x1000
  local d = dosbox.mem_read(seg, 0, 0x10000)
  local pos = 0
  while true do
    local s = string.find(d, pat, pos)
    if not s then break end
    hits[#hits + 1] = tostring(seg * 16 + (s - 1))
    pos = s + 1
  end
end
dosbox.output["hits"] = table.concat(hits, ",")
'''

HEADER = r'''
local function u16(d, p) return d:byte(p+1) + d:byte(p+2)*256 end
local ctx = __CTX__
local off = __CTX_OFF__          -- ctx's offset inside JUNGS01's DGROUP
local d = dosbox.mem_read(math.floor(ctx/16), ctx % 16, 0x900)
if not d then dosbox.output["err"] = "read failed" return end
dosbox.output["cursor"] = tostring(u16(d, 0x000))
dosbox.output["end"] = tostring(u16(d, 0x002))
dosbox.output["base"] = tostring(u16(d, 0x004))
dosbox.output["count"] = tostring(u16(d, 0x87c))
dosbox.output["frame"] = tostring(u16(d, 0x882))
local n = u16(d, 0x87c)
local base = u16(d, 0x004)
-- The list fields and every entry are DGROUP offsets (S_001 walks them with
-- DS = the DGROUP), so the array lives at DGROUP:base, which is `base - off`
-- bytes into a window that starts at ctx. Getting this wrong reads 0x4A bytes
-- high and shows the "13 x 0x1ECC, 12 x 0" pattern this tool used to caveat.
local wi = base - off
if wi >= 0 and wi + 2*n <= 0x900 and n > 0 and n < 512 then
  local t = {}
  for i = 0, n-1 do t[#t+1] = tostring(u16(d, wi + 2*i)) end
  dosbox.output["list"] = table.concat(t, ",")
end
'''

FIELDS = r'''
local function u16(d, p) return d:byte(p+1) + d:byte(p+2)*256 end
local function s16(d, p)
  local v = u16(d, p); if v >= 32768 then v = v - 65536 end return v
end
local ctx = __CTX__
local off = __OFF__
-- `off` is a DGROUP offset (the list entries are DS-relative), so the object's
-- address is DGROUP_base + off = ctx - <ctx's own DGROUP offset> + off.
local a = ctx - __CTX_OFF__ + off
local b = dosbox.mem_read(math.floor(a/16), a % 16, 0x60)
if not b then dosbox.output["err"] = "read failed" return end
local rec = u16(b, 0x34)
local kind = 0
if rec > 0 and rec < 0xff00 then
  local rb = dosbox.mem_read(math.floor((ctx+rec)/16), (ctx+rec) % 16, 2)
  kind = u16(rb, 0)
end
dosbox.output["f"] = table.concat({
  tostring(s16(b,0)), tostring(s16(b,2)), tostring(s16(b,4)),
  tostring(s16(b,6)), tostring(s16(b,8)), tostring(s16(b,10)),
  tostring(kind), tostring(u16(b,0x38)), tostring(u16(b,0x40)),
  tostring(u16(b,0x46)), tostring(b:byte(0x4e+1)),
  tostring(b:byte(0x5b+1)), tostring(b:byte(0x5c+1))}, " ")
'''


class Oracle:
    def __init__(self, port, token_file):
        self.base = f"http://127.0.0.1:{port}/api/v1"
        self.token = Path(token_file).read_text().strip()

    def _req(self, path, text=None, body=None, method="GET", tries=8):
        for k in range(tries):
            try:
                return self._once(path, text, body, method)
            except urllib.error.HTTPError as e:
                if e.code == 429 and k + 1 < tries:
                    time.sleep(0.4 * (k + 1))
                    continue
                raise
        raise RuntimeError("unreachable")

    def _once(self, path, text, body, method):
        hdr = {"Authorization": "Bearer " + self.token,
               "X-Client": "oracle-objects", "Accept": "application/json"}
        data = None
        if text is not None:
            hdr["Content-Type"] = "text/plain"
            data = text.encode()
        elif body is not None:
            hdr["Content-Type"] = "application/json"
            data = json.dumps(body).encode()
        req = urllib.request.Request(self.base + path, data=data,
                                     headers=hdr, method=method)
        with urllib.request.urlopen(req, timeout=20) as f:
            return f.read()

    def lua(self, src, wait=60.0):
        self._req("/script/load", text=src, method="POST")
        self._req("/script/start", body={}, method="POST")
        t0 = time.time()
        while time.time() - t0 < wait:
            st = json.loads(self._req("/script/status"))
            if st.get("state") in ("completed", "error", "stopped"):
                return st.get("output", {})
            time.sleep(0.2)
        return json.loads(self._req("/script/status")).get("output", {})


def lua_pattern(container, first=0, entries=4):
    d = Path(container).read_bytes()
    _, slots = parse7l.parse_header(d)
    pal = parse7l.parse_palette(d, slots)
    if len(pal) < first + entries:
        raise SystemExit(f"{container}: palette too short")
    out = '"'
    for i in range(first, first + entries):
        r, g, b = pal[i]
        out += "\\%d\\%d\\%d." % (r, g, b)      # 3 fixed bytes + any flag byte
    return out + '"'


def find_ctx(oc, container, ctx_off=CTX_OFF):
    pat = lua_pattern(container)
    out = oc.lua(SCAN.replace("__PAT__", pat))
    hits = [int(x) for x in out.get("hits", "").split(",") if x]
    good = []
    for hit in hits:
        # The palette table is indexed by pixel value v = container index + 10.
        ctx = hit - 0x462 - 4 * 10
        if ctx < 0:
            continue
        h = oc.lua(HEADER.replace("__CTX__", str(ctx))
                    .replace("__CTX_OFF__", str(ctx_off)))
        try:
            n = int(h["count"])
            base = int(h["base"])
            end = int(h["end"])
        except (KeyError, ValueError):
            continue
        if 1 <= n <= 400 and 0 < base < 0xFF00 and abs(end - (base + 2 * n)) <= 4:
            good.append((ctx, n))
    return good, hits


def snapshot(oc, ctx, want_fields, ctx_off=CTX_OFF):
    h = oc.lua(HEADER.replace("__CTX__", str(ctx))
                .replace("__CTX_OFF__", str(ctx_off)))
    try:
        n = int(h["count"])
    except (KeyError, ValueError):
        return None
    rec = {"ctx": ctx, "count": n, "frame": int(h.get("frame", "0")),
           "cursor": int(h.get("cursor", "0")),
           "base": int(h.get("base", "0")),
           "end": int(h.get("end", "0"))}
    offs = [int(x) for x in h.get("list", "").split(",") if x]
    rec["offsets"] = offs
    if want_fields:
        rows = []
        for off in offs:
            f = oc.lua(FIELDS.replace("__CTX__", str(ctx))
                        .replace("__CTX_OFF__", str(ctx_off))
                        .replace("__OFF__", str(off)))
            vals = f.get("f", "").split()
            rows.append([off] + [int(v) for v in vals])
        rec["objects"] = rows
    return rec


def main():
    ap = argparse.ArgumentParser(
        description=__doc__.split("\n\n")[0],
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--container", required=True,
                    help="the .BIN whose palette is on screen now "
                         "(the scene's container)")
    ap.add_argument("--port", type=int,
                    default=int(os.environ.get("ORACLE_PORT", "8387")))
    ap.add_argument("--oracle-dir",
                    default=os.environ.get("ORACLE_DIR",
                                           str(Path.home() / ".cache/jungle-oracle")))
    ap.add_argument("--ctx", type=lambda s, int=int: int(s, 0),
                    help="skip the palette scan and use this context address")
    ap.add_argument("--fields", action="store_true",
                    help="also read each entry's words (exploratory; see the"
                         " caveat in the module docstring)")
    ap.add_argument("--watch", type=int, default=0,
                    help="poll every N ms and print only changes")
    ap.add_argument("--seconds", type=float, default=0,
                    help="stop --watch after this many seconds")
    ap.add_argument("--json", help="write the snapshot(s) here")
    args = ap.parse_args()

    token = Path(args.oracle_dir) / "api_token"
    if not token.is_file():
        raise SystemExit(f"no API token at {token}")
    oc = Oracle(args.port, token)

    if args.ctx:
        ctx, n = args.ctx, None
        print(f"context {ctx:#08x} (given)")
    else:
        good, hits = find_ctx(oc, args.container)
        if not good:
            raise SystemExit("context not found; palette hits "
                             f"{[hex(h) for h in hits]}")
        ctx, n = good[0]
        print(f"context {ctx:#08x} (palette {args.container}, "
              f"hits {[hex(h) for h in hits]})")

    recs = []
    snap = snapshot(oc, ctx, args.fields)
    if snap is None:
        raise SystemExit("context read failed")

    def show(s):
        print(f"objects={s['count']} cursor={s['cursor']} base={s['base']}"
              f" end={s['end']} frame={s['frame']}")
        if args.fields:
            print(f"  {'off':>6} {'x':>6} {'y':>6} {'l':>6} {'t':>6} {'r':>6}"
                  f" {'b':>6} {'kind':>4} {'grp':>5} {'nf':>3} {'fr':>3}"
                  f" {'st':>3} {'en':>2} {'hid':>3}")
            for f in s.get("objects", []):
                print("  " + " ".join(f'{v:>6}' for v in f))

    show(snap)
    recs.append(snap)

    if args.watch:
        t0 = time.time()
        last = snap["count"], snap.get("objects")
        while True:
            time.sleep(args.watch / 1000.0)
            s = snapshot(oc, ctx, args.fields)
            if s is None:
                print(f"  t+{time.time()-t0:6.2f}s read failed")
                break
            key = (s["count"], s.get("objects"))
            if key != last:
                print(f"  t+{time.time()-t0:6.2f}s count={s['count']}")
                if args.fields and s["count"] != last[0]:
                    show(s)
                last = key
                recs.append(dict(s, t=round(time.time() - t0, 2)))
            if args.seconds and time.time() - t0 >= args.seconds:
                break

    if args.json:
        Path(args.json).write_text(json.dumps(recs, indent=1))
        print(f"wrote {args.json}")


if __name__ == "__main__":
    sys.exit(main())
