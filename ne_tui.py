# /// script
# requires-python = ">=3.12"
# dependencies = [
#     "textual",
#     "duckdb",
# ]
# ///
"""
ne_tui.py — Textual TUI for browsing the NE decompilation pipeline's DuckDB
database.

Self-contained, single-file script. Run directly with uv (no venv/install
step needed):

    uv run ne_tui.py --db ne_analysis.duckdb

Or with a plain interpreter that already has the dependencies available:

    python3 ne_tui.py --db ne_analysis.duckdb

Optional syntax highlighting for the pseudocode pane needs the `syntax`
extra (tree-sitter), which isn't declared above since it ships as
platform-specific compiled wheels that aren't available everywhere. Add it
yourself if you want it:

    uv run --with "textual[syntax]" ne_tui.py --db ne_analysis.duckdb

The TUI degrades gracefully to plain text if that extra isn't installed.

Lets you:
  - Pick a binary (EXE/DLL) from the `files` table
  - Browse its functions, filtered by decompile status
  - View (optionally syntax-highlighted) pseudocode for any function
  - Press `e` to open the current function's pseudocode in $EDITOR,
    saving your manual cleanup back into the `pseudocode` table
  - Browse segments / resources / exports in side tabs
  - Search/filter functions by name

This script expects a DuckDB file already populated by the companion
parse/decompile pipeline scripts (1_parse_to_db.py, 2_seed_and_decompile.py)
using the schema defined in create_schema() below. If you're running this
standalone against a fresh DuckDB file, create_schema() will set up empty
tables for you, but you'll need the other pipeline stages to populate them.
"""

import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

import duckdb
from textual.app import App, ComposeResult
from textual.binding import Binding
from textual.containers import Horizontal, Vertical
from textual.screen import Screen
from textual.widgets import (
    DataTable,
    Footer,
    Header,
    Input,
    Static,
    TabbedContent,
    TabPane,
    TextArea,
)


# ==========================================================================
# Schema — inlined from the pipeline's schema.py so this file has no
# sibling-file dependency and can be run completely standalone.
#
# Deliberately only the six tables this TUI reads or writes. `relocations`
# and the findings tables (stream_*, jump_table_*, ...) are omitted, so
# pointing this at a *new* path yields a partial DB — that's fine for
# browsing, but build real databases with the numbered stages, not here.
# ==========================================================================

def connect(db_path: str) -> duckdb.DuckDBPyConnection:
    """Open (or create) the DuckDB database and ensure all tables exist."""
    con = duckdb.connect(db_path)
    create_schema(con)
    return con


def create_schema(con: duckdb.DuckDBPyConnection) -> None:
    con.execute("""
        CREATE TABLE IF NOT EXISTS files (
            file_id        BIGINT PRIMARY KEY,
            path           VARCHAR NOT NULL,
            sha256         VARCHAR NOT NULL,
            is_dll         BOOLEAN,
            target_os      VARCHAR,
            linker_version VARCHAR,
            num_segments   INTEGER,
            parsed_at      TIMESTAMP DEFAULT current_timestamp
        )
    """)

    con.execute("CREATE SEQUENCE IF NOT EXISTS files_id_seq START 1")

    con.execute("""
        CREATE TABLE IF NOT EXISTS segments (
            file_id      BIGINT NOT NULL,
            seg_index    INTEGER NOT NULL,
            sector_base  INTEGER,
            file_offset  BIGINT,
            len_in_file  INTEGER,
            min_alloc    INTEGER,
            seg_type     VARCHAR,
            moveable     BOOLEAN,
            shareable    BOOLEAN,
            preloaded    BOOLEAN,
            has_relocs   BOOLEAN,
            flags_raw    INTEGER,
            PRIMARY KEY (file_id, seg_index)
        )
    """)

    con.execute("""
        CREATE TABLE IF NOT EXISTS resources (
            file_id       BIGINT NOT NULL,
            type_id       INTEGER,
            type_name     VARCHAR,
            resource_id   INTEGER,
            resource_name VARCHAR,
            file_offset   BIGINT,
            length        INTEGER,
            flags_raw     INTEGER
        )
    """)

    con.execute("""
        CREATE TABLE IF NOT EXISTS exports (
            file_id   BIGINT NOT NULL,
            name      VARCHAR,
            ordinal   INTEGER,
            source    VARCHAR
        )
    """)

    con.execute("""
        CREATE TABLE IF NOT EXISTS entry_points (
            file_id         BIGINT NOT NULL,
            entry_index     INTEGER,
            seg_index       INTEGER,
            offset_in_segment INTEGER,
            is_moveable     BOOLEAN,
            exported        BOOLEAN,
            uses_shared_seg BOOLEAN,
            file_offset     BIGINT
        )
    """)

    con.execute("""
        CREATE TABLE IF NOT EXISTS functions (
            file_id       BIGINT NOT NULL,
            address       VARCHAR NOT NULL,
            name          VARCHAR,
            source        VARCHAR,
            size_bytes    INTEGER,
            num_bbs       INTEGER,
            PRIMARY KEY (file_id, address)
        )
    """)

    con.execute("""
        CREATE TABLE IF NOT EXISTS pseudocode (
            file_id       BIGINT NOT NULL,
            address       VARCHAR NOT NULL,
            status        VARCHAR,
            code          VARCHAR,
            error         VARCHAR,
            decompiled_at TIMESTAMP DEFAULT current_timestamp,
            PRIMARY KEY (file_id, address)
        )
    """)


