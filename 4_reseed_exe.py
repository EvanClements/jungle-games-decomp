#!/usr/bin/env python3
"""
4_reseed_exe.py — Recover functions that rizin's `aaa` merged into mega-blob
regions on 16-bit NE binaries (notably JUNGLE.EXE).

Rizin's whole-binary auto-analysis produces a few huge bogus "functions"
(60 KB+, ~25 basic blocks) that swallow most of the engine code, and seeding
`af` before `aaa` does not split them. What DOES work is the same trick
2_seed_and_decompile.py uses for decompilation: a fresh rizin instance per
address with function-local analysis only (`af @ addr`, no `aaa`).

This script runs a worklist over that primitive:

  1. Start from explicit seed addresses (defaults: the jump_table_787c case
     targets recorded in the DB, if present, for JUNGLE.EXE).
  2. For each address: `af` + `afij` (boundaries) + `pdfj` (ops, to harvest
     call targets) + `pdg` (pseudocode).
  3. Push newly-seen near/far call targets onto the worklist.
  4. Upsert everything into `functions` (source = 'reseed') / `pseudocode`.

Known limitation: rz-ghidra segfaults on the dispatcher head at 0x787c
(the `jmp word cs:[bx+imm]` switch); crashes are caught and recorded as
status='failed' rows, and the worklist continues.

Usage:
    python3 4_reseed_exe.py JUNGLE/JUNGLE.EXE --db ne_analysis.duckdb
    python3 4_reseed_exe.py JUNGLE/JUNGLE.EXE --seeds 0x787c 0x8b26 --max-funcs 50
"""

import argparse
import json
import subprocess
import sys
from pathlib import Path

from schema import connect


def rz(binary: Path, script: str, timeout: int = 60) -> tuple[int, str, str]:
    """One fresh rizin invocation; returns (returncode, stdout, stderr).
    Negative returncode = killed by signal (rz-ghidra segfaults happen)."""
    try:
        r = subprocess.run(
            ["rizin", "-q", "-c", script, str(binary)],
            capture_output=True, text=True, timeout=timeout,
        )
        return r.returncode, r.stdout, r.stderr
    except subprocess.TimeoutExpired:
        return -99, "", f"timeout after {timeout}s"


def analyze_one(binary: Path, addr: int, bits: int, max_size: int):
    """Function-local analysis at addr. Returns dict with keys
    ok, size, nbbs, call_targets, pseudo_status, pseudo_text."""
    base = f"e asm.arch=x86; e asm.bits={bits}; af @ 0x{addr:x}; "

    rc, out, err = rz(binary, base + f"afij @ 0x{addr:x}")
    size = nbbs = None
    if rc == 0 and out.strip():
        try:
            info = json.loads(out)[0]
            size, nbbs = info.get("size"), info.get("nbbs")
        except (json.JSONDecodeError, IndexError):
            pass

    # A "function" spanning more than max_size bytes is another swallow-blob;
    # keep its row (so we know) but don't harvest calls or decompile it.
    if size is not None and size > max_size:
        return {"ok": False, "size": size, "nbbs": nbbs, "call_targets": [],
                "pseudo_status": "failed",
                "pseudo_text": f"skipped: span {size} bytes > --max-size, "
                               f"likely mis-bounded (16-bit NE analysis limit)"}

    call_targets = []
    rc, out, err = rz(binary, base + f"pdfj @ 0x{addr:x}")
    if rc == 0 and out.strip():
        try:
            for op in json.loads(out).get("ops", []):
                if op.get("type") in ("call", "lcall", "ucall", "rcall") and op.get("jump"):
                    call_targets.append(op["jump"])
        except json.JSONDecodeError:
            pass

    rc, out, err = rz(binary, base + f"pdg @ 0x{addr:x}", timeout=90)
    if rc == 0 and out.strip():
        status, text = "ok", out
    else:
        reason = err.strip() or "empty output"
        if rc < 0:
            reason = f"rizin died (signal {-rc}): {reason}" if rc != -99 else reason
        status, text = "failed", reason

    return {"ok": status == "ok", "size": size, "nbbs": nbbs,
            "call_targets": call_targets, "pseudo_status": status,
            "pseudo_text": text}


