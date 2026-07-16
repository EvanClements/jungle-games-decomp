#!/usr/bin/env python3
"""
2_seed_and_decompile.py — Use the entry points already parsed into DuckDB
(from win_ne.ksy / 1_parse_to_db.py) to seed Rizin's analysis, run `aaa`
exactly once, then batch-decompile every function via rz-ghidra's `pdg`.
Results are written back into the `functions` and `pseudocode` tables.

Requires:
    - rizin on PATH
    - rz-ghidra plugin installed (rz-pm install rz-ghidra)

Usage:
    python3 2_seed_and_decompile.py GAME.EXE --db ne_analysis.duckdb
    python3 2_seed_and_decompile.py GAME.EXE --db ne_analysis.duckdb --bits 16
"""

import argparse
import json
import shutil
import subprocess
import sys
from pathlib import Path

from schema import connect


def get_file_id(con, path: Path) -> int:
    rows = con.execute(
        "SELECT file_id, sha256 FROM files WHERE path = ? ORDER BY parsed_at DESC LIMIT 1",
        [str(path)],
    ).fetchall()
    if not rows:
        print(
            f"ERROR: {path} has no entry in `files` table. "
            f"Run 1_parse_to_db.py on it first.",
            file=sys.stderr,
        )
        sys.exit(1)
    return rows[0][0]


def check_rizin_available() -> None:
    if shutil.which("rizin") is None:
        print("ERROR: `rizin` not found on PATH. Install it first (see README.md).",
              file=sys.stderr)
        sys.exit(1)


def get_seed_addresses(con, file_id) -> list[int]:
    """Pull every known entry-point file offset from the DuckDB data parsed
    by win_ne.ksy. These are real, ground-truth function starts that
    Rizin's own heuristics sometimes miss on segmented 16-bit binaries."""
    rows = con.execute(
        """
        SELECT DISTINCT file_offset
        FROM entry_points
        WHERE file_id = ? AND file_offset IS NOT NULL
        ORDER BY file_offset
        """,
        [file_id],
    ).fetchall()
    return [r[0] for r in rows]


def build_rizin_script(binary: Path, seed_addrs: list[int], bits: int,
                        funcs_json: Path, pseudo_dir: Path) -> str:
    """
    Build a single Rizin command string that:
      1. Seeds function starts at every known entry point (af @ addr)
      2. Runs aaa exactly once
      3. Dumps the function list as JSON
      4. Iterates every discovered function, writing pdg output to its own file

    Doing this as ONE rizin invocation avoids re-running aaa per function,
    which is the slow, naive approach.
    """
    pseudo_dir.mkdir(parents=True, exist_ok=True)

    cmds = [f"e asm.arch=x86", f"e asm.bits={bits}", "e bin.relocs.apply=true"]

    # Seed known entry points BEFORE aaa so auto-analysis has ground truth
    # to build outward from -- this matters a lot on segmented 16-bit code
    # where call targets can be obscured by far-call thunks.
    for addr in seed_addrs:
        cmds.append(f"af @ 0x{addr:x}")

    cmds.append("aaa")
    cmds.append(f"aflj > {funcs_json}")  # JSON function list, written to disk

    # NOTE: the per-function pdg loop is generated dynamically in Python
    # (see run_pipeline below) once we know the actual function addresses,
    # since Rizin's own scripting can't easily loop over `afl` output and
    # redirect each to a separate file in pure r2-command syntax.
    return ";\n".join(cmds)


def run_rizin(binary: Path, script: str) -> None:
    subprocess.run(
        ["rizin", "-q", "-c", script, str(binary)],
        check=True,
        capture_output=True,
        text=True,
    )


def get_function_list(funcs_json: Path) -> list[dict]:
    if not funcs_json.exists() or funcs_json.stat().st_size == 0:
        return []
    with open(funcs_json) as f:
        return json.load(f)


