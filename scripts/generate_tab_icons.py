"""Render the bottom tab bar icons (src/components/icons/tabIcons.h).

Each icon is drawn as vector shapes on a supersampled canvas and box-filtered
down to 40 x 40 on S3 and 45 x 45 on the Plus. The filtered coverage is then quantized to four levels here,
so the device only has to plot pre-filtered pixels (anti-aliasing is done at
build time):

    0  paper        nothing drawn
    1  light gray   about 25 % ink; left as paper on black-and-white frames
    2  dark gray    about 50 % ink; drawn as ink on black-and-white frames
    3  ink          solid

Output: 2 bits per pixel, row-major, upright, four pixels per byte with the
first pixel in the high bits. GfxRenderer::drawIconGray() plots them.

Line variants mark inactive tabs, Solid variants the active one; both share
one silhouette.

Usage: python scripts/generate_tab_icons.py [--preview]
"""
import math
import sys
from pathlib import Path

from PIL import Image, ImageDraw

# Shapes are designed on a 40-unit grid; only the Plus output is enlarged.
DESIGN = 40
S3_SIZE = 40
PLUS_SIZE = 45
SUPERSAMPLE = 16
STROKE = 2
INK = 0
PAPER = 255

# Coverage thresholds between the four levels. Black-and-white frames ink
# levels 2 and 3, i.e. pixels at least 37 % covered.
LEVEL_EDGES = (0.10, 0.37, 0.72)

ROOT = Path(__file__).resolve().parents[1]
OUTPUT = ROOT / 'src' / 'components' / 'icons' / 'tabIcons.h'


class Canvas:
    """Draws in icon pixel units; [x0, x1) spans cover whole pixels."""

    def __init__(self, size):
        self.size = size
        self.image = Image.new('L', (size * SUPERSAMPLE, size * SUPERSAMPLE), PAPER)
        self.draw = ImageDraw.Draw(self.image)
        self.scale = size * SUPERSAMPLE / DESIGN

    def _box(self, x0, y0, x1, y1):
        s = self.scale
        return (round(x0 * s), round(y0 * s), round(x1 * s) - 1, round(y1 * s) - 1)

    def rect(self, x0, y0, x1, y1, fill=INK):
        self.draw.rectangle(self._box(x0, y0, x1, y1), fill=fill)

    def rounded_rect(self, x0, y0, x1, y1, radius, fill=INK):
        self.draw.rounded_rectangle(self._box(x0, y0, x1, y1), radius=round(radius * self.scale), fill=fill)

    def ellipse(self, x0, y0, x1, y1, fill=INK):
        self.draw.ellipse(self._box(x0, y0, x1, y1), fill=fill)

    def disk(self, cx, cy, r, fill=INK):
        self.ellipse(cx - r, cy - r, cx + r, cy + r, fill)

    def polygon(self, points, fill=INK):
        self.draw.polygon([(x * self.scale, y * self.scale) for x, y in points], fill=fill)

    def bar(self, start, end, width, fill=INK):
        """Straight bar with a round cap at `end`."""
        (sx, sy), (ex, ey) = start, end
        length = math.hypot(ex - sx, ey - sy)
        nx, ny = -(ey - sy) / length * width / 2, (ex - sx) / length * width / 2
        self.polygon([(sx + nx, sy + ny), (ex + nx, ey + ny), (ex - nx, ey - ny), (sx - nx, sy - ny)], fill)
        self.disk(ex, ey, width / 2, fill)

    def outlined(self, points, fill, stroke=STROKE):
        """Filled polygon with its inside cleared, leaving a `stroke`-wide outline."""
        self.polygon(points, fill)
        cx = sum(x for x, _ in points) / len(points)
        cy = sum(y for _, y in points) / len(points)
        # Shrink toward the centroid by the stroke width (approximate inset).
        width = max(max(x for x, _ in points) - min(x for x, _ in points), 1e-6)
        k = max(0.0, 1 - 2 * stroke / width)
        inner = [(cx + (x - cx) * k, cy + (y - cy) * k) for x, y in points]
        self.polygon(inner, INK if fill == PAPER else PAPER)

    def raster(self):
        """Box-filtered output-size 'L' image; PAPER = no ink, INK = full ink."""
        return self.image.resize((self.size, self.size), Image.Resampling.BOX)


def level_of(value):
    """Quantize one filtered pixel to 0..3 by its ink coverage."""
    coverage = (PAPER - value) / (PAPER - INK)
    if coverage < LEVEL_EDGES[0]:
        return 0
    if coverage < LEVEL_EDGES[1]:
        return 1
    if coverage < LEVEL_EDGES[2]:
        return 2
    return 3


