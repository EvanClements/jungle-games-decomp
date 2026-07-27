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

The findings tables (see schema.py) are the only part of the DB that no
script can regenerate, and the .duckdb file is gitignored. Snapshot them
after any analysis session, and commit the result:

    python3 3_review.py --db ne_analysis.duckdb --export-findings findings/
    python3 3_review.py --db ne_analysis.duckdb --import-findings findings/
"""

import argparse
from pathlib import Path

from schema import connect, FINDINGS_TABLES


def show(con, sql: str):
    """Render a query as a table. Uses DuckDB's own formatter rather than
    `.df().to_string()`, which pulls in pandas + numpy — an undeclared
    dependency that made --summary/--failures crash on a bare install."""
    con.sql(sql).show()


def print_summary(con):
    print("== Files ==")
    show(con, """
        SELECT file_id, path, is_dll, target_os, num_segments
        FROM files ORDER BY file_id
    """)

    print("\n== Per-file counts ==")
    show(con, """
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
    """)

    print("\n== Resource type breakdown ==")
    show(con, """
        SELECT file_id, type_name, count(*) AS n
        FROM resources
        GROUP BY file_id, type_name
        ORDER BY file_id, n DESC
    """)


def print_failures(con):
    print("== Functions that failed to decompile (prioritize these for manual review) ==")
    show(con, """
        SELECT p.file_id, f.path, p.address, fn.name, p.error
        FROM pseudocode p
        JOIN files f ON f.file_id = p.file_id
        LEFT JOIN functions fn ON fn.file_id = p.file_id AND fn.address = p.address
        WHERE p.status = 'failed'
        ORDER BY p.file_id, p.address
    """)


def print_unresolved_exports(con):
    print("== Exported functions with NO successful decompile (check these first) ==")
    show(con, """
        SELECT e.file_id, f.path, e.name, e.ordinal
        FROM exports e
        JOIN files f ON f.file_id = e.file_id
        LEFT JOIN functions fn ON fn.file_id = e.file_id AND fn.name = e.name
        LEFT JOIN pseudocode p ON p.file_id = fn.file_id AND p.address = fn.address AND p.status = 'ok'
        WHERE fn.address IS NULL OR p.address IS NULL
        ORDER BY e.file_id, e.ordinal
    """)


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


def export_csv(con, outdir: Path, tables=None):
    """Dump tables to CSV. Defaults to every table in the database — the old
    hardcoded list silently omitted `relocations` and all findings tables."""
    outdir.mkdir(parents=True, exist_ok=True)
    if tables is None:
        tables = [r[0] for r in con.execute(
            "SELECT table_name FROM duckdb_tables() ORDER BY table_name"
        ).fetchall()]
    for t in tables:
        out_path = outdir / f"{t}.csv"
        con.execute(f"COPY {t} TO '{out_path}' (HEADER, DELIMITER ',')")
        n = con.execute(f"SELECT count(*) FROM {t}").fetchone()[0]
        print(f"[*] Exported {t} ({n} rows) -> {out_path}")


def import_findings(con, indir: Path):
    """Reload the hand-derived findings tables from committed CSVs.

    Matches columns BY NAME, so a CSV written before a column was added (or
    reordered, as jump_table_787c is) still loads. Each table is replaced
    wholesale — the CSVs are the source of truth for this direction.
    """
    for t in FINDINGS_TABLES:
        src = indir / f"{t}.csv"
        if not src.exists():
            print(f"[ ] {t}: no {src.name}, skipped")
            continue
        con.execute(f"DELETE FROM {t}")
        con.execute(
            f"INSERT INTO {t} BY NAME "
            f"SELECT * FROM read_csv('{src}', header = true)"
        )
        n = con.execute(f"SELECT count(*) FROM {t}").fetchone()[0]
        print(f"[*] Loaded {t}: {n} rows")
    con.commit()


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--db", default="ne_analysis.duckdb")
    ap.add_argument("--summary", action="store_true", help="Print overview of everything parsed")
    ap.add_argument("--failures", action="store_true", help="List functions that failed to decompile")
    ap.add_argument("--unresolved-exports", action="store_true",
                     help="List exported names with no successful decompile")
    ap.add_argument("--dump-function", metavar="ADDR", help="Print pseudocode for one address, e.g. 0x1234")
    ap.add_argument("--export-csv", metavar="DIR", type=Path, help="Export every table to CSV in DIR")
    ap.add_argument("--export-findings", metavar="DIR", type=Path,
                     help="Export only the hand-derived findings tables (the "
                          "ones no script can regenerate) — commit this DIR")
    ap.add_argument("--import-findings", metavar="DIR", type=Path,
                     help="Reload the findings tables from a DIR written by "
                          "--export-findings (rebuilds a DB from a fresh clone)")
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
    if args.export_findings:
        export_csv(con, args.export_findings, tables=FINDINGS_TABLES)
    if args.import_findings:
        import_findings(con, args.import_findings)

    if not any([args.summary, args.failures, args.unresolved_exports,
                args.dump_function, args.export_csv, args.export_findings,
                args.import_findings]):
        ap.print_help()

    con.close()


if __name__ == "__main__":
    main()
