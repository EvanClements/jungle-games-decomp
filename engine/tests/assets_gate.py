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

The same holds for audio: `jg_dump_audio --all` dumps every type-7 resource's
PCM both ways and the bytes must match. One metadata field legitimately differs
and is excluded: `coded` is 1 on the container path (the payload is ADPCM, which
the mixer decodes as it streams) and 0 on the asset path (the WAV is already
PCM), so the comparison is over the decoded result, not the encoding.

Needs the shipped containers (`JUNGLE_DATA`), python3 (for the exporter) and a
build with zlib; exits 77 (ctest "skip") when any of those is missing, so CI
without the data stays green. Set JG_ASSETS_TICKS to compare after N ticks as
well (default 0 and 22).

Usage: assets_gate.py <jg_dump_frame> [assets7l.py] [jg_dump_audio]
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


def dump_audio(audio_bin, container, outdir, assets=None):
    outdir.mkdir(parents=True, exist_ok=True)
    cmd = [str(audio_bin), str(container), "--out", str(outdir)]
    if assets:
        cmd += ["--assets", str(assets)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lines = {}
    for line in (r.stdout or "").splitlines():
        fields = dict(kv.split("=", 1) for kv in line.split() if "=" in kv)
        if "res" in fields:
            fields.pop("coded", None)      # see the module docstring
            lines[fields["res"]] = fields
    return r.returncode == 0, lines, (r.stderr or "").strip()


def compare_audio(audio_bin, container, assets_dir, tmp):
    """Dump every type-7 resource both ways and require identical PCM + fields."""
    stem = container.stem
    ca, cb = tmp / f"{stem}-audio-container", tmp / f"{stem}-audio-assets"
    ok_a, meta_a, err_a = dump_audio(audio_bin, container, ca, None)
    ok_b, meta_b, err_b = dump_audio(audio_bin, container, cb, assets_dir)
    for ok, err in ((ok_a, err_a), (ok_b, err_b)):
        if not ok:
            if "no zlib" in err:
                print("skip: this build has no zlib", file=sys.stderr)
                return 0, 0
            print(f"FAIL {container.name}: audio dump failed: {err}")
            return 1, 0
    if meta_a != meta_b:
        only_a = sorted(set(meta_a) - set(meta_b))
        only_b = sorted(set(meta_b) - set(meta_a))
        differing = [k for k in set(meta_a) & set(meta_b)
                     if meta_a[k] != meta_b[k]]
        print(f"FAIL {container.name}: audio metadata differs "
              f"(container-only {only_a[:4]}, assets-only {only_b[:4]}, "
              f"fields {differing[:4]})")
        return 1, len(meta_a)
    failures = 0
    for res in sorted(meta_a):
        pa, pb = ca / f"{int(res):04d}.pcm", cb / f"{int(res):04d}.pcm"
        if pa.read_bytes() != pb.read_bytes():
            print(f"FAIL {container.name} res {res}: PCM differs")
            failures += 1
    return failures, len(meta_a)


def main(argv):
    if len(argv) < 2:
        sys.exit("usage: assets_gate.py <jg_dump_frame> [assets7l.py] [jg_dump_audio]")
    dump_bin = Path(argv[1]).resolve()
    audio_bin = None
    if len(argv) > 3:
        audio_bin = Path(argv[3]).resolve()
    else:
        sibling = dump_bin.parent / "jg_dump_audio"
        audio_bin = sibling if sibling.exists() else None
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
    audio_compared = 0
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
            if audio_bin and audio_bin.exists():
                bad, sounds = compare_audio(audio_bin, container, outdir, tmp)
                failures += bad
                audio_compared += sounds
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
    print(f"converted assets: {compared} frame(s) and {audio_compared} "
          f"sound(s) compared, {failures} failure(s)")
    if not compared:
        print("FAIL: nothing was compared")
        return 1
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
