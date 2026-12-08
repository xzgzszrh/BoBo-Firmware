"""Render the launcher glyphs of the built-in apps (src/components/icons/appIcons.h).

Lucide SVGs drawn with a lighter stroke than the list icons (the glyph sits
inside a tile at 40 px on the S3 and 63 px on the Plus), packed as
freeink::Icon like the other generated headers. Rasterizes through
generate_ui_icons.py, so the same rsvg-convert / resvg-py rules apply.

Usage: python scripts/generate_app_icons.py [--preview] [--bitmap-ref=REV]
"""
import importlib.util
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
_spec = importlib.util.spec_from_file_location('generate_ui_icons', ROOT / 'scripts' / 'generate_ui_icons.py')
ui = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(ui)

PRIOR_PLUS_SIZE = 56
STROKE = '1.75'

# (identifier, lucide name)
GLYPHS = (
    ('weread', 'book-open-text'),
    ('store', 'shopping-bag'),
    ('assistant', 'audio-lines'),
    ('transfer', 'folder-sync'),
    ('journal', 'notebook-pen'),
    ('memory', 'brain'),
    ('inbox', 'inbox'),
)


# Separate headers used directly by other screens as well as the launcher.
EXTRA = (
    ('boboReadIcon.h', 'boboread', 'library'),
    ('huabaoIcon.h', 'huabao', 'image'),
    ('momentsIcon.h', 'moments', 'camera'),
    ('pomodoroIcon.h', 'pomodoro', 'timer'),
    ('readingStatsIcon.h', 'readingstats', 'chart-column'),
    ('weatherIcon.h', 'weather', 'cloud-sun'),
)


def glyph_lines(file, glyphs):
    lines = []
    for ident, lucide in glyphs:
        def svg():
            return ui.lucide_svg(lucide).replace('stroke-width="2"', f'stroke-width="{STROKE}"')

        arr = f'icon_app_{ident}_bits'
        center = ui.packed_icon(file, arr, PRIOR_PLUS_SIZE, svg)
        lines.append(f'// {ident}  (lucide: {lucide})')
        ui.icon_struct(lines, arr, f'icon_app_{ident}', ui.plus_px(PRIOR_PLUS_SIZE), center)
        lines.append('')
    return lines


def main():
    file = 'appIcons.h'
    ui.replace_plus(file, glyph_lines(file, GLYPHS))
    for file, ident, lucide in EXTRA:
        lines = glyph_lines(file, [(ident, lucide)])
        update = None if file == 'boboReadIcon.h' else ('56 px on the Plus', '63 px on the Plus')
        ui.replace_plus(file, lines, update)
    print(f'Regenerated {len(GLYPHS) + len(EXTRA)} Plus launcher glyphs at {ui.plus_px(PRIOR_PLUS_SIZE)} px')


if __name__ == '__main__':
    main()
