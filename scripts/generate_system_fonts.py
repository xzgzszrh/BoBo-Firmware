"""Build BoBo's system font: assets/fonts/BoBoSerifSC-Base.ttf (and, with --hosted, the downloadable set).

The face is BoBo Serif SC / BoBo 宋体, a Modified Version of Source Han Serif SC
2.003 (Adobe, SIL Open Font License 1.1). The OFL reserves the name "Source",
so every cut made here is renamed; the copyright notice and the licence travel
with it (assets/fonts/OFL.txt, provenance in assets/fonts/UPSTREAM.txt).

Every output is TrueType (FreeInkFont's FreeType build has no CFF driver):
CFF outlines become quadratic glyf curves (cu2qu, 1 font unit), with no hinting
instructions; only the kern and liga layout features are kept (the ones
TtfEpdFont uses). The vertical metrics take the line box of the former system
face (1.164 em: hhea 912 / -252) with the ideographs centred as before, so UI
rows and reader lines keep their pitch.

  base     the firmware's embedded font: only what the firmware itself prints
           (the full font is on the SD card, downloaded at first-boot setup,
           and everything else falls back to it): ASCII, Latin-1, the
           punctuation U+2010-2027, U+3000-301F and U+FF01-FF5E, and every
           character of lib/I18n/translations/*.yaml (English, 简体中文,
           繁體中文) and of the string literals in src/. Fails when a UI
           string uses a character the source face lacks. Cut from SemiBold
           (the shipped UI weight); digits are made tabular (clock, counters).
  --hosted DIR additionally writes the downloadable fonts: the full SC face
           (Regular, Bold), the GB2312 common edition (6763 hanzi + GB2312
           symbols, Regular, Bold), OFL.txt, and fonts.bin: the GB2312 Regular
           cut in the 2.4.x BOBOFNT1 container for the fonts partition of
           firmware that still has one.

The pinned OTFs are fetched into the gitignored tools/cache/source-han-serif/
(or taken from --source-dir) and hash-checked. Run with the fonttools venv:
  python -I -X utf8 scripts/generate_system_fonts.py [--source-dir DIR] [--hosted DIR] [--base-weight W]
(--base-weight: the source weight of the base cut; SemiBold by default, the shipped one)
then scripts/embed_base_font.py runs at build time (and fails the build when a UI string
uses a character the embedded base lacks), and scripts/generate_digit_fonts.py /
generate_t2s_table.py follow this face.
"""
import argparse
import hashlib
import json
import re
import struct
import sys
import tempfile
import time
import unicodedata
import urllib.request
import zlib
from pathlib import Path

from fontTools import subset
from fontTools.pens.cu2quPen import Cu2QuPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.ttLib import TTFont, newTable

