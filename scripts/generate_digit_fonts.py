"""Build BoBo's digits-only display glyphs (lib/EpdFont/builtinFonts/bobo_digits_*.h).

Big numerals (Today's date and stats) use the
system face: BoBo 宋体, the embedded base cut assets/fonts/BoBoSerifSC-Base.ttf
(scripts/generate_system_fonts.py; its digits are tabular). `--face light`
rebuilds the previous thin Noto Sans SC Light numerals instead, extracted from
the pinned notofonts/noto-cjk release asset into the gitignored tools/cache/.
Only the glyphs in GLYPHS are kept. Either way the line box is Noto Sans SC
Light's (1.160 / -0.288 em, no line gap), so the numeral rows the layouts were
tuned to keep their size. Provenance and license: assets/fonts/UPSTREAM.txt and
lib/EpdFont/builtinFonts/source/NotoSansSC/.
"""
from pathlib import Path
import argparse
import hashlib
import io
import os
import re
import subprocess
import sys
import tempfile
import urllib.request
import zipfile
from fontTools.ttLib import TTFont
from fontTools import subset

root = Path(__file__).resolve().parents[1]
CACHE = root/'tools/cache/noto-sans-sc'
# Official release asset and its SHA-256, pinned so a rebuild is reproducible.
NOTO_RELEASE = 'https://github.com/notofonts/noto-cjk/releases/download/Sans2.004/18_NotoSansSC.zip'
NOTO_SHA256 = '4d107c09ada479d3e48b6e78c83835773cbd9214bf6e12cdb7b60f8e068292ec'
FACES = {
    'serif': ('BoBoSerifSC-Digits', root/'assets/fonts/BoBoSerifSC-Base.ttf'),
    'light': ('NotoSansSC-Light-Digits', CACHE/'extracted/NotoSansSC-Light.otf'),
}
# Noto Sans SC Light's own hhea ascent / descent in em.
LINE_BOX = (1.160, -0.288)
CONVERTER = root/'lib/EpdFont/scripts/fontconvert.py'
# Space, the digits, : . % / - + and U+00B7 middle dot. Figures stay tabular.
GLYPHS = ' 0123456789:.%/-+·'

parser = argparse.ArgumentParser()
parser.add_argument('--face', choices=sorted(FACES), default='serif')
# Point sizes at the converter's 150 DPI (px = pt * 150 / 72). Stat/date:
# 19/23 on the E-Ink 4, 27/32 on the 4.7" Plus (24/29 scaled by 1.12, rounded).
sizes = parser.add_mutually_exclusive_group()
sizes.add_argument('--sizes', type=int, nargs='+', default=[19, 23, 24, 29],
                   help='individual point sizes (default: original 19/23/24/29 set)')
sizes.add_argument('--plus', action='store_const', dest='sizes', const=[27, 32],
                   help='generate only the new 4.7" Plus 27/32 pt headers')
parser.add_argument('--release-zip', type=Path,
                    help='use a local copy of the pinned release asset instead of downloading it (same hash check)')
parser.add_argument('--out-dir', type=Path, default=root/'lib/EpdFont/builtinFonts')
args = parser.parse_args()
LABEL, FACE = FACES[args.face]


def fetch_noto(target):
    """Fetch the pinned Noto Sans SC release, check its hash and extract `target` and LICENSE."""
    if args.release_zip:
        payload = args.release_zip.read_bytes()
    else:
        print(f'Fetching {NOTO_RELEASE}', flush=True)
        with urllib.request.urlopen(NOTO_RELEASE) as response:
            payload = response.read()
    digest = hashlib.sha256(payload).hexdigest()
    if digest != NOTO_SHA256:
        raise SystemExit(f'Noto Sans SC download hash mismatch: {digest}')
    target.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(io.BytesIO(payload)) as archive:
        for name in (target.name, 'LICENSE'):
            (target.parent/name).write_bytes(archive.read(name))


def intervals(code_points):
    """Collapse sorted code points into inclusive (first, last) runs."""
    runs = []
    for cp in sorted(code_points):
        if runs and cp == runs[-1][1] + 1:
            runs[-1][1] = cp
        else:
            runs.append([cp, cp])
    return [tuple(run) for run in runs]


if args.face == 'light' and not FACE.exists():
    fetch_noto(FACE)

coverage = {ord(c) for c in GLYPHS}
font = TTFont(FACE)
missing = sorted(coverage - set(font.getBestCmap()))
if missing:
    raise SystemExit(f'{LABEL} lacks ' + ', '.join(f'U+{cp:04X}' for cp in missing))
subsetter = subset.Subsetter(options=subset.Options())
subsetter.populate(unicodes=coverage)
subsetter.subset(font)
upm = font['head'].unitsPerEm
ascent, descent = round(LINE_BOX[0] * upm), round(LINE_BOX[1] * upm)
font['hhea'].ascent, font['hhea'].descent, font['hhea'].lineGap = ascent, descent, 0
os2 = font['OS/2']
os2.sTypoAscender, os2.sTypoDescender, os2.sTypoLineGap = ascent, descent, 0
os2.usWinAscent, os2.usWinDescent = ascent, -descent

env = dict(os.environ, PYTHONUTF8='1')
with tempfile.TemporaryDirectory(prefix='bobo-digits-font-') as tmp:
    cut = Path(tmp)/(LABEL + ('.otf' if 'CFF ' in font else '.ttf'))
    font.save(cut)
    for size in args.sizes:
        name = f'bobo_digits_{size}'
        output = args.out_dir/f'{name}.h'
        cmd = [sys.executable, str(CONVERTER), name, str(size), str(cut), '--2bit']
        for first, last in intervals(coverage):
            cmd += ['--only-intervals', f'0x{first:X},0x{last:X}']
        with output.open('w', encoding='utf-8', newline='\n') as target:
            subprocess.run(cmd, stdout=target, check=True, env=env)
        # Keep generated-source provenance reproducible, without ephemeral or host paths.
        text = output.read_text(encoding='utf-8')
        text = text.replace(str(cut), f'{cut.name} (generated subset)')
        text = text.replace(str(CONVERTER), 'lib/EpdFont/scripts/fontconvert.py')
        output.write_text(text, encoding='utf-8', newline='\n')
        bitmap_bytes = int(re.search(rf'{name}Bitmaps\[(\d+)\]', text).group(1))
        glyph_table = text.split(f'{name}Glyphs[] = {{', 1)[1].split('};', 1)[0]
        glyphs = glyph_table.count('// ')
        line_height, ascender, descender = re.search(
            rf'{name}Intervals,\s*\d+,\s*(\d+),\s*(-?\d+),\s*(-?\d+),', text).groups()
        print(f'{output.name}: {size}pt ({size * 150 / 72:.1f} px em), 2bpp, {glyphs} glyphs, '
              f'{bitmap_bytes} bitmap bytes, line height {line_height}, ascender {ascender}, descender {descender}')