# Predefined NE resource type IDs -> human-readable names. Kept here for
# completeness even though the TUI only reads resources, it doesn't write
# them, in case other tooling imports this module.
RESOURCE_TYPE_NAMES = {
    1: "RT_CURSOR",
    2: "RT_BITMAP",
    3: "RT_ICON",
    4: "RT_MENU",
    5: "RT_DIALOG",
    6: "RT_STRING",
    7: "RT_FONTDIR",
    8: "RT_FONT",
    9: "RT_ACCELERATOR",
    10: "RT_RCDATA",
    12: "RT_GROUP_CURSOR",
    14: "RT_GROUP_ICON",
    15: "RT_VERSION",
}


# ==========================================================================
# Data access — thin wrappers around the schema above.
# ==========================================================================

class Db:
    """Thin query layer over the pipeline's DuckDB file. Read access plus
    the one write path needed for manual pseudocode edits."""

    def __init__(self, path: str):
        self.path = path
        self.con = connect(path)

    def files(self):
        return self.con.execute("""
            SELECT
                f.file_id, f.path, f.is_dll, f.target_os,
                (SELECT count(*) FROM functions fn WHERE fn.file_id = f.file_id) AS n_functions,
                (SELECT count(*) FROM pseudocode p WHERE p.file_id = f.file_id AND p.status = 'ok') AS n_ok,
                (SELECT count(*) FROM pseudocode p WHERE p.file_id = f.file_id AND p.status = 'failed') AS n_failed
            FROM files f
            ORDER BY f.file_id
        """).fetchall()

    def functions(self, file_id: int, status_filter: str = "all", search: str = ""):
        query = """
            SELECT
                fn.address, fn.name, fn.source, fn.size_bytes, fn.num_bbs,
                COALESCE(p.status, 'unreviewed') AS status
            FROM functions fn
            LEFT JOIN pseudocode p ON p.file_id = fn.file_id AND p.address = fn.address
            WHERE fn.file_id = ?
        """
        params = [file_id]

        if status_filter == "ok":
            query += " AND p.status = 'ok'"
        elif status_filter == "failed":
            query += " AND p.status = 'failed'"
        elif status_filter == "unreviewed":
            query += " AND p.status IS NULL"

        if search:
            query += " AND (fn.name ILIKE ? OR fn.address ILIKE ?)"
            like = f"%{search}%"
            params += [like, like]

        query += " ORDER BY fn.address"
        return self.con.execute(query, params).fetchall()

    def pseudocode(self, file_id: int, address: str):
        row = self.con.execute(
            "SELECT status, code, error FROM pseudocode WHERE file_id = ? AND address = ?",
            [file_id, address],
        ).fetchone()
        return row  # (status, code, error) or None

    def save_pseudocode(self, file_id: int, address: str, new_code: str):
        self.con.execute(
            """
            INSERT INTO pseudocode (file_id, address, status, code, error)
            VALUES (?, ?, 'ok', ?, NULL)
            ON CONFLICT (file_id, address) DO UPDATE SET
                status = 'ok', code = excluded.code, error = NULL,
                decompiled_at = current_timestamp()
            """,
            [file_id, address, new_code],
        )
        self.con.commit()

    def segments(self, file_id: int):
        return self.con.execute("""
            SELECT seg_index, seg_type, file_offset, len_in_file, min_alloc,
                   moveable, shareable, preloaded, has_relocs
            FROM segments WHERE file_id = ? ORDER BY seg_index
        """, [file_id]).fetchall()

    def resources(self, file_id: int):
        return self.con.execute("""
            SELECT type_name, type_id, resource_id, file_offset, length
            FROM resources WHERE file_id = ? ORDER BY type_name, resource_id
        """, [file_id]).fetchall()

    def exports(self, file_id: int):
        return self.con.execute("""
            SELECT name, ordinal, source
            FROM exports WHERE file_id = ? ORDER BY ordinal
        """, [file_id]).fetchall()

    def close(self):
        self.con.close()


