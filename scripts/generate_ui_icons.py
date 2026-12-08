"""Regenerate the Plus-only branches of the built-in UI bitmap headers.

Lucide SVGs use the SDK's packing and optical-center calculation. Hand-drawn
icons scale from their checked-in masters. Existing non-Plus branches are
left verbatim. Size suffixes such as `_40` are stable API names, not sizes.

SVGs rasterize through rsvg-convert or resvg-py. When the nested Lucide checkout
is unavailable, pass --bitmap-ref=<pre-scale git revision> to scale its old
Plus bitmaps for missing SVGs; SVGs that are present still take precedence.

Usage: python scripts/generate_ui_icons.py [--preview] [--panels] [--bitmap-ref=REV]
"""
import importlib.util
import io
import os
import re
import shutil
import subprocess
import sys
import tempfile
from functools import lru_cache
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
ICONS = ROOT / 'src' / 'components' / 'icons'
ICON_TOOLS = ROOT / 'freeink-sdk' / 'libs' / 'assets' / 'Icons'
LUCIDE = ICON_TOOLS / 'lucide' / 'icons'

LIST_SIZES = (30, 40)
HEADER_SIZES = (40,)
CUSTOM_SIZES = (30, 40)
CHECKBOX_SIZE = 40
SEARCH_SIZE = 40
LEGACY_SIZE = 40
MASTER_SIZE = 32
COLUMN_LIMIT = 120

_spec = importlib.util.spec_from_file_location('gen_icons', ICON_TOOLS / 'tools' / 'gen_icons.py')
gen_icons = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(gen_icons)
USE_RSVG = shutil.which('rsvg-convert') is not None
PREVIEW = '--preview' in sys.argv[1:]
BITMAP_REF = next((arg.split('=', 1)[1] for arg in sys.argv[1:] if arg.startswith('--bitmap-ref=')), None)
PLUS_GUARD = '#if defined(FREEINK_DEVICE_METALIO_EINK4PLUS) && FREEINK_DEVICE_METALIO_EINK4PLUS\n'


def plus_px(prior):
    return (prior * 112 + 50) // 100

# Legacy drawIcon headers rendered from Lucide: (file, symbol, lucide name, luminance threshold).
# Threshold 60 keeps the home-menu set at the thinner stroke weight it was tuned for.
LEGACY_LUCIDE = (
    ('book.h', 'BookIcon', 'book', 60),
    ('recent.h', 'RecentIcon', 'book-marked', 60),
    ('library.h', 'LibraryIcon', 'library-big', 60),
    ('settings2.h', 'Settings2Icon', 'settings-2', 60),
    ('transfer.h', 'TransferIcon', 'send-horizontal', 60),
    ('wifi.h', 'WifiIcon', 'wifi', 60),
    ('hotspot.h', 'HotspotIcon', 'radio', 60),
    ('folder.h', 'FolderIcon', 'folder', 60),
    ('blocks.h', 'BlocksIcon', 'blocks', 60),
    ('refresh.h', 'RefreshIcon', 'refresh-cw', 110),
)

