#!/usr/bin/env python3
"""Gate the converted-asset leg against the container leg, frame for frame.

B4's claim is that the rewrite can run from the archival export
(`tools/assets7l.py export`) instead of the shipped `.BIN` sprites, with no
visual difference. This makes that claim measurable: for every container, export
it, render the scene twice with `jg_dump_frame` -- once from the container, once
with `--assets` -- and require the two indexed frames to be **byte-identical**.

Identical bytes is the right assertion, not a percentage: both paths must decode
the same pixels, place them with the same hot spots and composite them the same
way, so anything less than equality is a bug in the asset leg (the first version
of the loader drew every sprite mirrored and one pixel wide, which a "95% match"
floor would have waved through).

Needs the shipped containers (`JUNGLE_DATA`), python3 (for the exporter) and a
build with zlib; exits 77 (ctest "skip") when any of those is missing, so CI
without the data stays green. Set JG_ASSETS_TICKS to compare after N ticks as
well (default 0 and 22).

Usage: assets_gate.py <jg_dump_frame> [assets7l.py]
"""
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

CONTAINERS = [
    "JUNGLE.BIN", "JUNGMAIN.BIN", "JUNGBUGD.BIN", "JUNGBURP.BIN",
    "JUNGHIPP.BIN", "JUNGPINB.BIN", "JUNGSHOT.BIN", "JUNGINT1.BIN",
    "JUNGINT2.BIN", "JUNGCRED.BIN", "JUNGOPTS.BIN", "JUNGPRTY.BIN",
    "JUNGSCOR.BIN",
]


def dump(dump_bin, container, out, assets=None, ticks=0):
    cmd = [str(dump_bin), str(container), "--out", str(out),
           "--ticks", str(ticks)]
    if assets:
        cmd += ["--assets", str(assets)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    return r.returncode == 0, (r.stderr or "").strip()


def main(argv):
    if len(argv) < 2:
        sys.exit("usage: assets_gate.py <jg_dump_frame> [assets7l.py]")
    dump_bin = Path(argv[1]).resolve()
    root = Path(__file__).resolve().parent.parent.parent
    exporter = ((Path(argv[2]) if len(argv) > 2
                 else root / "tools" / "assets7l.py").resolve())

    data = os.environ.get("JUNGLE_DATA")
    if not data or not Path(data, CONTAINERS[0]).exists():
        print("skip: JUNGLE_DATA unset or without the containers", file=sys.stderr)
        return 77
    if not dump_bin.exists():
        print(f"skip: {dump_bin} missing", file=sys.stderr)
        return 77
    ticks = [0]
    for extra in os.environ.get("JG_ASSETS_TICKS", "22").split(","):
        extra = extra.strip()
        if extra.isdigit() and int(extra) not in ticks:
            ticks.append(int(extra))

    tmp = Path(tempfile.mkdtemp(prefix="jg-assets-"))
    failures = 0
    compared = 0
    try:
        for name in CONTAINERS:
            container = Path(data) / name
            if not container.exists():
                print(f"skip {name}: not in JUNGLE_DATA")
                continue
            outdir = tmp / container.stem
            r = subprocess.run([sys.executable, str(exporter), "export",
                                str(container), str(outdir)],
                               capture_output=True, text=True)
            if r.returncode != 0:
                print(f"FAIL {name}: export failed: {(r.stderr or r.stdout).strip()}")
                failures += 1
                continue
            for t in ticks:
                a = tmp / f"{container.stem}-{t}-container.idx"
                b = tmp / f"{container.stem}-{t}-assets.idx"
                ok_a, err_a = dump(dump_bin, container, a, None, t)
                ok_b, err_b = dump(dump_bin, container, b, outdir, t)
                if not ok_a or not ok_b:
                    fail = err_b or err_a
                    if "no zlib" in fail:
                        print("skip: this build has no zlib", file=sys.stderr)
                        return 77
                    print(f"FAIL {name} tick {t}: dump failed: {fail}")
                    failures += 1
                    continue
                compared += 1
                da, db = a.read_bytes(), b.read_bytes()
                if da != db:
                    diff = sum(1 for x, y in zip(da, db) if x != y)
                    print(f"FAIL {name} tick {t}: {diff} of {len(da)} pixels "
                          f"differ from the container render")
                    failures += 1
            shutil.rmtree(outdir, ignore_errors=True)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print(f"converted assets: {compared} frame(s) compared, "
          f"{failures} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
