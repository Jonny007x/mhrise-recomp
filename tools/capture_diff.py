#!/usr/bin/env python3
"""Compare two frame captures of the same scene (two bug reports, e.g. one per GPU driver) target by target.

The capture (Debug → frame capture) dumps every render target of one frame as frame/f<N>_rt<K>.ppm, numbered in the
order the frame first wrote them, so the same scene gives the same list on any driver. The first target that differs
is where the drivers part: everything before it matches, everything after it inherits the difference. That target's
two pictures go side by side into <out>/first_diff.png, and the log lines of the draws and dispatches that wrote it
(from the frame trace) into <out>/first_diff.txt.

  python3 tools/capture_diff.py good-report.zip bad-report.zip [out-dir] [--threshold 2]

Needs Pillow (pip install pillow).
"""
import argparse
import io
import os
import re
import sys
import zipfile

from PIL import Image, ImageChops, ImageStat

TARGET = re.compile(r"frame/f(\d+)_(rt(\d+)(?:_c(\d+))?)\.ppm$")


def targets(z):
    out = {}
    for name in z.namelist():
        m = TARGET.search(name)
        if m:
            out[m.group(2)] = (name, int(m.group(3)), int(m.group(4) or 0))
    return out


def picture(z, name):
    return Image.open(io.BytesIO(z.read(name))).convert("RGB")


def writers(z, size):
    """The frame trace's draw and dispatch lines that bind a color target of this size, in order."""
    try:
        log = z.read(next(n for n in z.namelist() if n.endswith("log.txt"))).decode("utf-8", "replace").splitlines()
    except StopIteration:
        return []
    w, h = size
    tag = f"{w}x{h}/"
    return [l for l in log if l.startswith("[nvn] F draw") and tag in l.split("depth")[0]]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("good")
    ap.add_argument("bad")
    ap.add_argument("out", nargs="?", default="capture_diff")
    ap.add_argument("--threshold", type=float, default=2.0, help="mean difference (0-255) that counts as different")
    args = ap.parse_args()
    good, bad = zipfile.ZipFile(args.good), zipfile.ZipFile(args.bad)
    tg, tb = targets(good), targets(bad)
    if not tg or not tb:
        sys.exit("one of the reports has no frame capture (frame/f*_rt*.ppm)")
    first = None
    for key in sorted(tg, key=lambda k: (tg[k][1], tg[k][2])):
        if key not in tb:
            print(f"{key:9} only in the first report")
            continue
        a, b = picture(good, tg[key][0]), picture(bad, tb[key][0])
        if a.size != b.size:
            print(f"{key:9} {a.size} vs {b.size}: not the same target (different settings?)")
            continue
        diff = sum(ImageStat.Stat(ImageChops.difference(a, b)).mean) / 3
        ma = [round(x) for x in ImageStat.Stat(a).mean]
        mb = [round(x) for x in ImageStat.Stat(b).mean]
        mark = ""
        if diff >= args.threshold and first is None:
            first = (key, a, b)
            mark = "   <- first difference"
        print(f"{key:9} {str(a.size):12} diff {diff:6.1f}   mean {ma} vs {mb}{mark}")
    if not first:
        print("no target differs: the two frames match")
        return
    os.makedirs(args.out, exist_ok=True)
    key, a, b = first
    side = Image.new("RGB", (a.width * 2 + 4, a.height))
    side.paste(a, (0, 0))
    side.paste(b, (a.width + 4, 0))
    if side.width < 1200:
        side = side.resize((side.width * 2, side.height * 2))
    side.save(os.path.join(args.out, "first_diff.png"))
    with open(os.path.join(args.out, "first_diff.txt"), "w") as f:
        for name, z in (("first", good), ("second", bad)):
            f.write(f"== {name} report: draws into {a.width}x{a.height} targets\n")
            for line in writers(z, a.size):
                f.write(line + "\n")
    print(f"\n{key} is where they part: {args.out}/first_diff.png (first report left), its writers in first_diff.txt")


if __name__ == "__main__":
    main()