# ==========================================================================
# File picker screen — the entry point of the app
# ==========================================================================

class FileListScreen(Screen):
    """Pick which binary (EXE/DLL) to browse."""

    BINDINGS = [
        Binding("q", "quit", "Quit"),
    ]

    def __init__(self, db: Db):
        super().__init__()
        self.db = db

    def compose(self) -> ComposeResult:
        yield Header(show_clock=True)
        yield Static("Select a binary to browse  (Enter to open, q to quit)",
                      id="file_list_title")
        yield DataTable(id="file_table")
        yield Footer()

    def on_mount(self) -> None:
        table = self.query_one("#file_table", DataTable)
        table.cursor_type = "row"
        table.add_columns("file_id", "path", "type", "target_os",
                           "functions", "decompiled_ok", "failed")
        rows = self.db.files()
        if not rows:
            self.notify(
                "No files found in this database. Run the parse/decompile "
                "pipeline stages first.",
                severity="warning",
                timeout=8,
            )
        for file_id, path, is_dll, target_os, n_fn, n_ok, n_failed in rows:
            table.add_row(
                str(file_id), path, "DLL" if is_dll else "EXE",
                target_os or "?", str(n_fn), str(n_ok), str(n_failed),
                key=str(file_id),
            )
        table.focus()

    def on_data_table_row_selected(self, event: DataTable.RowSelected) -> None:
        file_id = int(event.row_key.value)
        self.app.push_screen(MainScreen(self.db, file_id))


# ==========================================================================
# Main browsing screen — functions list + pseudocode viewer + tabs
# ==========================================================================