# Density-split freeink::Icon headers: (file, symbol prefix, (Plus px, S3 px), what they are for,
# ((identifier, lucide name), ...)). Symbols are icon_<prefix>_<identifier> on both screens.
# A glyph may carry its own (Plus px, S3 px) and FILLED (the stock SVG with fill="currentColor"
# on the root, stroke kept: solid media glyphs) after the Lucide name.
FILLED = 'filled'
PANEL_SETS = (
    # Control center v7 (sizes and names from the design round 4 mockup's icon
    # generator, which renders the same Lucide SVGs).
    ('controlCenterIcons.h', 'cc', (40, 30), 'The control center (ControlCenterUi): header, wide tiles, round keys,\n'
     '// sliders, now-playing card and notice.',
     (('h_settings', 'settings', (32, 26)), ('w_wifi', 'wifi', (32, 26)), ('w_wifi_off', 'wifi-off', (32, 26)),
      ('w_headphones', 'headphones', (32, 26)), ('r_saver', 'leaf'), ('r_night', 'moon'), ('r_touch', 'pointer'),
      ('r_rotate', 'rotate-ccw-square'), ('q_refresh', 'refresh-cw'), ('brightness', 'sun', (28, 22)),
      ('warmth', 'thermometer-sun', (28, 22)), ('speaker', 'volume-2', (28, 22)), ('speaker_off', 'volume-x', (28, 22)),
      ('headphones', 'headphones', (28, 22)), ('src_music', 'static/music', (52, 40)),
      ('src_radio', 'radio', (52, 40)), ('src_podcast', 'static/podcast', (52, 40)),
      ('n_music', 'static/music', (24, 20)), ('n_radio', 'radio', (24, 20)), ('n_podcast', 'static/podcast', (24, 20)),
      ('n_head', 'headphones', (22, 18)), ('n_speaker', 'volume-2', (22, 18)),
      ('play_l', 'play', (36, 28), FILLED), ('pause_l', 'pause', (36, 28), FILLED),
      ('prev_l', 'skip-back', (40, 30), FILLED), ('next_l', 'skip-forward', (40, 30), FILLED),
      ('back_l', 'rotate-ccw', (52, 40)), ('fwd_l', 'rotate-cw', (52, 40)), ('alert', 'circle-alert', (24, 20)),
      ('chevron', 'chevron-right', (24, 20)))),
    ('weReadMeIcons.h', 'wrme', (36, 28), 'Row icons of 微信读书 › 我 (WeReadMeActivity), drawn without a ring.',
     (('account', 'circle-user-round'), ('stats', 'chart-column'), ('reading', 'book-open'),
      ('storage', 'hard-drive-download'), ('sync', 'refresh-cw'), ('home', 'house'))),
    ('bluetoothIcons.h', 'bt', (30, 24), "The header's Bluetooth glyphs: a headset connected, the speaker mode (BaseTheme).",
     (('headset', 'headphones'), ('speaker', 'speaker'))),
    ('bluetoothSceneIcons.h', 'btscene', (168, 128), 'The speaker scene (BluetoothSpeakerActivity).',
     (('speaker', 'speaker'),)),
)

# Hand-drawn 32x32 masters in stored drawIcon layout (rotated, MSB-first, bit 1 = white).
MASTERS = {
    'AvatarIcon': (
        'FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF9000000787FFFFF7E7FFFFF7B7FFFFF7'
        'E7F7FFF7E7EBFFF7F7E3FFF7D7E3FFF7B7EBFDF7D7F7FAF7D7FFBAF7E7FFFAF7'
        'C7FFFAF7F7FFBAF7A7F7FAF7B7EBFDF7F7E3FFF7F7E3FFF7D7EBFFF7E7F7FFF7'
        '87FFFFF7D7FFFFF7A7FFFFF780000007FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF'),
    'CoverIcon': (
        'FF00001FFF00001FFFFFFE1FE000021FE000031FE000031FF000011FF000011F'
        'F000019FF800009FF80000DFFC00006FFE00003FFF00001FFF80000FFFFFFFFF'
        'FFFFFFFFFF80000FFF00001FFE00003FFC00006FF80000DFF800009FF000019F'
        'F000011FE000011FE000031FE000021FE000021FFFFFFE1FFF00001FFF00001F'),
    'BookmarkIcon': (
        'FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFC0000003800000010000000000000000'
        '00000000000000000000000100000003000000070000000F0000001F0000003F'
        '0000003F0000001F0000000F0000000700000003000000010000000000000000'
        '000000000000000080000001C0000003FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF'),
}

# Reader status-bar bookmark: unrotated, bit 1 = ink. A ribbon with a V notch;
# BaseTheme crops BOOKMARK_STATUS_CROP rows off the top when drawing it.
BOOKMARK_STATUS_SIZE = 20
BOOKMARK_STATUS_RIBBON = (5, 16)  # [x0, x1) columns
BOOKMARK_STATUS_NOTCH_TOP = 14
BOOKMARK_STATUS_NOTCH_ROWS = 5