root = Path(__file__).resolve().parents[1]
CACHE = root / 'tools/cache/source-han-serif'
BASE_OUT = root / 'assets/fonts/BoBoSerifSC-Base.ttf'
TAG = '2.003R'
SOURCE_VERSION = '2.003'
BASE_URL = f'https://raw.githubusercontent.com/adobe-fonts/source-han-serif/{TAG}/'
PINS = {
    'SourceHanSerifSC-Regular.otf': ('OTF/SimplifiedChinese/SourceHanSerifSC-Regular.otf', 24543332,
                                     '78aa7a328fd974df2d688c8a9fd74a33d8334dfa84ab24d9d11efb2ffc464117'),
    'SourceHanSerifSC-Bold.otf': ('OTF/SimplifiedChinese/SourceHanSerifSC-Bold.otf', 25521732,
                                  '706b8c0de2deff6cbc0c87e2cdedfd33a78b7ffd76cebb4549012f197ba611fe'),
    'SourceHanSerifSC-Medium.otf': ('OTF/SimplifiedChinese/SourceHanSerifSC-Medium.otf', 24805580,
                                    '1d4dc4b757c07034e2412d6edf48f54f94ec7172d4deb3b90a3e4fc9dcb94f5d'),
    'SourceHanSerifSC-SemiBold.otf': ('OTF/SimplifiedChinese/SourceHanSerifSC-SemiBold.otf', 24700532,
                                      'faf16caeaf207e1926e01af8d9f1a8e71b0e9d8f51bf3b5d9a78f9f30e7e3e31'),
    'LICENSE.txt': ('LICENSE.txt', 4463, '9ff5bb567e1b92c801fc1069e5fbf992ff8efccacb9db94e5959a5b3ba9bb903'),
}
# Weight of the embedded base cut (--base-weight). The UI draws it 1-bit at a 50% coverage threshold;
# SemiBold is the shipped weight (a default of Regular once regenerated a lighter UI by mistake).
BASE_WEIGHT = 'SemiBold'
WEIGHT_CLASS = {'Regular': 400, 'Medium': 500, 'SemiBold': 600, 'Bold': 700}
FAMILY_EN = 'BoBo Serif SC'
FAMILY_ZH = 'BoBo 宋体'
PS_FAMILY = 'BoBoSerifSC'
# The former face's line box is 226 / -72 at 256 upm (1.164 em); its ideographs
# centre 0.348 em above the baseline, 0.047 em above the box centre. Source Han
# Serif's centre at ~0.377 em gives the same placement with this box.
ASCENT, DESCENT = 912, -252
CU2QU_MAX_ERR = 1.0
FEATURES = ['kern', 'liga']
BOBOFNT_MAGIC = b'BOBOFNT1'
FONTS_PARTITION = 0x360000  # the 2.4.x fonts partition


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def pinned(name, source_dir):
    """Path of a pinned upstream file: --source-dir, the cache, or a download; always hash-checked."""
    rel, size, digest = PINS[name]
    path = (source_dir or CACHE) / name
    if not path.exists():
        if source_dir:
            raise SystemExit(f'{path} is missing')
        print(f'Fetching {BASE_URL}{rel}', flush=True)
        with urllib.request.urlopen(BASE_URL + rel) as response:
            payload = response.read()
        if sha256(payload) != digest:
            raise SystemExit(f'{name}: download hash mismatch')
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(payload)
    payload = path.read_bytes()
    if len(payload) != size or sha256(payload) != digest:
        raise SystemExit(f'{path}: size or SHA-256 differs from the pinned {TAG} file')
    return path


def gb2312(rows):
    chars = set()
    for row in rows:
        for col in range(1, 95):
            try:
                chars.add(ord(bytes([0xA0 + row, 0xA0 + col]).decode('gb2312')))
            except UnicodeDecodeError:
                pass
    return chars


def drawable(cps):
    return {cp for cp in cps if unicodedata.category(chr(cp)) not in ('Cc', 'Cs', 'Co', 'Cn')}


def ui_strings():
    """Every character the firmware itself prints: lib/I18n/translations/*.yaml and the string literals in
    src/ (comments removed first: they hold Chinese prose). scripts/embed_base_font.py checks the same set."""
    cps = set()
    for yaml in sorted((root / 'lib/I18n/translations').glob('*.yaml')):
        cps |= set(map(ord, yaml.read_text(encoding='utf-8')))
    literal = re.compile(r'"((?:[^"\\\n]|\\.)*)"')
    for path in sorted(list((root / 'src').rglob('*.cpp')) + list((root / 'src').rglob('*.h'))):
        text = path.read_text(encoding='utf-8', errors='replace')
        text = re.sub(r'/\*.*?\*/', '', re.sub(r'//[^\n]*', '', text), flags=re.S)
        for m in literal.finditer(text):
            cps |= {ord(c) for c in m.group(1) if ord(c) > 0x7F}
    return drawable(cps)


def base_codepoints():
    # Latin-1 (+15 KB): the first-boot screens run before the SD font exists and show
    # network and device names; accented Latin there should not draw holes.
    cps = set(range(0x20, 0x7F)) | set(range(0xA0, 0x100))
    cps |= set(range(0x2010, 0x2028)) | set(range(0x3000, 0x3020)) | set(range(0xFF01, 0xFF5F))
    return drawable(cps) | ui_strings()