class MainScreen(Screen):
    """Browse functions / pseudocode / segments / resources / exports for
    one selected file."""

    BINDINGS = [
        Binding("escape", "back", "Back to files"),
        Binding("e", "edit_pseudocode", "Edit in $EDITOR"),
        Binding("/", "focus_search", "Search"),
        Binding("1", "filter_all", "All"),
        Binding("2", "filter_ok", "OK"),
        Binding("3", "filter_failed", "Failed"),
        Binding("4", "filter_unreviewed", "Unreviewed"),
        Binding("r", "refresh", "Refresh"),
    ]

    def __init__(self, db: Db, file_id: int):
        super().__init__()
        self.db = db
        self.file_id = file_id
        self.status_filter = "all"
        self.search_term = ""
        self.current_address: str | None = None

    def compose(self) -> ComposeResult:
        yield Header(show_clock=True)
        with Horizontal():
            with Vertical(id="left_pane"):
                yield Input(placeholder="search name/address...", id="search_box")
                yield DataTable(id="func_table")
            with Vertical(id="right_pane"):
                with TabbedContent(initial="pseudocode_tab"):
                    with TabPane("Pseudocode", id="pseudocode_tab"):
                        yield TextArea(
                            "", id="pseudocode_view",
                            read_only=True, show_line_numbers=True,
                        )
                    with TabPane("Segments", id="segments_tab"):
                        yield DataTable(id="segments_table")
                    with TabPane("Resources", id="resources_tab"):
                        yield DataTable(id="resources_table")
                    with TabPane("Exports", id="exports_tab"):
                        yield DataTable(id="exports_table")
        yield Footer()

    def on_mount(self) -> None:
        # Syntax highlighting requires the optional `textual[syntax]` extra
        # (tree-sitter + tree-sitter-languages). Degrade gracefully to
        # plain text if that's not installed rather than crashing the app.
        try:
            self.query_one("#pseudocode_view", TextArea).language = "c"
        except Exception:
            pass
        self.refresh_functions()
        self._populate_segments()
        self._populate_resources()
        self._populate_exports()

    # -- functions list ----------------------------------------------------

    def refresh_functions(self) -> None:
        table = self.query_one("#func_table", DataTable)
        table.clear(columns=True)
        table.cursor_type = "row"
        table.add_columns("address", "name", "source", "size", "status")
        rows = self.db.functions(self.file_id, self.status_filter, self.search_term)
        for address, name, source, size_bytes, num_bbs, status in rows:
            table.add_row(
                address, name or "(unnamed)", source,
                str(size_bytes) if size_bytes is not None else "?",
                status, key=address,
            )
        if rows:
            table.focus()
            self._load_pseudocode(rows[0][0])
        else:
            self.current_address = None
            self.query_one("#pseudocode_view", TextArea).text = "(no functions match this filter)"

    def on_data_table_row_highlighted(self, event: DataTable.RowHighlighted) -> None:
        if event.data_table.id == "func_table" and event.row_key is not None:
            self._load_pseudocode(event.row_key.value)

    def _load_pseudocode(self, address: str) -> None:
        self.current_address = address
        row = self.db.pseudocode(self.file_id, address)
        view = self.query_one("#pseudocode_view", TextArea)
        if row is None:
            view.text = (
                f"// No pseudocode recorded yet for {address}\n"
                f"// Run the decompile stage of the pipeline for this function."
            )
        else:
            status, code, error = row
            if status == "ok":
                view.text = code or ""
            else:
                view.text = f"// DECOMPILE FAILED for {address}\n// {error}\n"

    # -- side tabs -----------------------------------------------------------

    def _populate_segments(self) -> None:
        table = self.query_one("#segments_table", DataTable)
        table.add_columns("seg#", "type", "file_offset", "len", "min_alloc",
                           "moveable", "shareable", "preloaded", "relocs")
        for row in self.db.segments(self.file_id):
            table.add_row(*[str(v) for v in row])

    def _populate_resources(self) -> None:
        table = self.query_one("#resources_table", DataTable)
        table.add_columns("type", "type_id", "res_id", "file_offset", "length")
        for row in self.db.resources(self.file_id):
            table.add_row(*[str(v) for v in row])

    def _populate_exports(self) -> None:
        table = self.query_one("#exports_table", DataTable)
        table.add_columns("name", "ordinal", "source")
        for row in self.db.exports(self.file_id):
            table.add_row(*[str(v) for v in row])

    # -- search --------------------------------------------------------------

    def on_input_changed(self, event: Input.Changed) -> None:
        if event.input.id == "search_box":
            self.search_term = event.value
            self.refresh_functions()

    def action_focus_search(self) -> None:
        self.query_one("#search_box", Input).focus()

    # -- filters -------------------------------------------------------------

    def action_filter_all(self) -> None:
        self.status_filter = "all"
        self.refresh_functions()

    def action_filter_ok(self) -> None:
        self.status_filter = "ok"
        self.refresh_functions()

    def action_filter_failed(self) -> None:
        self.status_filter = "failed"
        self.refresh_functions()

    def action_filter_unreviewed(self) -> None:
        self.status_filter = "unreviewed"
        self.refresh_functions()

    def action_refresh(self) -> None:
        self.refresh_functions()

    def action_back(self) -> None:
        self.app.pop_screen()

    # -- edit in $EDITOR -------------------------------------------------------

    def action_edit_pseudocode(self) -> None:
        if self.current_address is None:
            return
        row = self.db.pseudocode(self.file_id, self.current_address)
        existing_code = row[1] if row and row[0] == "ok" else (row[2] if row else "")
        editor = os.environ.get("EDITOR", "nano")

        with tempfile.NamedTemporaryFile(
            mode="w", suffix=".c", delete=False, encoding="utf-8"
        ) as tf:
            tf.write(existing_code or "")
            tmp_path = tf.name

        # Suspend the Textual app, run the editor in the real terminal,
        # then resume and reload whatever was saved.
        with self.app.suspend():
            subprocess.run([editor, tmp_path])

        new_code = Path(tmp_path).read_text(encoding="utf-8")
        os.unlink(tmp_path)

        self.db.save_pseudocode(self.file_id, self.current_address, new_code)
        self._load_pseudocode(self.current_address)
        self.refresh_functions()
        self.notify(f"Saved edits for {self.current_address}")


# ==========================================================================
# App
# ==========================================================================

class NeTuiApp(App):
    """Top-level Textual application."""

    CSS = """
    #left_pane {
        width: 45%;
        border-right: solid $primary;
    }
    #right_pane {
        width: 55%;
    }
    #search_box {
        margin: 0 0 1 0;
    }
    #file_list_title {
        padding: 1;
        text-style: bold;
    }
    DataTable {
        height: 1fr;
    }
    TextArea {
        height: 1fr;
    }
    """

    TITLE = "NE Decompilation Browser"

    def __init__(self, db_path: str):
        super().__init__()
        self.db = Db(db_path)

    def on_mount(self) -> None:
        self.push_screen(FileListScreen(self.db))

    def on_unmount(self) -> None:
        self.db.close()


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--db", default="ne_analysis.duckdb",
                     help="Path to the pipeline's DuckDB file")
    args = ap.parse_args()

    if not Path(args.db).exists():
        print(
            f"NOTE: {args.db} does not exist yet — it will be created with "
            f"empty tables. Run the parse/decompile pipeline stages to "
            f"populate it with real data.",
            file=sys.stderr,
        )

    app = NeTuiApp(args.db)
    app.run()


if __name__ == "__main__":
    main()