def rotated_rect(pivot, width, height, degrees):
    """Corners of a width x height rectangle standing on `pivot` (its bottom-left
    corner), tipped `degrees` counterclockwise so its top leans left."""
    t = math.radians(degrees)
    rx, ry = math.cos(t), -math.sin(t)  # along the bottom edge
    ux, uy = -math.sin(t), -math.cos(t)  # up the spine
    px, py = pivot
    bl = (px, py)
    br = (px + width * rx, py + width * ry)
    tr = (br[0] + height * ux, br[1] + height * uy)
    tl = (px + height * ux, py + height * uy)
    return [bl, br, tr, tl], (rx, ry), (ux, uy)


# Recent: a book with a notched bookmark ribbon and a page block at the foot.
BOOK = (6, 4, 34, 36)
BOOK_RADIUS = 4
RIBBON = [(14, 5), (26, 5), (26, 19), (20, 15), (14, 19)]
PAGE_LINE = (8, 29, 32, 31)


def recent(solid, size):
    c = Canvas(size)
    x0, y0, x1, y1 = BOOK
    c.rounded_rect(x0, y0, x1, y1, BOOK_RADIUS)
    if solid:
        c.polygon([(x, max(y, y0 + STROKE)) for x, y in RIBBON], PAPER)
        c.rect(*PAGE_LINE, fill=PAPER)
    else:
        c.rounded_rect(x0 + STROKE, y0 + STROKE, x1 - STROKE, y1 - STROKE, BOOK_RADIUS - STROKE, PAPER)
        c.polygon(RIBBON)
        c.rect(*PAGE_LINE)
    return c.raster()


# Shelf: an upright book beside one leaning on it, both on a shelf board.
SHELF = (4, 34, 36, 36)
UPRIGHT = (5, 4, 17, 34)
UPRIGHT_RADIUS = 3
SPINE = (9, 9, 11, 30)
LEANING_PIVOT = (26, 34)
LEANING_SIZE = (10.5, 27.5)
LEANING_DEGREES = 17


def shelf(solid, size):
    c = Canvas(size)
    c.rect(*SHELF)
    x0, y0, x1, y1 = UPRIGHT
    c.rounded_rect(x0, y0, x1, y1, UPRIGHT_RADIUS)
    if solid:
        c.rect(*SPINE, fill=PAPER)
    else:
        c.rounded_rect(x0 + STROKE, y0 + STROKE, x1 - STROKE, y1 - STROKE, UPRIGHT_RADIUS - STROKE, PAPER)
        c.rect(*SPINE)
    width, height = LEANING_SIZE
    outer, (rx, ry), (ux, uy) = rotated_rect(LEANING_PIVOT, width, height, LEANING_DEGREES)
    c.polygon(outer)
    if not solid:
        px, py = LEANING_PIVOT
        inner_pivot = (px + STROKE * (rx + ux), py + STROKE * (ry + uy))
        inner, _, _ = rotated_rect(inner_pivot, width - 2 * STROKE, height - 2 * STROKE, LEANING_DEGREES)
        c.polygon(inner, PAPER)
    return c.raster()


# Tasks: a rounded check box with a tick, the to-do list's own mark.
TASK_BOX = (6, 6, 34, 34)
TASK_RADIUS = 7
TICK = ((12.5, 20.5), (17.5, 25.5), (27.5, 14.5))
TICK_WIDTH = 3


def tasks(solid, size):
    c = Canvas(size)
    x0, y0, x1, y1 = TASK_BOX
    c.rounded_rect(x0, y0, x1, y1, TASK_RADIUS)
    if not solid:
        c.rounded_rect(x0 + STROKE, y0 + STROKE, x1 - STROKE, y1 - STROKE, TASK_RADIUS - STROKE, PAPER)
    ink = PAPER if solid else INK
    start, corner, end = TICK
    c.disk(start[0], start[1], TICK_WIDTH / 2, ink)
    c.bar(start, corner, TICK_WIDTH, ink)
    c.bar(corner, end, TICK_WIDTH, ink)
    return c.raster()


# Apps: a 2x2 grid of rounded tiles, the launcher's own layout (origin, tile,
# gap, radius in icon pixels).
APPS_LAYOUT = (5, 13, 4, 3.5)


def apps(solid, size):
    c = Canvas(size)
    origin, tile, gap, radius = APPS_LAYOUT
    for row in range(2):
        for col in range(2):
            x = origin + col * (tile + gap)
            y = origin + row * (tile + gap)
            c.rounded_rect(x, y, x + tile, y + tile, radius)
            if not solid:
                c.rounded_rect(x + STROKE, y + STROKE, x + tile - STROKE, y + tile - STROKE, radius - 2, PAPER)
    return c.raster()


# Me: head and shoulders standing on a flat base line.
HEAD = (20, 13, 7)
TORSO_CENTER = (20, 34)
TORSO_RADII = (14, 12)


