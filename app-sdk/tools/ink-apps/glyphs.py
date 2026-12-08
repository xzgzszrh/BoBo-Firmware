"""Report the characters each ink-* app's main.lua would draw that the built-in UI font lacks.

    python app-sdk/tools/ink-apps/glyphs.py [--strict]

The firmware's embedded face (assets/fonts/BoBoSerifSC-Base.ttf, ~1.3k CJK characters) is all a board without
the SD-card system font (标准版) has; anything else shows as a gap there and in the simulator. Comments are ignored;
every other non-ASCII character in main.lua counts. --strict exits 1 when any app has a gap.
"""
import json
import re
import sys
from pathlib import Path

from fontTools.ttLib import TTFont

HERE = Path(__file__).resolve().parent
SDK = HERE.parent.parent
FONT = SDK.parent / 'assets/fonts/BoBoSerifSC-Base.ttf'


def strip_comments(src):
    out, i, n = [], 0, len(src)
    while i < n:
        if src.startswith('--', i):
            m = re.match(r'--\[(=*)\[', src[i:])
            if m:
                i = src.find(']' + m.group(1) + ']', i) + len(m.group(1)) + 2
            else:
                j = src.find('\n', i)
                i = n if j < 0 else j
            continue
        ch = src[i]
        if ch in '"\'':
            j = i + 1
            while src[j] != ch:
                j += 2 if src[j] == '\\' else 1
            out.append(src[i:j + 1])
            i = j + 1
            continue
        out.append(ch)
        i += 1
    return ''.join(out)


def main():
    have = set(TTFont(FONT).getBestCmap())
    catalog = json.loads((HERE / 'catalog.json').read_text(encoding='utf-8'))
    bad = 0
    for slug in catalog:
        if not (SDK / 'apps' / slug / 'main.lua').exists():
            continue
        src = strip_comments((SDK / 'apps' / slug / 'main.lua').read_text(encoding='utf-8'))
        missing = sorted({ch for ch in src if ord(ch) > 127 and ord(ch) not in have})
        bad += bool(missing)
        print(f'{slug}: {len(missing)} missing' + (': ' + ''.join(missing) if missing else ''))
    sys.exit(1 if bad and '--strict' in sys.argv else 0)


if __name__ == '__main__':
    main()
