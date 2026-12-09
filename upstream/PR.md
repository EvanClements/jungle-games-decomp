# Submitting `microsoft_ne.ksy` upstream

The spec lives at the repo root as `microsoft_ne.ksy` (this repo's parser too
— `1_parse_to_db.py` imports the compiled `microsoft_ne.py`). It is already in
upstream shape, so submitting is:

1. Fork `kaitai-io/kaitai_struct_formats`.
2. Copy `microsoft_ne.ksy` into `executable/`, next to `dos_mz.ksy`,
   `microsoft_pe.ksy` and `uefi_te.ksy`. Nothing else needs to change —
   there is no index file, and the CI `build-target` job picks new formats up
   automatically.
3. Open the PR with the title/body below.

Sanity check before submitting (both were run and pass):

```bash
kaitai-struct-compiler --target all --outdir /tmp/ne-all microsoft_ne.ksy
# then, optionally, re-run the corpus check from the project root
```

## Suggested PR title

```
Add Microsoft NE (New Executable) format
```

## Suggested PR body

> Adds `executable/microsoft_ne.ksy`, a spec for the 16-bit segmented
> executable format used by Windows 1.x-3.x (and OS/2 1.x). `dos_mz` and
> `microsoft_pe` already cover the formats on either side of it, so NE is
> the remaining gap for anyone parsing old Windows binaries.
>
> ### Scope
>
> Parses the whole file: the DOS stub header, the NE header, and all its
> tables — segments (with per-segment relocation tables), resources
> (including resource/type *name* strings), resident and non-resident
> name tables, module references with resolved imported-module names, and
> the entry table (fixed and movable entries).
>
> Relocation records are described as a table; the per-record *chain* of
> fixup sites lives inside the segment's own code bytes and is walked by
> offset pointers, so expanding it is left to the consumer. This is
> documented in the type doc.
>
> ### Why not `import` `dos_mz`
>
> NE files carry a real DOS stub, and `dos_mz` was the obvious reuse
> candidate. It does not fit, so the DOS part is inlined the same way
> `microsoft_pe` inlines its `mz_placeholder`:
>
> * `dos_mz.mz_header` stops at `overlay_id` (offset 0x1C) and does not
>   parse `e_lfanew` (offset 0x3C), so it cannot locate the NE header.
> * `dos_mz`'s `body` is sized from the DOS page counts. In an NE file
>   those fields describe the stub only — in the sample files below the
>   MZ fields claim a few hundred bytes while the files are tens to
>   hundreds of KiB — so the parsed body would silently end before the
>   actual image.
>
> `dos_stub` here therefore carries just a validated magic, an opaque
> 0x3A-byte body and `ofs_ne_header`, mirroring `microsoft_pe`.
>
> ### Validation
>
> Ran against 250 real NE files: 244 from the Windows 3.1 retail floppy
> set (EXE/DLL/DRV/FON/3G/MO/CP/TS, linker versions 5.1 through 5.60 —
> 209 with resources, 174 with imports, 173 with relocations) plus 6 from
> a 1995 commercial game built with VC++ 1.0. Every file parses, and the
> result was cross-checked against structural invariants rather than just
> "it didn't throw":
>
> * each non-resident-names table consumes exactly
>   `ne_header.len_nonresident_names_table` bytes;
> * each entry table consumes exactly `len_entry_table`, and its movable
>   entry count matches `num_moveable_entry_points`;
> * each resource table ends before the resident-names table, with name
>   strings in the gap;
> * every relocation table (28,405 records) fits between its segment's
>   data and the next segment;
> * all segment and resource data ranges lie inside the file;
> * all resolved module names are plausible and match an independent
>   offset walk.
>
> ### Two things that surprised me and are documented in the spec
>
> * **The imported-names table cannot be walked sequentially.** 174 of the
>   250 files begin it with a `0x00` byte (an empty string at offset 0),
>   and the table is not terminated either — it is often followed
>   directly by the entry table. Names are only reachable through
>   `ofs_module_ref_table` offsets, which is what the spec (and Windows)
>   does.
> * **The entry table has two terminator styles.** 161 files end it with a
>   single `num_entries == 0` byte, 83 with that byte plus a spare 0 byte.
>   The spec models the 1-byte form; the spare byte is left unread.
>
> Also: `num_resource_table_entries` is unreliable (0 even in files with
> dozens of resources), so the table is walked until `type_id == 0`, and a
> stored `len_in_file`/`min_alloc_size` of 0 means 64 KiB.
>
> ### Test samples
>
> I can supply samples for `kaitai_struct_tests` if you want them;
> the Windows 3.1 files I validated against are copyrighted, so I'd
> rather hand-build a handful of tiny CC0 NE files that exercise the
> edge cases (named resources, movable entry points, both terminator
> styles, 0-length segment). Say the word and I'll open that PR too.
>
> Not yet validated: OS/2 1.x NE files (`target_os == 1`) and NE output
> from Borland/Watcom linkers. The header fields are modelled, but I had
> no samples, so if anyone has a known-good one I'd like to add it to the
> test set.
>
> ### Checklist
>
> * [x] `meta/license: CC0-1.0`
> * [x] `meta/id` matches file name; `title`, `application`,
>   `file-extension`, `xref` (justsolve, PRONOM `x-fmt/410`, Wikidata),
>   `tags`, `doc`, `doc-ref` present
> * [x] compiles `--target all` (python, java, javascript, ruby, cpp_stl,
>   csharp, go, lua, php, perl, graphviz)
> * [x] follows the KSY style guide (key order, 80-col docs, `num_`/`ofs_`/
>   `len_` prefixes, plural array ids)

## After it merges

Nothing to do locally — the repo already uses this exact file. If upstream
asks for changes, apply them here first and re-copy; keep `upstream/PR.md`
out of the PR itself.