def me(solid, size):
    c = Canvas(size)
    hx, hy, hr = HEAD
    c.disk(hx, hy, hr)
    if not solid:
        c.disk(hx, hy, hr - STROKE, PAPER)
    tx, ty = TORSO_CENTER
    rx, ry = TORSO_RADII
    c.ellipse(tx - rx, ty - ry, tx + rx, ty + ry)
    if not solid:
        c.ellipse(tx - rx + STROKE, ty - ry + STROKE, tx + rx - STROKE, ty + ry - STROKE, PAPER)
    c.rect(0, ty, DESIGN, DESIGN, PAPER)
    c.rect(tx - rx, ty - STROKE, tx + rx, ty)
    return c.raster()


# Discover: a compass ring with a needle pointing up-right. The north half of
# the needle is filled, the south half outlined.
COMPASS_CENTER = (20, 20)
COMPASS_RADIUS = 17
NEEDLE_LENGTH = 10.5
NEEDLE_HALF = 3.6


def discover(solid, size):
    c = Canvas(size)
    cx, cy = COMPASS_CENTER
    if solid:
        c.disk(cx, cy, COMPASS_RADIUS)
    else:
        c.disk(cx, cy, COMPASS_RADIUS)
        c.disk(cx, cy, COMPASS_RADIUS - STROKE, PAPER)
    needle = PAPER if solid else INK
    s = math.sqrt(0.5)
    dx, dy = s, -s  # up-right
    px, py = s, s  # across the needle
    tip = (cx + dx * NEEDLE_LENGTH, cy + dy * NEEDLE_LENGTH)
    tail = (cx - dx * NEEDLE_LENGTH, cy - dy * NEEDLE_LENGTH)
    left = (cx + px * NEEDLE_HALF, cy + py * NEEDLE_HALF)
    right = (cx - px * NEEDLE_HALF, cy - py * NEEDLE_HALF)
    c.polygon([tip, left, right], needle)
    c.outlined([tail, left, right], needle)
    return c.raster()


ICONS = (
    ('TabRecentLineIcon', recent, False),
    ('TabRecentSolidIcon', recent, True),
    ('TabShelfLineIcon', shelf, False),
    ('TabShelfSolidIcon', shelf, True),
    ('TabTasksLineIcon', tasks, False),
    ('TabTasksSolidIcon', tasks, True),
    ('TabAppsLineIcon', apps, False),
    ('TabAppsSolidIcon', apps, True),
    ('TabMeLineIcon', me, False),
    ('TabMeSolidIcon', me, True),
    ('TabDiscoverLineIcon', discover, False),
    ('TabDiscoverSolidIcon', discover, True),
)


def pack(image):
    """Four pixels per byte, first pixel in the high bits, rows not rotated."""
    pixels = image.load()
    data = []
    width, height = image.size
    for y in range(height):
        for x in range(0, width, 4):
            byte = 0
            for k in range(min(4, width - x)):
                byte |= level_of(pixels[x + k, y]) << (6 - 2 * k)
            data.append(byte)
    return data


def c_array(name, data):
    rows = [', '.join(f'0x{b:02X}' for b in data[i:i + 16]) for i in range(0, len(data), 16)]
    body = ',\n    '.join(rows)
    return f'static const uint8_t {name}[] = {{\n    {body}\n}};\n'


GLYPHS = ' .:+#'


def preview(name, image):
    pixels = image.load()
    print(name)
    width, height = image.size
    for y in range(height):
        print(''.join(GLYPHS[level_of(pixels[x, y])] for x in range(width)))
    print()


def density_block(size, show):
    parts = [f'constexpr int TAB_ICON_PX = {size};\n']
    for name, render, solid in ICONS:
        image = render(solid, size)
        if show:
            preview(f'{name} {size}', image)
        parts.append(c_array(name, pack(image)))
    return '\n'.join(parts)


def main():
    show = '--preview' in sys.argv[1:]
    text = ('#pragma once\n\n'
            '// Generated by scripts/generate_tab_icons.py; edit the script, not this file.\n'
            '// Tab icons anti-aliased to four gray levels: 2 bits per pixel, row-major,\n'
            '// four pixels per byte with the first pixel in the high bits. Right padding is paper.\n'
            '// Draw with GfxRenderer::drawIconGray().\n'
            '#include <cstdint>\n\n'
            '#if defined(FREEINK_DEVICE_METALIO_EINK4PLUS) && FREEINK_DEVICE_METALIO_EINK4PLUS\n'
            + density_block(PLUS_SIZE, show)
            + '#else\n'
            + density_block(S3_SIZE, show)
            + '#endif\n')
    OUTPUT.write_text(text, encoding='utf-8', newline='\n')
    print(f'Wrote {OUTPUT.relative_to(ROOT)} ({len(ICONS)} icons, {PLUS_SIZE}/{S3_SIZE} px, 2 bpp)')


if __name__ == '__main__':
    main()