def ui_codepoints():
    """The hosted cuts' wider non-hanzi set (unchanged since 2.4)."""
    cps = set(range(0x20, 0x7F)) | set(range(0xA0, 0x100))
    cps |= set(range(0x2000, 0x2070)) | set(range(0x3000, 0x3040)) | set(range(0xFF00, 0xFFF0))
    return drawable(cps) | ui_strings()


def cut(src, unicodes):
    font = TTFont(src)
    opts = subset.Options()
    opts.layout_features = list(FEATURES)
    opts.name_IDs = ['*']
    opts.name_languages = ['*']
    opts.name_legacy = True
    opts.notdef_outline = True
    opts.hinting = False
    opts.glyph_names = False
    opts.desubroutinize = True
    opts.drop_tables = list(opts.drop_tables) + ['DSIG', 'VORG', 'BASE', 'vhea', 'vmtx']
    subsetter = subset.Subsetter(options=opts)
    subsetter.populate(unicodes=sorted(unicodes))
    subsetter.subset(font)
    return font


def to_truetype(font):
    """CFF -> glyf (cu2qu, TrueType contour direction), post 3, maxp 1.0, no instructions."""
    order = font.getGlyphOrder()
    glyphset = font.getGlyphSet()
    glyphs = {}
    for name in order:
        pen = TTGlyphPen(glyphset)
        glyphset[name].draw(Cu2QuPen(pen, CU2QU_MAX_ERR, reverse_direction=True))
        glyphs[name] = pen.glyph()
    font['loca'] = newTable('loca')
    glyf = font['glyf'] = newTable('glyf')
    glyf.glyphOrder = order
    glyf.glyphs = glyphs
    del font['CFF ']
    glyf.compile(font)
    hmtx = font['hmtx']
    for name, glyph in glyphs.items():
        glyph.recalcBounds(glyf)
        hmtx.metrics[name] = (hmtx.metrics[name][0], glyph.xMin if glyph.numberOfContours else 0)
    maxp = font['maxp'] = newTable('maxp')
    maxp.tableVersion = 0x00010000
    maxp.numGlyphs = len(order)
    maxp.maxZones = 1
    for attr in ('maxTwilightPoints', 'maxStorage', 'maxFunctionDefs', 'maxInstructionDefs', 'maxStackElements',
                 'maxSizeOfInstructions', 'maxComponentElements'):
        setattr(maxp, attr, 0)
    post = font['post']
    post.formatType = 3.0
    post.extraNames, post.mapping = [], {}
    font['head'].glyphDataFormat = 0
    font.sfntVersion = '\x00\x01\x00\x00'


def tabular_digits(font):
    """Give 0-9 one advance (the widest), each glyph centred in it, so numbers do not jitter."""
    cmap, glyf, hmtx = font.getBestCmap(), font['glyf'], font['hmtx']
    names = [cmap[ord(c)] for c in '0123456789']
    width = max(hmtx[n][0] for n in names)
    for name in names:
        glyph = glyf[name]
        dx = (width - hmtx[name][0]) // 2
        if dx:
            glyph.coordinates.translate((dx, 0))
            glyph.recalcBounds(glyf)
        hmtx[name] = (width, glyph.xMin)


