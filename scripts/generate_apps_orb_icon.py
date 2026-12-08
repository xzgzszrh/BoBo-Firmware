"""Pre-render the Apps orb (src/components/icons/appsOrbIcon.h) from Lucide layout-grid.

Plain Python, no third-party packages. Each pixel's ink coverage is measured on a
16 x 16 grid of sample points (only pixels an edge crosses are sampled), so the
device just copies finished pixels:

    k*Ink    1 bpp: ink where coverage >= 50 %, for black-and-white frames
    k*Gray   2 bpp: nearest of four coverage levels (0 paper .. 3 ink), kept for
             gray frames

Ball: a solid black disc of the orb's diameter carrying the white 2 x 2 tile
glyph. Active (the Apps tab is open): the same ball plus a thin black ring on
the edge of the orb's touch circle, a white gap away from the ball.

The glyph keeps Lucide's proportions (two 9-unit tiles with a 2-unit gap) on
whole pixels, centered on the ball. The tile corner radius stays well above the
stroke, so the inner corners are round as well.

Usage: python scripts/generate_apps_orb_icon.py [--check] [--preview DIR]
"""

import argparse
from dataclasses import dataclass
from functools import lru_cache
import math
from pathlib import Path
import struct
import xml.etree.ElementTree as ET
import zlib

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "assets/icons/lucide/layout-grid.svg"
OUTPUT = ROOT / "src/components/icons/appsOrbIcon.h"
SUPERSAMPLE = 16
SAMPLES = SUPERSAMPLE * SUPERSAMPLE


@dataclass(frozen=True)
class Density:
    name: str
    diameter: int  # ball; MainTabBarHelper ORB_DIAMETER
    halo: int  # white margin around the ball; ORB_HALO
    active_gap: int  # extra touch margin while Apps is open; ORB_ACTIVE_GAP
    ring: int  # active ring stroke, inside the touch circle
    tile: int  # glyph tile edge
    tile_gap: int
    stroke: int  # glyph stroke
    radius: int  # glyph tile corner radius

    @property
    def active_size(self):
        return self.diameter + 2 * (self.halo + self.active_gap)

    @property
    def glyph_span(self):
        return 2 * self.tile + self.tile_gap


DENSITIES = (
    Density("S3", diameter=72, halo=3, active_gap=3, ring=2, tile=16, tile_gap=4, stroke=3, radius=5),
    # Prior Plus geometry scaled by 1.12 and rounded per field.
    Density("S31", diameter=101, halo=4, active_gap=4, ring=3, tile=22, tile_gap=7, stroke=4, radius=7),
)