def default_seeds(con, file_id: int) -> list[int]:
    seeds = []
    try:
        rows = con.execute("SELECT target_address FROM jump_table_787c").fetchall()
        seeds += [int(r[0], 16) for r in rows]
        seeds += [0x787C, 0x784A]  # dispatcher head + range-lookup helper
    except Exception:
        pass
    return seeds


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("binary", type=Path)
    ap.add_argument("--db", default="ne_analysis.duckdb")
    ap.add_argument("--bits", type=int, default=16)
    ap.add_argument("--seeds", nargs="*", type=lambda s: int(s, 0), default=None)
    ap.add_argument("--max-funcs", type=int, default=200,
                    help="Stop after analyzing this many new addresses")
    ap.add_argument("--max-size", type=int, default=16384,
                    help="Treat functions spanning more than this as mis-bounded blobs")
    ap.add_argument("--redo", action="store_true",
                    help="Re-analyze addresses that already have pseudocode")
    args = ap.parse_args()

    con = connect(args.db)
    row = con.execute(
        "SELECT file_id FROM files WHERE path = ? ORDER BY parsed_at DESC LIMIT 1",
        [str(args.binary)],
    ).fetchone()
    if not row:
        print(f"ERROR: {args.binary} not in `files` — run 1_parse_to_db.py first",
              file=sys.stderr)
        sys.exit(1)
    file_id = row[0]

    seeds = args.seeds if args.seeds else default_seeds(con, file_id)
    if not seeds:
        print("ERROR: no seeds (no --seeds given and no jump_table_787c rows)",
              file=sys.stderr)
        sys.exit(1)

    have = set()
    if not args.redo:
        have = {int(a, 16) for (a,) in con.execute(
            "SELECT address FROM pseudocode WHERE file_id = ? AND status = 'ok'",
            [file_id]).fetchall()}

    # Binary file size bounds the valid target range
    fsize = args.binary.stat().st_size

    queue = [a for a in dict.fromkeys(seeds)]  # de-dup, keep order
    seen = set(queue)
    done = ok = failed = 0

    while queue and done < args.max_funcs:
        addr = queue.pop(0)
        if addr in have:
            continue
        done += 1
        res = analyze_one(args.binary, addr, args.bits, args.max_size)

        con.execute(
            """
            INSERT INTO functions (file_id, address, name, source, size_bytes, num_bbs)
            VALUES (?, ?, ?, 'reseed', ?, ?)
            ON CONFLICT (file_id, address) DO UPDATE SET
                source = 'reseed',
                size_bytes = excluded.size_bytes, num_bbs = excluded.num_bbs
            """,
            [file_id, hex(addr), f"fcn.{addr:08x}", res["size"], res["nbbs"]],
        )
        con.execute(
            """
            INSERT INTO pseudocode (file_id, address, status, code, error)
            VALUES (?, ?, ?, ?, ?)
            ON CONFLICT (file_id, address) DO UPDATE SET
                status = excluded.status, code = excluded.code,
                error = excluded.error, decompiled_at = current_localtimestamp()
            """,
            [file_id, hex(addr), res["pseudo_status"],
             res["pseudo_text"] if res["ok"] else None,
             None if res["ok"] else res["pseudo_text"]],
        )
        ok += res["ok"]
        failed += not res["ok"]

        for t in res["call_targets"]:
            if 0 < t < fsize and t not in seen:
                seen.add(t)
                queue.append(t)

        if done % 10 == 0:
            con.commit()
            print(f"    ... {done} analyzed (ok={ok} failed={failed}, "
                  f"queue={len(queue)})")

    con.commit()
    con.close()
    print(f"[*] Done. analyzed={done} ok={ok} failed={failed} "
          f"queue_remaining={len(queue)}")


if __name__ == "__main__":
    main()
