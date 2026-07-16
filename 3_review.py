#!/usr/bin/env python3
"""
3_review.py — Convenience queries for reviewing parsed structure and
decompiled pseudocode stored in DuckDB. Everything here is also just plain
SQL you can run yourself with the `duckdb` CLI:

    duckdb ne_analysis.duckdb
    D SELECT * FROM exports WHERE file_id = 1 ORDER BY ordinal;

Usage:
    python3 3_review.py --db ne_analysis.duckdb --summary
    python3 3_review.py --db ne_analysis.duckdb --failures
    python3 3_review.py --db ne_analysis.duckdb --export-csv ./review/
    python3 3_review.py --db ne_analysis.duckdb --dump-function 0x1234
"""

import argparse
from pathlib import Path

from schema import connect


def print_summary(con):
    print("== Files ==")
    print(con.execute("""
        SELECT file_id, path, is_dll, target_os, num_segments
        FROM files ORDER BY file_id
    """).df().to_string(index=False))

    print("\n== Per-file counts ==")
    print(con.execute("""
        SELECT
            f.file_id,
            f.path,
            (SELECT count(*) FROM segments s WHERE s.file_id = f.file_id) AS segments,
            (SELECT count(*) FROM resources r WHERE r.file_id = f.file_id) AS resources,
            (SELECT count(*) FROM exports e WHERE e.file_id = f.file_id) AS exports,
            (SELECT count(*) FROM entry_points ep WHERE ep.file_id = f.file_id) AS entry_points,
            (SELECT count(*) FROM functions fn WHERE fn.file_id = f.file_id) AS functions_found,
            (SELECT count(*) FROM pseudocode p WHERE p.file_id = f.file_id AND p.status = 'ok') AS decompiled_ok,
            (SELECT count(*) FROM pseudocode p WHERE p.file_id = f.file_id AND p.status = 'failed') AS decompiled_failed
        FROM files f
        ORDER BY f.file_id
    """).df().to_string(index=False))

    print("\n== Resource type breakdown ==")
    print(con.execute("""
        SELECT file_id, type_name, count(*) AS n
        FROM resources
        GROUP BY file_id, type_name
        ORDER BY file_id, n DESC
    """).df().to_string(index=False))


def print_failures(con):
    print("== Functions that failed to decompile (prioritize these for manual review) ==")
    print(con.execute("""
        SELECT p.file_id, f.path, p.address, fn.name, p.error
        FROM pseudocode p
        JOIN files f ON f.file_id = p.file_id
        LEFT JOIN functions fn ON fn.file_id = p.file_id AND fn.address = p.address
        WHERE p.status = 'failed'
        ORDER BY p.file_id, p.address
    """).df().to_string(index=False))


def print_unresolved_exports(con):
    print("== Exported functions with NO successful decompile (check these first) ==")
    print(con.execute("""
        SELECT e.file_id, f.path, e.name, e.ordinal
        FROM exports e
        JOIN files f ON f.file_id = e.file_id
        LEFT JOIN functions fn ON fn.file_id = e.file_id AND fn.name = e.name
        LEFT JOIN pseudocode p ON p.file_id = fn.file_id AND p.address = fn.address AND p.status = 'ok'
        WHERE fn.address IS NULL OR p.address IS NULL
        ORDER BY e.file_id, e.ordinal
    """).df().to_string(index=False))


def dump_function(con, addr_str: str):
    rows = con.execute(
        """
        SELECT f.path, p.address, fn.name, p.status, p.code, p.error
        FROM pseudocode p
        JOIN files f ON f.file_id = p.file_id
        LEFT JOIN functions fn ON fn.file_id = p.file_id AND fn.address = p.address
        WHERE p.address = ?
        """,
        [addr_str],
    ).fetchall()
    if not rows:
        print(f"No pseudocode found for address {addr_str}")
        return
    for path, address, name, status, code, error in rows:
        print(f"--- {path}  {address}  ({name or 'unnamed'})  [{status}] ---")
        if status == "ok":
            print(code)
        else:
            print(f"FAILED: {error}")
        print()


def export_csv(con, outdir: Path):
    outdir.mkdir(parents=True, exist_ok=True)
    tables = ["files", "segments", "resources", "exports", "entry_points",
              "functions", "pseudocode"]
    for t in tables:
        out_path = outdir / f"{t}.csv"
        con.execute(f"COPY {t} TO '{out_path}' (HEADER, DELIMITER ',')")
        print(f"[*] Exported {t} -> {out_path}")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--db", default="ne_analysis.duckdb")
    ap.add_argument("--summary", action="store_true", help="Print overview of everything parsed")
    ap.add_argument("--failures", action="store_true", help="List functions that failed to decompile")
    ap.add_argument("--unresolved-exports", action="store_true",
                     help="List exported names with no successful decompile")
    ap.add_argument("--dump-function", metavar="ADDR", help="Print pseudocode for one address, e.g. 0x1234")
    ap.add_argument("--export-csv", metavar="DIR", type=Path, help="Export every table to CSV in DIR")
    args = ap.parse_args()

    con = connect(args.db)

    if args.summary:
        print_summary(con)
    if args.failures:
        print_failures(con)
    if args.unresolved_exports:
        print_unresolved_exports(con)
    if args.dump_function:
        dump_function(con, args.dump_function)
    if args.export_csv:
        export_csv(con, args.export_csv)

    if not any([args.summary, args.failures, args.unresolved_exports,
                args.dump_function, args.export_csv]):
        ap.print_help()

    con.close()


if __name__ == "__main__":
    main()