def rasterize(svg_text, px):
    """Grayscale render composited on white, as gen_icons.rasterize does."""
    if USE_RSVG:
        fd, path = tempfile.mkstemp(suffix='.svg')
        try:
            with os.fdopen(fd, 'w', encoding='utf-8') as f:
                f.write(svg_text)
            return gen_icons.rasterize(path, px)
        finally:
            os.remove(path)
    import resvg_py

    png = resvg_py.svg_to_bytes(svg_string=svg_text, width=px, height=px)
    img = Image.open(io.BytesIO(bytes(png))).convert('RGBA')
    bg = Image.new('RGBA', img.size, (255, 255, 255, 255))
    bg.paste(img, mask=img.split()[3])
    return bg.convert('L')


def lucide_svg(name):
    # 'static/<name>': a newer Lucide drawing kept in src/components/icons/lucide-static (see SOURCE.txt there).
    if name.startswith('static/'):
        return (ICONS / 'lucide-static' / f'{name[7:]}.svg').read_text(encoding='utf-8')
    return (LUCIDE / f'{name}.svg').read_text(encoding='utf-8')


def ink_grid(img, threshold):
    pix = img.load()
    w, h = img.size
    return [[pix[x, y] < threshold for x in range(w)] for y in range(h)]


def pack_grid(grid, ink_bit=0):
    data = []
    for row in grid:
        for xb in range(0, len(row), 8):
            byte = 0
            for b in range(8):
                x = xb + b
                ink = x < len(row) and row[x]
                bit = (1 if ink else 0) if ink_bit == 1 else (0 if ink else 1)
                byte |= bit << (7 - b)
            data.append(byte)
    return data


def unpack_grid(data, size):
    rb = (size + 7) // 8
    return [[((data[y * rb + (x >> 3)] >> (7 - (x & 7))) & 1) == 0 for x in range(size)] for y in range(size)]


def rotate_ccw(screen):
    """Screen grid -> stored drawIcon grid (stored row r, col c lands on screen x = size-1-r, y = c)."""
    n = len(screen)
    return [[screen[c][n - 1 - r] for c in range(n)] for r in range(n)]


def unrotate(stored):
    n = len(stored)
    return [[stored[n - 1 - x][y] for x in range(n)] for y in range(n)]


