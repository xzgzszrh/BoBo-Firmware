"""Pixel comparison of the thumb-arc quick menu with the approved mockup (variant G).

Reference: the approved renders out/r5/arc-<s3|plus>-G[-left].png of the mockup tool (1-bit) and the
page they were drawn over (the mockup tool's reader.render(board, "base", 3)).

Host mode (the firmware raster + 团子 from the firmware sprites, written by `sh test/arc_menu_host/run.sh <dir>`):
the host picture is laid over the same page (128 = not painted: the page shows) and compared with the reference
over the whole screen. The keys' glyphs are not drawn on the host (brand::icon / the refresh bitmap need the
firmware renderer), so the discs' interiors are reported separately.

Device mode (--fb: a frame grabbed from the glass, tools/m4_fbgrab.py, 4.7" geometry): compared inside the menu
(every pixel the host raster paints + the discs' interiors, glyphs included) - the page under it is whatever the
device showed.

usage (Windows Python with Pillow; run from the repository root):
  python -I test/arc_menu_host/compare_mockup.py --tool <mockup tool dir> --pgm <dir> [--diff <dir>]
  python -I test/arc_menu_host/compare_mockup.py --tool <dir> --pgm <dir> --fb <frame.pgm> --name arc-plus-G
         [--diff <dir>]
A differing pixel whose centre lies within 1 px of one of the design's circles (track line, band edge, key gap,
disc) is edge rounding: the mockup draws circles as supersampled Pillow polygons (VectorLayer, N-gons with
EDGE_BIAS erosion), the firmware samples the exact circles. Every other difference fails (exit code 1) - so does
any difference in 团子 (the same sprite, the same scale and halo).
"""
import argparse
import json
import math
import sys
from pathlib import Path


