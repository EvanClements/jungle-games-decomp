#!/usr/bin/env python3
"""Gate the script pack: a scene must run identically without the shipped media.

`tools/pack7l.py build` strips the media out of a container and keeps the script
layer, so a scene can be taken down to two project-built files:

  * `<scene>.pack`      the 7L script layer (command streams, tables, frames,
                        behaviour records, variable inits, names, palette)
  * `assets/`           the converted media (`tools/assets7l.py export`)

This gate packs every container, renders the scene from the pack + assets and
from the original `.BIN`, and requires **byte-identical frames** plus identical
scene statistics (script calls, interpreter faults, no-op calls, objects, painted
pixels). Frame equality is what proves the repack lost nothing: the script
interpreter, the frame and behaviour tables, the variable inits and the palette
all come from the pack, and every sprite and sound from the manifest.

Usage: pack_gate.py <jg_dump_frame> [pack7l.py] [assets7l.py]

Exits 77 (ctest "skip") without JUNGLE_DATA, python3 or a zlib-enabled build.
Set JG_PACK_TICKS to compare after other tick counts (default 0 and 22).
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


def stats(stderr):
    """The scene line jg_dump_frame prints: objects/drawn/ticks/paint/scripts."""
    for line in (stderr or "").splitlines():
        if line.startswith("objects="):
            return line.strip()
    return None


def run(dump_bin, scene, out, assets=None, ticks=0):
    cmd = [str(dump_bin), str(scene), "--out", str(out), "--ticks", str(ticks)]
    if assets:
        cmd += ["--assets", str(assets)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    return r.returncode == 0, stats(r.stderr), (r.stderr or "").strip()


def main(argv):
    if len(argv) < 2:
        sys.exit("usage: pack_gate.py <jg_dump_frame> [pack7l.py] [assets7l.py]")
    dump_bin = Path(argv[1]).resolve()
    root = Path(__file__).resolve().parent.parent.parent
    packer = (Path(argv[2]) if len(argv) > 2 else root / "tools" / "pack7l.py").resolve()
    exporter = (Path(argv[3]) if len(argv) > 3
                else root / "tools" / "assets7l.py").resolve()

    data = os.environ.get("JUNGLE_DATA")
    if not data or not Path(data, CONTAINERS[0]).exists():
        print("skip: JUNGLE_DATA unset or without the containers", file=sys.stderr)
        return 77
    ticks = [0]
    for extra in os.environ.get("JG_PACK_TICKS", "22").split(","):
        extra = extra.strip()
        if extra.isdigit() and int(extra) not in ticks:
            ticks.append(int(extra))

    tmp = Path(tempfile.mkdtemp(prefix="jg-pack-"))
    failures = compared = 0
    try:
        for name in CONTAINERS:
            container = Path(data) / name
            if not container.exists():
                print(f"skip {name}: not in JUNGLE_DATA")
                continue
            work = tmp / container.stem
            work.mkdir(parents=True, exist_ok=True)
            pack = work / "scene.pack"
            assets = work / "assets"
            r = subprocess.run([sys.executable, str(exporter), "export",
                                str(container), str(assets)],
                               capture_output=True, text=True)
            if r.returncode != 0:
                print(f"FAIL {name}: export failed: {(r.stderr or r.stdout).strip()}")
                failures += 1
                continue
            r = subprocess.run([sys.executable, str(packer), "build",
                                str(container), str(pack)],
                               capture_output=True, text=True)
            if r.returncode != 0:
                print(f"FAIL {name}: pack failed: {(r.stderr or r.stdout).strip()}")
                failures += 1
                continue
            for t in ticks:
                a, b = work / f"c{t}.idx", work / f"p{t}.idx"
                ok_a, stats_a, err_a = run(dump_bin, container, a, None, t)
                ok_b, stats_b, err_b = run(dump_bin, pack, b, assets, t)
                if not ok_a or not ok_b:
                    if "no zlib" in (err_b or ""):
                        print("skip: this build has no zlib", file=sys.stderr)
                        return 77
                    print(f"FAIL {name} tick {t}: render failed: "
                          f"{err_b or err_a}")
                    failures += 1
                    continue
                compared += 1
                if a.read_bytes() != b.read_bytes():
                    da, db = a.read_bytes(), b.read_bytes()
                    diff = sum(1 for x, y in zip(da, db) if x != y)
                    print(f"FAIL {name} tick {t}: {diff} of {len(da)} pixels "
                          f"differ between the container and the pack")
                    failures += 1
                elif stats_a != stats_b:
                    print(f"FAIL {name} tick {t}: scene statistics differ\n"
                          f"  container: {stats_a}\n  pack:      {stats_b}")
                    failures += 1
            shutil.rmtree(work, ignore_errors=True)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print(f"script packs: {compared} scene frame(s) compared, "
          f"{failures} failure(s)")
    if not compared:
        print("FAIL: nothing was compared")
        return 1
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
