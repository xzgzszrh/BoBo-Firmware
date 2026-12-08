"""Render the reader menu glyphs (src/components/icons/readerMenuIcons.h).

Lucide SVGs at their stock stroke, packed as freeink::Icon like the other
generated headers: the bottom bar's ← and tools at a larger size than the top
band's status buttons, one set per screen density (the Plus set first, the S3 set in
the #else branch). Rasterizes through generate_ui_icons.py, so the same
rsvg-convert / resvg-py rules apply.

Usage: python scripts/generate_reader_menu_icons.py [--preview] [--bitmap-ref=REV]
"""
import importlib.util
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
_spec = importlib.util.spec_from_file_location('generate_ui_icons', ROOT / 'scripts' / 'generate_ui_icons.py')
ui = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(ui)

# Prior Plus sizes. S3 is kept verbatim in the generated headers.
BAR_SIZE = 48
TOP_SIZE = 34

# (identifier, lucide name)
BAR = (
    ('back', 'arrow-left'),
    ('contents', 'list'),
    ('notes', 'notebook-pen'),
    ('progress', 'sliders-horizontal'),
    ('text', 'type'),
    ('more', 'ellipsis'),
)
TOP = (
    ('bookmark_add', 'bookmark-plus'),
    ('bookmark_on', 'bookmark-check'),
    ('marks', 'highlighter'),
    ('cloud', 'cloud'),
    ('cloud_partial', 'cloud-download'),
    ('cloud_done', 'cloud-check'),
    ('shelf_add', 'book-plus'),
    ('shelf_on', 'book-check'),
    ('trash', 'trash-2'),
)


DETAIL = (
    ('contents', 'list'),
    ('notes', 'notebook-pen'),
    ('shelf_add', 'book-plus'),
    ('trash', 'trash-2'),
)


def glyph_lines(file, prefix, glyphs, prior):
    lines = []
    for ident, lucide in glyphs:
        sym = f'icon_{prefix}_{ident}'
        arr = f'{sym}_bits'
        center = ui.packed_icon(file, arr, prior, lambda: ui.lucide_svg(lucide))
        lines.append(f'// {ident}  (lucide: {lucide})')
        ui.icon_struct(lines, arr, sym, ui.plus_px(prior), center)
        lines.append('')
    return lines


def main():
    file = 'readerMenuIcons.h'
    lines = glyph_lines(file, 'rmenu', BAR, BAR_SIZE) + glyph_lines(file, 'rmenu', TOP, TOP_SIZE)
    ui.replace_plus(file, lines)
    file = 'boboReadDetailIcons.h'
    lines = glyph_lines(file, 'r3', DETAIL, TOP_SIZE)
    ui.replace_plus(file, lines, ('34 px on the Plus', '38 px on the Plus'))
    print(f'Regenerated {len(BAR) + len(TOP) + len(DETAIL)} Plus reader glyphs '
          f'at {ui.plus_px(BAR_SIZE)}/{ui.plus_px(TOP_SIZE)} px')


if __name__ == '__main__':
    main()