def read_pgm(path):
    data = Path(path).read_bytes()
    parts, pos = [], 0
    while len(parts) < 4:  # magic, width, height, maxval (no comments in these files)
        while data[pos:pos + 1].isspace():
            pos += 1
        start = pos
        while not data[pos:pos + 1].isspace():
            pos += 1
        parts.append(data[start:pos])
    pos += 1
    if parts[0] != b"P5":
        raise SystemExit(f"{path}: not a binary PGM")
    w, h = int(parts[1]), int(parts[2])
    return w, h, data[pos:pos + w * h]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tool", required=True, help="directory of the reference mockup tool")
    ap.add_argument("--pgm", required=True, help="the host renders (run.sh <dir>)")
    ap.add_argument("--fb", help="a device frame (PGM, 684 x 1216): device mode")
    ap.add_argument("--name", help="device mode: which reference, e.g. arc-plus-G or arc-plus-G-left")
    ap.add_argument("--diff", help="write <name>-diff.png here (red: differs, blue: differs inside a disc)")
    a = ap.parse_args()
    tool = Path(a.tool).resolve()
    sys.path.insert(0, str(tool))
    from PIL import Image  # noqa: E402
    import reader  # noqa: E402  (the mockup tool)

    out_r5 = tool.parent / "out" / "r5"
    names = [a.name] if a.fb else ["arc-s3-G", "arc-s3-G-left", "arc-plus-G", "arc-plus-G-left"]
    bad_total = 0
    for name in names:
        board = "plus" if "-plus-" in name else "s3"
        ref = Image.open(out_r5 / f"{name}.png").convert("L")
        lay = json.loads((out_r5 / f"{name}.layout.json").read_text(encoding="utf-8"))
        W, H = ref.size
        hw, hh, host = read_pgm(Path(a.pgm) / f"{name}.pgm")
        if (hw, hh) != (W, H):
            raise SystemExit(f"{name}: host {hw}x{hh} vs mockup {W}x{H}")
        refp = ref.load()
        discs = [(it["center"][0], it["center"][1], it["d"] / 2.0) for it in lay["items"]]
        # The design's circles (arcmenu.py SPEC G: guide = track width, edge = 3) around the pivot and the keys.
        px, py = lay["pivot"]
        rm, band = lay["r_mid"], lay["band"]
        line = 3 if board == "plus" else 2
        rout = rm + band / 2.0
        pivot_r = (rm - line / 2.0, rm + line / 2.0, rout - 3, rout)
        exact = [(math.hypot(it["center"][0] - px, it["center"][1] - py),
                  math.atan2(it["center"][1] - py, it["center"][0] - px)) for it in lay["items"]]
        keyc = [(px + r * math.cos(t), py + r * math.sin(t)) for r, t in exact]
        # The layout rounds the key centres; the exact ones are on r_mid at the design angles.
        keyc = [(px + rm * math.cos(math.atan2(cy - py, cx - px)), py + rm * math.sin(math.atan2(cy - py, cx - px)))
                for cx, cy in keyc]
        d2 = lay["items"][0]["d"] / 2.0
        key_r = (d2, d2 + 2 * line)
        pet = lay["pet"]["box"]

        def edge_dist(x, y):
            cx, cy = x + 0.5, y + 0.5
            rp = math.hypot(cx - px, cy - py)
            best = min(abs(rp - r) for r in pivot_r)
            for kx, ky in keyc:
                rk = math.hypot(cx - kx, cy - ky)
                best = min(best, min(abs(rk - r) for r in key_r))
            return best

        def in_pet(x, y):
            return pet[0] - 8 <= x < pet[0] + pet[2] + 8 and pet[1] - 8 <= y < pet[1] + pet[3] + 8

        def in_disc(x, y):
            return any((x + 0.5 - cx) ** 2 + (y + 0.5 - cy) ** 2 <= r * r for cx, cy, r in discs)

        if a.fb:
            fw, fh, fb = read_pgm(a.fb)
            if (fw, fh) != (W, H):
                raise SystemExit(f"{a.fb}: {fw}x{fh} vs {W}x{H}")
            pic = lambda x, y: 255 if fb[y * W + x] >= 128 else 0  # noqa: E731
            mask = lambda x, y: host[y * W + x] != 128 or in_disc(x, y)  # noqa: E731
        else:
            page = reader.render(board, "base", 3)[0].to_1bit().convert("L").load()
            pic = lambda x, y: host[y * W + x] if host[y * W + x] != 128 else page[x, y]  # noqa: E731
            mask = lambda x, y: True  # noqa: E731
        diff = Image.new("RGB", (W, H), (255, 255, 255)) if a.diff else None
        dp = diff.load() if diff else None
        compared = bad = rounding = pet_bad = in_disc_bad = in_disc_n = 0
        box = None
        for y in range(H):
            for x in range(W):
                if not mask(x, y):
                    continue
                v, r = pic(x, y), refp[x, y]
                if in_disc(x, y):
                    in_disc_n += 1
                    if v != r:
                        in_disc_bad += 1
                        if dp:
                            dp[x, y] = (0, 0, 255)
                    continue
                compared += 1
                if v != r:
                    if in_pet(x, y):
                        pet_bad += 1
                    elif edge_dist(x, y) < 1.0:
                        rounding += 1
                        if dp:
                            dp[x, y] = (255, 160, 0)
                        continue
                    bad += 1
                    box = (min(box[0], x), min(box[1], y), max(box[2], x), max(box[3], y)) if box else (x, y, x, y)
                    if dp:
                        dp[x, y] = (255, 0, 0)
                elif dp and r == 0:
                    dp[x, y] = (160, 160, 160)
        what = "device frame" if a.fb else "host raster + page"
        print(f"{name} ({what}): {compared} pixels outside the discs: {rounding} edge rounding (< 1 px from a circle), "
              f"{bad} other differences ({pet_bad} in the pet)"
              + (f" (box {box})" if box else "")
              + f"; inside the discs {in_disc_bad} of {in_disc_n} differ"
              + (" (glyphs not drawn on the host)" if not a.fb else " (glyphs)"))
        bad_total += bad
        if diff:
            Path(a.diff).mkdir(parents=True, exist_ok=True)
            diff.save(Path(a.diff) / f"{name}-diff{'-fb' if a.fb else ''}.png")
    print("PASS" if bad_total == 0 else f"FAIL: {bad_total} pixels")
    return 1 if bad_total else 0


if __name__ == "__main__":
    sys.exit(main())