def load_geometry(path=SOURCE):
    """Lucide tiles as outer bounds: (x, y, width, height, radius) in 24 units, plus the stroke."""
    svg = ET.parse(path).getroot()
    if svg.get("viewBox") != "0 0 24 24" or svg.get("fill") != "none":
        raise ValueError("Expected the pinned 24-unit outline icon")
    stroke = int(svg.attrib["stroke-width"])
    if stroke != 2:
        raise ValueError("Unexpected stroke width")
    rects = []
    for element in svg:
        if element.tag != "{http://www.w3.org/2000/svg}rect":
            raise ValueError("Only rounded rectangles are supported")
        x, y, width, height, radius = (int(element.attrib[key]) for key in ("x", "y", "width", "height", "rx"))
        # SVG strokes straddle the path; take the outer edge of the stroke.
        rects.append((x - stroke // 2, y - stroke // 2, width + stroke, height + stroke, radius + stroke // 2))
    if len(rects) != 4:
        raise ValueError("Expected four layout-grid tiles")
    return stroke, rects


def lucide_layout():
    """(tile, gap) of the pinned 2 x 2 grid, in 24 units."""
    _, rects = load_geometry()
    xs = sorted({x for x, _, _, _, _ in rects})
    tile = rects[0][2]
    if len(xs) != 2 or any((w, h) != (tile, tile) for _, _, w, h, _ in rects):
        raise ValueError("Expected a 2 x 2 grid of equal square tiles")
    return tile, xs[1] - (xs[0] + tile)


def disc(cx, cy, r):
    """Exact signed distance to a disc (negative inside)."""
    return lambda x, y: math.hypot(x - cx, y - cy) - r


def rounded_square(cx, cy, half, r):
    """Exact signed distance to an axis-aligned square with round corners."""

    def distance(x, y):
        qx = abs(x - cx) - half + r
        qy = abs(y - cy) - half + r
        return math.hypot(max(qx, 0.0), max(qy, 0.0)) + min(max(qx, qy), 0.0) - r

    return distance


def scene(density, active):
    """Canvas size, primitive distance functions and the ink rule over their insides."""
    d = density
    size = d.active_size if active else d.diameter
    c = size / 2
    shapes = [disc(c, c, d.diameter / 2)]
    start = c - d.glyph_span / 2
    for row in range(2):
        for col in range(2):
            tx = start + col * (d.tile + d.tile_gap) + d.tile / 2
            ty = start + row * (d.tile + d.tile_gap) + d.tile / 2
            shapes.append(rounded_square(tx, ty, d.tile / 2, d.radius))
            shapes.append(rounded_square(tx, ty, d.tile / 2 - d.stroke, d.radius - d.stroke))
    if active:
        shapes.append(disc(c, c, size / 2))
        shapes.append(disc(c, c, size / 2 - d.ring))

    def ink(inside):
        glyph = any(inside[1 + 2 * i] and not inside[2 + 2 * i] for i in range(4))
        ring = active and inside[9] and not inside[10]
        return (inside[0] and not glyph) or ring

    return size, shapes, ink


HALF_DIAGONAL = math.sqrt(0.5)
OFFSETS = [(i + 0.5) / SUPERSAMPLE for i in range(SUPERSAMPLE)]


@lru_cache(maxsize=None)
def coverage(density, active):
    """Inked sample count (0..SAMPLES) per pixel, row-major."""
    size, shapes, ink = scene(density, active)
    rows = []
    for py in range(size):
        row = []
        for px in range(size):
            center = [shape(px + 0.5, py + 0.5) for shape in shapes]
            inside = [value < 0 for value in center]
            # Exact distances: a boundary farther than half the pixel diagonal misses the pixel.
            near = [i for i, value in enumerate(center) if abs(value) <= HALF_DIAGONAL]
            if not near:
                row.append(SAMPLES if ink(inside) else 0)
                continue
            hits = 0
            for oy in OFFSETS:
                for ox in OFFSETS:
                    for i in near:
                        inside[i] = shapes[i](px + ox, py + oy) < 0
                    hits += ink(inside)
            row.append(hits)
        rows.append(tuple(row))
    return tuple(rows)


def ink_rows(density, active):
    """1 bpp decision per pixel: coverage >= 50 %."""
    return [[count * 2 >= SAMPLES for count in row] for row in coverage(density, active)]


def gray_rows(density, active):
    """Nearest of four coverage levels; level >= 2 matches the 1 bpp ink."""
    return [[(count * 3 + SAMPLES // 2) // SAMPLES for count in row] for row in coverage(density, active)]


def pack_ink(rows):
    data = bytearray()
    for row in rows:
        for x in range(0, len(row), 8):
            data.append(sum(0x80 >> k for k, bit in enumerate(row[x:x + 8]) if bit))
    return bytes(data)


def pack_gray(rows):
    data = bytearray()
    for row in rows:
        for x in range(0, len(row), 4):
            data.append(sum(level << (6 - 2 * k) for k, level in enumerate(row[x:x + 4])))
    return bytes(data)


BYTES_PER_LINE = 19  # what clang-format packs into the 120-column limit, so the header stays formatted


def c_array(name, data):
    items = [f"0x{b:02X}" for b in data]
    lines = [", ".join(items[i:i + BYTES_PER_LINE]) for i in range(0, len(items), BYTES_PER_LINE)]
    return f"inline constexpr uint8_t {name}[] = {{\n    " + ",\n    ".join(lines) + "};\n"


def density_block(d):
    parts = [
        f"inline constexpr int kDiameter = {d.diameter};\n"
        f"inline constexpr int kHalo = {d.halo};\n"
        f"inline constexpr int kActiveGap = {d.active_gap};\n"
        f"inline constexpr int kBallSize = {d.diameter};\n"
        f"inline constexpr int kActiveSize = {d.active_size};\n"
    ]
    for state, active in (("Ball", False), ("Active", True)):
        parts.append(c_array(f"k{state}Ink", pack_ink(ink_rows(d, active))))
    for state, active in (("Ball", False), ("Active", True)):
        parts.append(c_array(f"k{state}Gray", pack_gray(gray_rows(d, active))))
    return "".join(parts)


def render_header():
    s3, s31 = DENSITIES
    return (
        "#pragma once\n\n"
        "// Generated by scripts/generate_apps_orb_icon.py; edit the script, not this file.\n"
        "// Apps orb pre-rendered from Lucide 0.468.0 layout-grid (ISC license, assets/icons/lucide/).\n"
        "// Ball: black disc with the white tile glyph, kBallSize square. Active: the ball plus the\n"
        "// selected ring on the edge of the touch circle, kActiveSize square. Both center on the orb.\n"
        "// k*Ink: 1 bpp, row-major, (size + 7) / 8 bytes per row, most significant bit first, 1 = ink\n"
        "// (>= 50 % coverage); draw with GfxRenderer::drawInkMask() over a white footprint disc.\n"
        "// k*Gray: 2 bpp coverage levels (0 paper .. 3 ink), (size + 3) / 4 bytes per row, first\n"
        "// pixel in the high bits; for gray frames.\n"
        "#include <cstdint>\n\n"
        "namespace apps_orb_icon {\n"
        "#if defined(FREEINK_DEVICE_METALIO_EINK4PLUS) && FREEINK_DEVICE_METALIO_EINK4PLUS\n"
        + density_block(s31)
        + "#else\n"
        + density_block(s3)
        + "#endif\n"
        "}  // namespace apps_orb_icon\n"
    )


def write_png(path, rows):
    """8-bit grayscale PNG without Pillow."""

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)

    raw = b"".join(b"\x00" + bytes(row) for row in rows)
    header = struct.pack(">IIBBBBB", len(rows[0]), len(rows), 8, 0, 0, 0, 0)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw, 9))
                     + chunk(b"IEND", b""))


GRAY_SHADES = (255, 170, 85, 0)


def preview_panels(d):
    """[1 bpp ball, 1 bpp active, 2 bpp ball, 2 bpp active] as 8-bit rows on the active canvas."""
    size = d.active_size
    panels = []
    for gray in (False, True):
        for active in (False, True):
            rows = gray_rows(d, active) if gray else ink_rows(d, active)
            offset = (size - len(rows)) // 2
            canvas = [[255] * size for _ in range(size)]
            for y, row in enumerate(rows):
                for x, value in enumerate(row):
                    canvas[y + offset][x + offset] = GRAY_SHADES[value] if gray else (0 if value else 255)
            panels.append(canvas)
    return panels


def write_preview(directory, scale=4, pad=6, gutter=8):
    directory.mkdir(parents=True, exist_ok=True)
    written = []
    for d in DENSITIES:
        panels = preview_panels(d)
        tile = (d.active_size + 2 * pad) * scale
        width = len(panels) * tile + (len(panels) + 1) * gutter
        height = tile + 2 * gutter
        image = [bytearray([200]) * width for _ in range(height)]
        for index, panel in enumerate(panels):
            left = gutter + index * (tile + gutter)
            for y in range(tile):
                image[gutter + y][left:left + tile] = bytes([255]) * tile
            for y, row in enumerate(panel):
                for x, value in enumerate(row):
                    if value == 255:
                        continue
                    px = left + (x + pad) * scale
                    for sy in range(scale):
                        image[gutter + (y + pad) * scale + sy][px:px + scale] = bytes([value]) * scale
        path = directory / f"apps-orb-new-{d.name.lower()}-x{scale}.png"
        write_png(path, image)
        written.append(path)
    return written


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true", help="Check without writing")
    parser.add_argument("--preview", type=Path, metavar="DIR",
                        help="Also write 4x PNGs: 1 bpp ball/active, then 2 bpp ball/active")
    args = parser.parse_args()
    text = render_header()
    if args.check:
        if not OUTPUT.exists() or OUTPUT.read_text(encoding="utf-8") != text:
            raise SystemExit("appsOrbIcon.h is stale; run scripts/generate_apps_orb_icon.py")
        print("Apps orb bitmaps are current")
    else:
        OUTPUT.write_text(text, encoding="utf-8", newline="\n")
        print(f"Wrote {OUTPUT.relative_to(ROOT)}")
    if args.preview:
        for path in write_preview(args.preview):
            print(f"Wrote {path}")


if __name__ == "__main__":
    main()
