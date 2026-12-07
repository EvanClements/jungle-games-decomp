#!/usr/bin/env python3
"""Set one key in one section of a Windows 3.1 INI file, preserving CRLF.

    python3 tools/ini_set.py FILE SECTION KEY VALUE

- the section is matched case-insensitively after stripping trailing spaces
  (`[boot]           ` is how Windows 3.1 writes its own headers);
- an existing `KEY=` line in that section is replaced in place (case
  insensitive key, first occurrence only, duplicates removed);
- a missing section is appended, a missing key is appended at the end of its
  section;
- line endings are detected from the file (\r\n wins) and preserved: Windows
  3.1's profile API wants CRLF, and an LF-only SYSTEM.INI silently drops keys.

VALUE may be empty (`KEY=`), which is how several display-driver keys are
written. Exit status is 0 on success.
"""
import os
import sys


def main() -> int:
    if len(sys.argv) != 5:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    path, section, key, value = sys.argv[1:5]
    raw = open(path, "rb").read()
    eol = "\r\n" if b"\r\n" in raw else "\n"
    text = raw.decode("latin-1").replace("\r\n", "\n")
    lines = text.split("\n")
    if lines and lines[-1] == "":
        lines.pop()

    want_sec = section.strip().lower()
    want_key = key.strip().lower()
    out = []
    sec = None
    done = False
    insert_at = None          # index in `out` where a missing key goes
    for line in lines:
        st = line.strip()
        if st.startswith("[") and st.endswith("]"):
            if sec == want_sec and not done and insert_at is None:
                insert_at = len(out)
            sec = st[1:-1].strip().lower()
            out.append(line)
            continue
        if sec == want_sec:
            k = st.split("=", 1)[0].strip().lower() if "=" in st else st.lower()
            if k == want_key:
                if not done:
                    out.append(f"{key}={value}")
                    done = True
                continue          # drop duplicates of the same key
            insert_at = len(out)
        out.append(line)
    if not done:
        if sec == want_sec:       # section runs to EOF
            insert_at = len(out)
        if insert_at is not None:
            out.insert(insert_at, f"{key}={value}")
        else:                     # section absent: append it
            out.append(f"[{section}]")
            out.append(f"{key}={value}")
    data = (eol.join(out) + eol).encode("latin-1")
    tmp = path + ".tmp"
    with open(tmp, "wb") as f:          # atomic: the guest may hold the file
        f.write(data)
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, path)
    return 0


if __name__ == "__main__":
    sys.exit(main())
