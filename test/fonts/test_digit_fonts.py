"""Check the digits-only display fonts (lib/EpdFont/builtinFonts/bobo_digits_*.h).

Run with python3 test/fonts/test_digit_fonts.py (stdlib only). Every header
must cover exactly the requested code points as uncompressed 2-bit glyphs, and
BuiltinFonts.cpp must give each board its date / stat sizes.
"""

from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[2]
FONTS = ROOT / "lib/EpdFont/builtinFonts"
# Space, % + - . / 0-9 : and U+00B7 middle dot.
EXPECTED = {0x20, 0x25, 0x2B, *range(0x2D, 0x3B), 0xB7}
SIZES = (19, 23, 24, 27, 29, 32)
BOARDS = {"S3": {"DATE": 23, "STAT": 19}, "LITE": {"DATE": 23, "STAT": 19}, "PLUS": {"DATE": 32, "STAT": 27}}


def parse_header(size):
    name = f"bobo_digits_{size}"
    text = (FONTS / f"{name}.h").read_text(encoding="utf-8")
    table = text.split(f"{name}Glyphs[] = {{", 1)[1].split("};", 1)[0]
    glyphs = []
    for row in re.findall(r"\{([^}]*)\}, // (\S+)", table):
        values = [int(v) for v in row[0].split(",")]
        glyphs.append(dict(zip(("w", "h", "adv", "left", "top", "len", "off"), values)))
    block = text.split(f"{name}Intervals[] = {{", 1)[1].split("};", 1)[0]
    intervals = [tuple(int(v, 16) for v in m) for m in re.findall(r"\{ 0x(\w+), 0x(\w+), 0x(\w+) \}", block)]
    bitmap_bytes = int(re.search(rf"{name}Bitmaps\[(\d+)\]", text).group(1))
    data = re.search(rf"static const EpdFontData {name} = \{{(.*?)\}};", text, re.S).group(1)
    fields = [f.strip() for f in data.split(",") if f.strip()]
    return text, glyphs, intervals, bitmap_bytes, fields


def check_header(size):
    name = f"bobo_digits_{size}"
    text, glyphs, intervals, bitmap_bytes, fields = parse_header(size)
    covered = set()
    for first, last, offset in intervals:
        assert offset == len(covered), f"{name}: interval 0x{first:X} has offset {offset}"
        covered.update(range(first, last + 1))
    assert covered == EXPECTED, f"{name}: covers {sorted(covered ^ EXPECTED)} unexpectedly"
    assert len(glyphs) == len(EXPECTED), f"{name}: {len(glyphs)} glyphs"
    offset = 0
    for glyph in glyphs:
        assert glyph["len"] == (glyph["w"] * glyph["h"] + 3) // 4, f"{name}: glyph size is not packed 2-bit"
        assert glyph["off"] == offset, f"{name}: glyph data is not contiguous"
        offset += glyph["len"]
    assert offset == bitmap_bytes, f"{name}: bitmap is {bitmap_bytes} bytes, glyphs use {offset}"
    # bitmap, glyphs, intervals, count, advanceY, ascender, descender, is2Bit, groups, groupCount
    assert fields[3] == str(len(intervals)) and fields[7] == "true", f"{name}: not a 2-bit font"
    assert fields[8] == "nullptr" and fields[9] == "0", f"{name}: expected uncompressed glyphs"
    line_height, ascender, descender = int(fields[4]), int(fields[5]), int(fields[6])
    assert 0 < ascender < line_height and descender < 0, f"{name}: odd metrics"
    digit = glyphs[sorted(EXPECTED).index(ord("0"))]
    assert digit["top"] <= ascender and digit["h"] - digit["top"] <= -descender, f"{name}: digit outside line box"
    # Provenance without host or temporary paths.
    header = text.split("*/", 1)[0]
    assert "\\" not in header and ":/" not in header and "Temp" not in header and "/tmp" not in header, header
    return line_height, ascender, descender, bitmap_bytes


def check_registration():
    ids = (ROOT / "src/fontIds.h").read_text(encoding="utf-8")
    values = {k: int(v, 0) for k, v in re.findall(r"#define (DIGITS_(?:DATE|STAT)_FONT_ID) \((0x[0-9A-Fa-f]+|\d+)\)", ids)}
    assert set(values) == {"DIGITS_DATE_FONT_ID", "DIGITS_STAT_FONT_ID"}, values
    others = {int(v, 0) for k, v in re.findall(r"#define (\w+_FONT_ID) \((0x[0-9A-Fa-f]+|\d+)\)", ids) if not k.startswith("DIGITS_")}
    assert 0 not in values.values() and not (set(values.values()) & others) and len(set(values.values())) == 2
    source = (ROOT / "src/BuiltinFonts.cpp").read_text(encoding="utf-8")
    # Select the board-specific digit definitions, not the unrelated UI text faces.
    board_blocks = re.findall(r"^#if FREEINK_DEVICE_METALIO_EINK4PLUS\n(.*?)^#endif\b", source, re.M | re.S)
    [definitions] = [block for block in board_blocks if "#define BOBO_DIGITS_" in block]
    plus, rest = definitions.split("#elif defined(BOBO_LITE) && BOBO_LITE\n")
    lite, s3 = rest.split("#else\n")
    for board, block in (("PLUS", plus), ("LITE", lite), ("S3", s3)):
        for role, size in BOARDS[board].items():
            assert f"#define BOBO_DIGITS_{role} bobo_digits_{size}\n" in block, f"{board} {role} is not {size} pt"
    for role in ("DATE", "STAT"):
        assert f"renderer.insertFont(DIGITS_{role}_FONT_ID, digits{role.title()}FontFamily);" in source


def test_digit_fonts():
    for size in SIZES:
        check_header(size)


def test_registration():
    check_registration()


if __name__ == "__main__":
    for size in SIZES:
        line_height, ascender, descender, bitmap_bytes = check_header(size)
        print(f"bobo_digits_{size}: line height {line_height}, ascender {ascender}, "
              f"descender {descender}, {bitmap_bytes} bitmap bytes")
    check_registration()
    print("digits font checks passed")