def finish(font, style, variant, description, weight_class=None):
    hhea, os2, head = font['hhea'], font['OS/2'], font['head']
    hhea.ascent, hhea.descent, hhea.lineGap = ASCENT, DESCENT, 0
    os2.sTypoAscender, os2.sTypoDescender, os2.sTypoLineGap = ASCENT, DESCENT, 0
    os2.usWinAscent, os2.usWinDescent = max(ASCENT, head.yMax), max(-DESCENT, -head.yMin)
    os2.achVendID, os2.fsType = 'BOBO', 0
    bold = style == 'Bold'
    os2.usWeightClass = weight_class or (700 if bold else 400)
    os2.fsSelection = (os2.fsSelection & ~0xE1) | (0x20 if bold else 0x40)
    head.macStyle = 1 if bold else 0

    name = font['name']
    old = {(r.nameID, r.langID): r.toUnicode() for r in name.names if r.platformID == 3}
    ps = f'{PS_FAMILY}-{style}'
    en = {
        0: old[(0, 0x409)],  # Adobe's copyright notice, kept verbatim as the OFL requires
        1: FAMILY_EN,
        2: style,
        3: f'{SOURCE_VERSION};BOBO;{ps};{variant}',
        4: FAMILY_EN if not bold else f'{FAMILY_EN} Bold',
        5: f'Version {SOURCE_VERSION};BoBo {variant}',
        6: ps,
        8: 'BoBo (Modified Version of an Adobe original)',
        9: old.get((9, 0x409), 'Adobe'),
        10: description + f' Modified Version of Source Han Serif SC {SOURCE_VERSION} by Adobe: subset, converted '
                          'to TrueType outlines without hinting, vertical metrics adjusted, renamed under the SIL '
                          'Open Font License 1.1 (Reserved Font Name "Source").',
        13: old[(13, 0x409)],
        14: old.get((14, 0x409), 'https://openfontlicense.org'),
    }
    name.names = []
    for nid, text in en.items():
        name.setName(text, nid, 3, 1, 0x409)
    for nid, text in {1: FAMILY_ZH, 2: style, 4: FAMILY_ZH if not bold else f'{FAMILY_ZH} Bold'}.items():
        name.setName(text, nid, 3, 1, 0x804)
    for nid in (1, 2, 4, 6):
        name.setName(en[nid], nid, 1, 0, 0)
    for rec in name.names:
        text = rec.toUnicode()
        if rec.nameID not in (0, 10) and ('Source' in text or '思源' in text):
            raise SystemExit(f'name {rec.nameID} still carries the reserved name: {text}')


def build(src, style, unicodes, variant, description, out, digits=False, weight_class=None):
    started = time.time()
    font = cut(src, unicodes)
    covered = set(font.getBestCmap())
    to_truetype(font)
    if digits:
        tabular_digits(font)
    finish(font, style, variant, description, weight_class)
    out.parent.mkdir(parents=True, exist_ok=True)
    font.recalcTimestamp = False  # keep the source's head.modified: same input, same bytes
    font.save(out, reorderTables=True)
    check = TTFont(out)
    if check.sfntVersion != '\x00\x01\x00\x00' or 'glyf' not in check or {'CFF ', 'fpgm', 'prep', 'cvt '} & set(check.keys()):
        raise SystemExit(f'{out}: not an unhinted TrueType font')
    if any(getattr(g, 'program', None) and g.program.getBytecode() for g in check['glyf'].glyphs.values()):
        raise SystemExit(f'{out}: glyph instructions left')
    print(f'{out.name}: {out.stat().st_size} bytes, {len(check.getGlyphOrder())} glyphs, {len(covered)} code points '
          f'({time.time() - started:.0f} s)', flush=True)
    return {'file': out.name, 'bytes': out.stat().st_size, 'sha256': sha256(out.read_bytes()),
            'codepoints': len(covered), 'style': style}


