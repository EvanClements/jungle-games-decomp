#!/usr/bin/env python3
"""Census of engine-builtin call sites across 7L containers.

The RPN `callfn` token (0x0C) does **not** carry the builtin id: the id is a
value pushed onto the operand stack just below the arguments, so the
disassembler can only print `callfn(argc=N)`. This tool walks every type-14
command stream, evaluates each expression's operand stack just far enough to
recover constant values, and reports which builtin each call site invokes.

That is how the numbers in `findings/builtin_port_status.md` (2026-12-03)
were produced: 1411 call sites across the 13 shipped containers, 35 distinct
ids, 0 unresolved. A non-zero "unknown" count means the stack model has
drifted from the VM at `JUNGLE.EXE` 1008:1bf2 -- fix that before trusting
the census.

Usage:
    python3 tools/builtin_usage.py DIR_OR_BIN [DIR_OR_BIN ...]
    python3 tools/builtin_usage.py game/ --sites 123   # list call sites
    python3 tools/builtin_usage.py game/ --sites 121 --sites 122
"""
import argparse
import struct
import sys
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import parse7l as P

# Opcode arities, mirroring engine/src/script/expr.c (which mirrors 1008:1bf2).
BIN_OPS = set(range(0x11, 0x21))          # + - * / % cmp && || & | ^
UN_OPS = {0x0E, 0x0F, 0x10}               # neg, !, ~
INCDEC = {0x21, 0x22, 0x23, 0x24}
EXPR_TAGS = {0x4C: 4, 0x59: 4, 0x4D: 6, 0x4F: 6}   # tag -> expression offset


class Unknown(Exception):
    pass


def eval_expr(b, sites):
    """Walk one expression, tracking (value, text) pairs on a stack.

    `sites` collects (fn or None, argc, [arg texts]) for every builtin call.
    Constant values let us resolve the fn id; anything else stays None.
    """
    st = []
    i = 0

    def pop():
        return st.pop() if st else (None, "<underflow>")

    while i < len(b):
        t = b[i]
        if t == 0x00:                                   # end of expression
            break
        if t == 0x01:                                   # push imm (sign-ext)
            v = struct.unpack_from("<H", b, i + 1)[0]
            st.append((v - 0x10000 if v & 0x8000 else v, str(v)))
            i += 3
        elif t == 0x02:                                 # push var
            u = struct.unpack_from("<H", b, i + 1)[0]
            st.append((None, f"v{u:04x}"))
            i += 3
        elif t == 0x04:                                 # push addr
            u = struct.unpack_from("<H", b, i + 1)[0]
            st.append((u, f"&v{u:04x}"))
            i += 3
        elif t == 0x03:                                 # array read
            idx, base = pop(), pop()
            st.append((None, f"*({base[1]} + {idx[1]}*2)"))
            i += 1
        elif t == 0x06:                                 # index -> address
            idx, base = pop(), pop()
            st.append((None, f"&({base[1]} + {idx[1]}*2)"))
            i += 1
        elif t == 0x05:                                 # deref
            a = pop()
            st.append((None, f"*({a[1]})"))
            i += 1
        elif t == 0x27:                                 # dup.deref
            a = st[-1] if st else (None, "<underflow>")
            st.append((None, f"*({a[1]})"))
            i += 1
        elif t == 0x08:                                 # store
            val, dst = pop(), pop()
            st.append((val[0], f"({dst[1]} = {val[1]})"))
            i += 1
        elif t in INCDEC:
            a = pop()
            st.append((None, f"(inc/dec {a[1]})"))
            i += 1
        elif t in UN_OPS:
            a = pop()
            st.append((None, f"(unop {a[1]})"))
            i += 1
        elif t in BIN_OPS:
            rhs, lhs = pop(), pop()
            st.append((None, f"({lhs[1]} op {rhs[1]})"))
            i += 1
        elif t in (0x25, 0x26):                         # short-circuit skip
            # The skip distance depends on a runtime value, so both arms are
            # parsed (no skip). Counts are therefore an upper bound: an id that
            # shows zero here really is never called.
            pop()
            i += 3
        elif t == 0x0C:                                 # call.builtin
            _, argc = struct.unpack_from("<HH", b, i + 1)
            i += 5
            args = [pop() for _ in range(argc)][::-1]
            fn = pop()
            sites.append((fn[0], argc, [a[1] for a in args]))
            st.append((None, f"call({fn[1]})"))
        elif t == 0x0D:                                 # call.script
            _, argc = struct.unpack_from("<HH", b, i + 1)
            i += 5
            args = [pop() for _ in range(argc)][::-1]
            fn = pop()
            st.append((None, f"script({fn[1]})"))
        else:
            i += 1                                      # nops / unknown


def containers(paths):
    for p in paths:
        path = Path(p)
        if path.is_dir():
            for f in sorted(path.glob("*.BIN")):
                yield f
        else:
            yield path


def scan(paths):
    """Yield (container, res_index, offset, tag, fn, argc, args) per call site."""
    for path in containers(paths):
        d = path.read_bytes()
        _, slots = P.parse_header(d)
        for ri, (rtype, _off, _size) in enumerate(P.parse_index(d, slots)):
            if rtype != 14:
                continue
            res = P.resource_bytes(d, slots, (rtype, _off, _size))
            records, _data, _bad, _gaps = P.dis_resource(res)
            for off, (tag, size, _succ) in sorted(records.items()):
                exp_at = EXPR_TAGS.get(tag)
                if exp_at is None:
                    continue
                sites = []
                eval_expr(res[off + exp_at:off + size], sites)
                for fn, argc, args in sites:
                    yield path, ri, off, tag, fn, argc, args


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("paths", nargs="+", help="container .BIN files or a directory")
    ap.add_argument("--sites", type=int, action="append", default=[],
                    metavar="ID", help="list call sites for this builtin id")
    args = ap.parse_args(argv)

    counts = Counter()
    unknown = 0
    shown = 0
    for path, ri, off, _tag, fn, argc, cargs in scan(args.paths):
        if fn is None:
            unknown += 1
            continue
        counts[fn] += 1
        if fn in args.sites:
            print(f"{path.name} res{ri:04d} +{off:#06x} argc={argc} {cargs}")
            shown += 1

    if args.sites:
        print(f"{shown} matching call sites "
              f"({sorted(args.sites)})", file=sys.stderr)
        return 0 if unknown == 0 else 1

    print(f"total call sites: {sum(counts.values())}"
          f"  distinct ids: {len(counts)}  unknown: {unknown}")
    for fn, c in sorted(counts.items(), key=lambda kv: (-kv[1], kv[0])):
        print(f"builtin {fn:3d}: {c}")
    missing = [i for i in range(27, 141) if i not in counts]
    print("never called: " + " ".join(str(i) for i in missing))
    return 0 if unknown == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