def area_scale(grid, size):
    """Resample a bitmap by exact area coverage; a destination pixel inks when more than half covered."""
    src = len(grid)
    ss = src * size // _gcd(src, size)
    s_cell, d_cell = ss // src, ss // size
    out = []
    for dy in range(size):
        row = []
        for dx in range(size):
            count = 0
            for sy in range(dy * d_cell, (dy + 1) * d_cell):
                g = grid[sy // s_cell]
                for sx in range(dx * d_cell, (dx + 1) * d_cell):
                    count += g[sx // s_cell]
            row.append(count * 2 > d_cell * d_cell)
        out.append(row)
    return out


def _gcd(a, b):
    while b:
        a, b = b, a % b
    return a


def c_array(prefix, data):
    """Braced byte list laid out the way clang-format (ColumnLimit 120) packs it."""
    items = [f'0x{b:02X}' for b in data]
    n = len(items)

    def layout(width):
        cols = max(1, (width + 1) // 6)
        lines = -(-n // cols)
        while cols > 1 and -(-n // (cols - 1)) == lines:
            cols -= 1
        return cols, lines

    aligned_cols, aligned_lines = layout(COLUMN_LIMIT - len(prefix))
    broken_cols, broken_lines = layout(COLUMN_LIMIT - 4)
    if aligned_lines <= broken_lines + 1:
        rows = [', '.join(items[i:i + aligned_cols]) for i in range(0, n, aligned_cols)]
        return prefix + (',\n' + ' ' * len(prefix)).join(rows) + '};'
    rows = [', '.join(items[i:i + broken_cols]) for i in range(0, n, broken_cols)]
    return prefix + '\n    ' + ',\n    '.join(rows) + '};'


def preview(name, grid):
    if PREVIEW:
        print(name)
        for row in grid:
            print(''.join('#' if v else '.' for v in row))
        print()


def icon_struct(lines, arr, sym, px, center, qualifier='const'):
    lines.append(c_array(f'static {qualifier} uint8_t {arr}[] = {{', DATA[arr]))
    lines.append(f'static {qualifier} freeink::Icon {sym} = {{{px}, {px}, {center}, {arr}}};')


DATA = {}
STATS = {}


def replace_plus(file, lines, comment_update=None):
    """Only replace the first (Plus) branch; leave the existing lower-density source untouched."""
    path = ICONS / file
    original = path.read_text(encoding='utf-8')
    preamble, guard, branches = original.partition(PLUS_GUARD)
    _, otherwise, s3 = branches.partition('#else\n')
    if not (guard and otherwise):
        raise ValueError(f'{file}: expected a Plus branch followed by an S3 branch')
    if comment_update:
        before, after = comment_update
        if before in preamble:
            preamble = preamble.replace(before, after, 1)
        elif after not in preamble:
            raise ValueError(f'{file}: expected size comment not found')
    text = preamble + guard + '\n'.join(lines).rstrip() + '\n' + otherwise + s3
    if text != original:
        path.write_text(text, encoding='utf-8', newline='\n')
    STATS[file] = sum(len(DATA[k]) for k in DATA if k.startswith(file + ':'))


def add(file, arr, data):
    DATA[arr] = data
    DATA[f'{file}:{arr}'] = data


@lru_cache(maxsize=None)
def baseline_plus(file):
    relative = (ICONS / file).relative_to(ROOT).as_posix()
    text = subprocess.check_output(['git', 'show', f'{BITMAP_REF}:{relative}'], cwd=ROOT).decode('utf-8')
    return text.split(PLUS_GUARD, 1)[1].split('#else\n', 1)[0]


def scaled_bitmap(file, arr, prior, px):
    """Resample an old 1-bpp Plus bitmap, preserving the full canvas and padding convention."""
    match = re.search(rf'\b{re.escape(arr)}\[\] = \{{([^}}]*)\}};', baseline_plus(file))
    if not match:
        raise ValueError(f'{file}: {arr} not found at {BITMAP_REF}')
    data = [int(value, 16) for value in re.findall(r'0x([0-9a-fA-F]{2})', match[1])]
    if len(data) != prior * ((prior + 7) // 8):
        raise ValueError(f'{file}: {arr} at {BITMAP_REF} is not {prior} x {prior}')
    image = Image.new('L', (prior, prior))
    image.putdata([0 if ink else 255 for row in unpack_grid(data, prior) for ink in row])
    return image.resize((px, px), Image.Resampling.LANCZOS).point(lambda v: 0 if v < 128 else 255)


def glyph_raster(file, arr, prior, px, svg):
    try:
        text = svg()
    except FileNotFoundError as err:
        if not BITMAP_REF:
            raise SystemExit(f'Missing SVG: {err.filename}. Populate the existing Lucide checkout or '
                             'pass --bitmap-ref=<pre-scale git revision>.') from err
        print(f'{file}: {arr}: resampling {prior}px bitmap from {BITMAP_REF}', file=sys.stderr)
        return scaled_bitmap(file, arr, prior, px)
    return rasterize(text, px)


def packed_icon(file, arr, prior, svg):
    px = plus_px(prior)
    data, center = gen_icons.pack(glyph_raster(file, arr, prior, px, svg), px)
    add(file, arr, data)
    preview(arr, unpack_grid(data, px))
    return center


def parse_manifest(path):
    """gen_icons.parse_manifest, but UTF-8 regardless of the host locale."""
    entries = []
    for line in Path(path).read_text(encoding='utf-8').splitlines():
        line = line.split('#', 1)[0].strip()
        if not line:
            continue
        alias, _, lucide = line.partition('=')
        entries.append((alias.strip(), (lucide or alias).strip()))
    return entries


def manifest_header(file, manifest, sizes):
    entries = parse_manifest(ICONS / manifest)
    lines = [
        '#include "Icon.h"',
        '',
        '// Generated by scripts/generate_ui_icons.py (gen_icons.py packing) from Lucide SVGs or prior Plus bitmaps. Do not edit.',
        f"// Sizes: {', '.join(str(plus_px(s)) for s in sizes)}px. Icons: {len(entries)}.",
        '',
    ]
    for alias, lucide in entries:
        lines.append(f'// {alias}  (lucide: {lucide})')
        for prior in sizes:
            sym = f'icon_{gen_icons.ident(alias)}_{prior}'
            arr = f'{sym}_bits'
            center = packed_icon(file, arr, prior, lambda: lucide_svg(lucide))
            icon_struct(lines, arr, sym, plus_px(prior), center)
        lines.append('')
    replace_plus(file, lines)


def filled(name, old, new):
    svg = lucide_svg(name)
    assert old in svg, f'{name}.svg changed shape; update the fill substitution'
    return svg.replace(old, new, 1)


def custom_list_icons():
    file = 'customListIcons.h'
    lines = [
        '#include "Icon.h"',
        '',
        '// Hand-maintained icons that are NOT stock Lucide, kept out of the generated',
        '// listIcons.h so a manifest regeneration cannot destroy them: sun.svg / moon.svg',
        '// with fill="currentColor" on the <circle> (sun) / the single <path> (moon),',
        '// and checkbox-on.svg from this directory. Rendered by',
        '// scripts/generate_ui_icons.py.',
        '',
    ]
    variants = (
        ('sun_filled', 'sun-filled', lambda: filled('sun', '<circle cx="12" cy="12" r="4" />',
                                                   '<circle cx="12" cy="12" r="4" fill="currentColor" />')),
        ('moon_filled', 'moon-filled', lambda: filled('moon', '<path d=', '<path fill="currentColor" d=')),
    )
    for ident, label, svg in variants:
        lines.append(f'// {label}  (lucide: {label})')
        for prior in CUSTOM_SIZES:
            sym = f'icon_{ident}_{prior}'
            arr = f'{sym}_bits'
            center = packed_icon(file, arr, prior, svg)
            icon_struct(lines, arr, sym, plus_px(prior), center)
        lines.append('')
    sym = f'icon_checkbox_on_{CHECKBOX_SIZE}'
    arr = f'{sym}_bits'
    lines.append('// checkbox-on  (checkbox-on.svg)')
    center = packed_icon(file, arr, CHECKBOX_SIZE, lambda: (ICONS / 'checkbox-on.svg').read_text(encoding='utf-8'))
    icon_struct(lines, arr, sym, plus_px(CHECKBOX_SIZE), center, 'constexpr')
    replace_plus(file, lines)


def search_header():
    file = f'search{SEARCH_SIZE}.h'
    sym = f'icon_search_{SEARCH_SIZE}'
    arr = f'{sym}_bits'
    px = plus_px(SEARCH_SIZE)
    center = packed_icon(file, arr, SEARCH_SIZE, lambda: lucide_svg('search'))
    lines = [
        '#include "Icon.h"',
        '',
        '// Generated by scripts/generate_ui_icons.py from Lucide search or its prior Plus bitmap. Do not edit.',
        f'// Sizes: {px}px. Icons: 1.',
        '',
        '// search  (lucide: search)',
    ]
    icon_struct(lines, arr, sym, px, center)
    replace_plus(file, lines)


def legacy_header(file, symbol, stored, comments):
    add(file, symbol, pack_grid(stored))
    preview(symbol, unrotate(stored))
    size = len(stored)
    lines = ['#include <cstdint>', '', f'// size: {size}x{size}', *comments]
    lines.append(c_array(f'static const uint8_t {symbol}[] = {{', DATA[symbol]))
    return lines


def master(symbol):
    data = list(bytes.fromhex(MASTERS[symbol]))
    return area_scale(unpack_grid(data, MASTER_SIZE), plus_px(LEGACY_SIZE))


def legacy_icons():
    px = plus_px(LEGACY_SIZE)
    for file, symbol, lucide, threshold in LEGACY_LUCIDE:
        try:
            svg = lucide_svg(lucide)
        except FileNotFoundError:
            # The old legacy bitmap is already rotated; do not rotate it again.
            stored = ink_grid(glyph_raster(file, symbol, LEGACY_SIZE, px, lambda: lucide_svg(lucide)), 128)
        else:
            stored = rotate_ccw(ink_grid(rasterize(svg, px), threshold))
        comments = [f'// Lucide {lucide} (threshold {threshold}), rotated 90 CCW for GfxRenderer::drawIcon.']
        replace_plus(file, legacy_header(file, symbol, stored, comments))

    replace_plus('avatar.h', legacy_header('avatar.h', 'AvatarIcon', master('AvatarIcon'), []))
    replace_plus('cover.h', legacy_header('cover.h', 'CoverIcon', master('CoverIcon'), []))

    lines = legacy_header('bookmark.h', 'BookmarkIcon', master('BookmarkIcon'), [])
    size = BOOKMARK_STATUS_SIZE
    x0, x1 = BOOKMARK_STATUS_RIBBON
    mid = (x0 + x1 - 1) // 2
    grid = []
    for y in range(size):
        if y < BOOKMARK_STATUS_NOTCH_TOP:
            grid.append([x0 <= x < x1 for x in range(size)])
        elif y < BOOKMARK_STATUS_NOTCH_TOP + BOOKMARK_STATUS_NOTCH_ROWS:
            k = y - BOOKMARK_STATUS_NOTCH_TOP
            grid.append([x0 <= x < x1 and abs(x - mid) > k for x in range(size)])
        else:
            grid.append([False] * size)
    size = plus_px(size)
    grid = area_scale(grid, size)
    add('bookmark.h', 'BookmarkStatusIcon', pack_grid(grid, ink_bit=1))
    preview('BookmarkStatusIcon', grid)
    lines += ['', f'// size: {size}x{size}',
              c_array('static const uint8_t BookmarkStatusIcon[] = {', DATA['BookmarkStatusIcon'])]
    replace_plus('bookmark.h', lines)


def panel_header(file, prefix, sizes, _about, glyphs):
    mixed = any(len(glyph) > 2 for glyph in glyphs)
    lines = []
    for ident, lucide, *extra in glyphs:
        prior = (extra[0] if extra else sizes)[0]
        px = plus_px(prior)
        solid = FILLED in extra
        svg = lambda: filled(lucide, 'fill="none"', 'fill="currentColor"') if solid else lucide_svg(lucide)
        arr = f'icon_{prefix}_{ident}_bits'
        center = packed_icon(file, arr, prior, svg)
        note = f'{", filled" if solid else ""})' + (f'  {px} px' if mixed else '')
        lines.append(f'// {ident}  (lucide: {lucide}{note}')
        icon_struct(lines, arr, f'icon_{prefix}_{ident}', px, center)
        lines.append('')

    prior = sizes[0]
    comment_update = None if mixed else (f'{prior} px on the Plus first', f'{plus_px(prior)} px on the Plus first')
    replace_plus(file, lines, comment_update)


def main():
    if '--panels' in sys.argv[1:]:
        for spec in PANEL_SETS:
            panel_header(*spec)
        for name in sorted(STATS):
            print(f'{name}: {STATS[name]} bitmap bytes')
        return
    manifest_header('listIcons.h', 'listIcons.manifest', LIST_SIZES)
    manifest_header('headerIcons.h', 'headerIcons.manifest', HEADER_SIZES)
    custom_list_icons()
    search_header()
    legacy_icons()
    for spec in PANEL_SETS:
        panel_header(*spec)
    total = 0
    for name, count in sorted(STATS.items()):
        print(f'{name}: {count} bitmap bytes')
        total += count
    print(f'total: {total} bitmap bytes ({"rsvg-convert" if USE_RSVG else "resvg-py"})')


if __name__ == '__main__':
    main()