def decompile_one_function(binary: Path, addr: int, bits: int) -> tuple[str, str]:
    """
    Run a SEPARATE lightweight rizin invocation for a single pdg call.

    This still re-opens the binary, but does NOT re-run aaa -- we only need
    enough analysis context for rz-ghidra to decompile this one function,
    which `af @ addr` (function-local analysis) provides much faster than
    a full `aaa` would.

    Returns (status, output) where status is 'ok' or 'failed'.
    """
    script = (
        f"e asm.arch=x86; e asm.bits={bits}; "
        f"af @ 0x{addr:x}; "
        f"pdg @ 0x{addr:x}"
    )
    try:
        result = subprocess.run(
            ["rizin", "-q", "-c", script, str(binary)],
            capture_output=True,
            text=True,
            timeout=60,
        )
        if result.returncode != 0 or not result.stdout.strip():
            return "failed", result.stderr.strip() or "empty output"
        return "ok", result.stdout
    except subprocess.TimeoutExpired:
        return "failed", "timeout after 60s"


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("binary", type=Path)
    ap.add_argument("--db", default="ne_analysis.duckdb")
    ap.add_argument("--bits", type=int, default=16, choices=[16, 32, 64])
    ap.add_argument("--workdir", type=Path, default=Path("./rizin_work"))
    ap.add_argument("--limit", type=int, default=None,
                     help="Only decompile the first N functions (useful for a quick test run)")
    args = ap.parse_args()

    check_rizin_available()

    if not args.binary.exists():
        print(f"ERROR: {args.binary} not found", file=sys.stderr)
        sys.exit(1)

    con = connect(args.db)
    file_id = get_file_id(con, args.binary)

    seed_addrs = get_seed_addresses(con, file_id)
    print(f"[*] {len(seed_addrs)} seed addresses pulled from Kaitai-parsed entry table")

    args.workdir.mkdir(parents=True, exist_ok=True)
    funcs_json = args.workdir / "functions.json"
    pseudo_dir = args.workdir / "pseudocode"

    print("[*] Running single Rizin pass: seeding + aaa + function list export ...")
    script = build_rizin_script(args.binary, seed_addrs, args.bits, funcs_json, pseudo_dir)
    run_rizin(args.binary, script)

    functions = get_function_list(funcs_json)
    if not functions:
        print("ERROR: no functions found after aaa. Check rizin/rz-ghidra install "
              "and that --bits matches the binary.", file=sys.stderr)
        sys.exit(1)

    print(f"[*] Rizin found {len(functions)} functions total (seeded + auto-discovered)")

    if args.limit:
        functions = functions[: args.limit]
        print(f"[*] --limit set, only decompiling first {len(functions)}")

    # Record every function in the `functions` table first
    seed_set = set(seed_addrs)
    func_rows = []
    for fn in functions:
        addr = fn["offset"]
        source = "seeded" if addr in seed_set else "rizin_aaa"
        func_rows.append((
            file_id, hex(addr), fn.get("name"), source,
            fn.get("size"), fn.get("nbbs"),
        ))
    con.executemany(
        """
        INSERT INTO functions (file_id, address, name, source, size_bytes, num_bbs)
        VALUES (?, ?, ?, ?, ?, ?)
        ON CONFLICT (file_id, address) DO UPDATE SET
            name = excluded.name, source = excluded.source,
            size_bytes = excluded.size_bytes, num_bbs = excluded.num_bbs
        """,
        func_rows,
    )
    con.commit()
    print(f"[*] Recorded {len(func_rows)} functions in `functions` table")

    # Now decompile each one individually (this is the slow part)
    print(f"[*] Decompiling {len(functions)} functions via rz-ghidra (pdg) ...")
    ok_count, fail_count = 0, 0

    for i, fn in enumerate(functions, start=1):
        addr = fn["offset"]
        addr_hex = hex(addr)
        status, output = decompile_one_function(args.binary, addr, args.bits)

        if status == "ok":
            ok_count += 1
            con.execute(
                """
                INSERT INTO pseudocode (file_id, address, status, code, error)
                VALUES (?, ?, 'ok', ?, NULL)
                ON CONFLICT (file_id, address) DO UPDATE SET
                    status = 'ok', code = excluded.code, error = NULL,
                    decompiled_at = current_localtimestamp()
                """,
                [file_id, addr_hex, output],
            )
        else:
            fail_count += 1
            con.execute(
                """
                INSERT INTO pseudocode (file_id, address, status, code, error)
                VALUES (?, ?, 'failed', NULL, ?)
                ON CONFLICT (file_id, address) DO UPDATE SET
                    status = 'failed', code = NULL, error = excluded.error,
                    decompiled_at = current_localtimestamp()
                """,
                [file_id, addr_hex, output],
            )

        if i % 25 == 0 or i == len(functions):
            print(f"    ... {i}/{len(functions)}  (ok={ok_count} failed={fail_count})")
            con.commit()

    con.commit()
    con.close()

    print(f"[*] Done. ok={ok_count} failed={fail_count}")
    print(f"[*] Review with: python3 3_review.py --db {args.db} --summary")


if __name__ == "__main__":
    main()