def bobofnt(payload):
    """The 2.4.x fonts partition container (scripts/bundle_system_font.py of 2.4.0): magic, length, CRC-32, sfnt."""
    if not payload or len(payload) > FONTS_PARTITION - 16 or payload[:4] != b'\x00\x01\x00\x00':
        raise SystemExit('the fonts.bin payload must be a TrueType font that fits the 2.4.x fonts partition')
    return struct.pack('<8sII', BOBOFNT_MAGIC, len(payload), zlib.crc32(payload) & 0xFFFFFFFF) + payload


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--source-dir', type=Path, help='local copies of the pinned OTFs and LICENSE.txt')
    parser.add_argument('--hosted', type=Path, help='also build the downloadable fonts into this directory')
    parser.add_argument('--out', type=Path, default=BASE_OUT, help='where the embedded base font goes')
    parser.add_argument('--base-weight', choices=['Regular', 'Medium', 'SemiBold'], default=BASE_WEIGHT,
                        help='source weight of the embedded base cut (the downloadable cuts are Regular and Bold)')
    args = parser.parse_args()
    regular = pinned('SourceHanSerifSC-Regular.otf', args.source_dir)
    base_src = pinned(f'SourceHanSerifSC-{args.base_weight}.otf', args.source_dir)
    base_class = WEIGHT_CLASS[args.base_weight]
    licence = pinned('LICENSE.txt', args.source_dir)

    ui = ui_codepoints()
    hanzi = gb2312(range(16, 88))
    symbols = gb2312(range(1, 10))
    assert len(hanzi) == 6763
    have = set(TTFont(base_src, lazy=True).getBestCmap())
    strings = ui_strings()
    lacking = sorted(strings - have)
    if lacking:
        raise SystemExit('UI strings use characters the source face lacks (change the strings): ' +
                         ', '.join(f'U+{cp:04X} {chr(cp)!r}' for cp in lacking))
    base = base_codepoints() & have
    print(f'Base set: {len(base)} code points ({len(strings)} from the UI strings)')
    base_text = ('BoBo OS embedded base font: ASCII, Latin-1, punctuation, fullwidth forms and the characters '
                 'of the UI strings.')
    variant = 'base' if args.base_weight == 'Regular' else f'base {args.base_weight}'
    results = {'base': build(base_src, 'Regular', base, variant, base_text, args.out, digits=True,
                             weight_class=base_class)}
    if not args.hosted:
        return 0

    out = args.hosted
    bold = pinned('SourceHanSerifSC-Bold.otf', args.source_dir)
    common = ui | hanzi | symbols
    common_text = 'Common edition: the 6763 GB2312 hanzi, the GB2312 symbols, Latin-1, punctuation and the UI strings.'
    full_text = 'Full reading font: every code point of the Simplified Chinese source face.'
    for key, (src, style, cps, variant, text, filename) in {
        'gb2312-regular': (regular, 'Regular', common, 'GB2312', common_text, 'BoBoSerifSC-GB2312-Regular.ttf'),
        'gb2312-bold': (bold, 'Bold', common, 'GB2312', common_text, 'BoBoSerifSC-GB2312-Bold.ttf'),
        'full-regular': (regular, 'Regular', have, 'full', full_text, 'BoBoSerifSC-Regular.ttf'),
        'full-bold': (bold, 'Bold', set(TTFont(bold, lazy=True).getBestCmap()), 'full', full_text,
                      'BoBoSerifSC-Bold.ttf'),
    }.items():
        results[key] = build(src, style, cps, variant, text, out / filename)
    image = bobofnt((out / results['gb2312-regular']['file']).read_bytes())
    (out / 'fonts.bin').write_bytes(image)
    results['fonts.bin'] = {'file': 'fonts.bin', 'bytes': len(image), 'sha256': sha256(image),
                            'payload': results['gb2312-regular']['file'], 'partition': hex(FONTS_PARTITION)}
    (out / 'OFL.txt').write_bytes(licence.read_bytes())
    results['OFL.txt'] = {'file': 'OFL.txt', 'bytes': licence.stat().st_size, 'sha256': PINS['LICENSE.txt'][2]}
    results['source'] = {'repository': 'https://github.com/adobe-fonts/source-han-serif', 'tag': TAG,
                         'files': {n: {'url': BASE_URL + p[0], 'bytes': p[1], 'sha256': p[2]} for n, p in PINS.items()}}
    (out / 'manifest.json').write_text(json.dumps(results, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    (out / 'SHA256SUMS').write_text(''.join(f'{v["sha256"]}  {v["file"]}\n' for k, v in results.items()
                                            if isinstance(v, dict) and (out / v.get('file', '-')).is_file()),
                                    encoding='utf-8')
    return 0


if __name__ == '__main__':
    sys.exit(main())
