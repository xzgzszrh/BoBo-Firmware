# SD Card Fonts

BoBoOS supports loading additional fonts from the SD card, including fonts
with extended Unicode coverage (CJK, Cyrillic, Greek, etc.).

If BoBoOS enables external RAM on your device, you can load `.ttf`, `.otf`,
and `.ttc` files directly. Otherwise, convert them to `.cpfont` files first.
All devices can use `.cpfont` files.

## Installing Fonts

There are three ways to install `.cpfont` fonts. Direct TTF/OTF/TTC loading uses
the manual SD card copy method below.

### Option 1: Download from device (recommended)

1. Connect your BoBo reader to Wi-Fi
2. Go to **Settings > Reader > Manage Fonts**
3. Browse available font families and tap to download
4. Downloaded fonts appear immediately in **Settings > Reader > Font Family**

The library downloads over HTTPS verified against the ESP-IDF certificate
bundle. It reads the v2 manifest (`/api/fonts/v2/fonts.json`; the cloud keeps
v1 for firmware 2.4.x only): every file is checked against its sha256 before
the family is swapped in, and the licence text is saved as
`/.fonts/<family>/LICENSE.txt` next to `files.sha256` (sha256sum format).

### Option 2: Upload via web browser

1. Start **File Transfer** and connect through **Join Network** or **Create Hotspot**
2. Open the web interface URL shown on the reader
3. Navigate to the **Fonts** tab
4. Pick or drop `.ttf` (or TrueType-flavoured `.otf`) files, any file name
   including Chinese, or `.cpfont` files. Each file is uploaded with a progress
   bar, staged in `_up_<family>/` under the fonts root, checked (magic, outlines, SHA-256,
   free space), and moved into the family only after the reader released it.
   The page then shows the font's hanzi count and GB2312 coverage; a font with
   fewer than 3500 hanzi is suggested as the Latin (西文) font.
5. A Chinese name becomes an ASCII folder (`font-1a2b3c4d`, or the name's
   ASCII part plus a hash) and stays the display name in `name.txt`; families
   can be renamed or deleted on the same page.

CFF-flavoured OpenType (`OTTO`, or a `CFF `/`CFF2` table without `glyf`) is not
supported yet: the firmware's FreeType has no CFF driver. Uploads are refused
with "暂不支持 CFF 字体", and CFF files copied to the card are not listed (the
Fonts page names them). Convert them to TrueType first (fontTools `otf2ttf`).

### Option 3: Manual SD card copy

1. Obtain font files you are licensed to use, or convert your own fonts as described below.
2. Copy font family folders to one of two locations on your SD card:

   - `/.fonts/` — hidden directory (preferred; keeps the SD root tidy
     when mounted on a desktop)
   - `/fonts/` — visible directory (use this if your OS hides dot-files
     and you'd rather see the folder in your file manager)

   Both roots are always scanned at boot and the results are merged: a
   family installed in `/fonts/` shows up even when `/.fonts/` also
   exists, and vice versa. The two roots only collide if the same family
   name appears in both — in that case the copy in `/.fonts/` wins and
   the duplicate in `/fonts/` is ignored.

       SD Card Root/
       ├── .fonts/                     ← Hidden root (preferred)
       │   └── Literata/
       │       ├── Literata_12.cpfont
       │       ├── Literata_14.cpfont
       │       ├── Literata_16.cpfont
       │       └── Literata_18.cpfont
       └── fonts/                      ← Visible root (equally valid)
           └── Merriweather/
               ├── Merriweather_12.cpfont
               └── ...

3. Insert the SD card and power on your BoBo reader

### Direct TTF/OTF/TTC fonts

If BoBoOS enables external RAM on your device, copy a `.ttf`, `.otf`, or
`.ttc` file directly into `/fonts/` or `/.fonts/`. The filename without its
extension becomes the family name. For example, `/fonts/Bookerly.ttf` appears as
`Bookerly` in **Settings > Reader > Font Family**.

For a family with separate styles, put its files in one subfolder. The folder
name becomes the family name. For example:

    /fonts/Bookerly/Bookerly-Regular.ttf
    /fonts/Bookerly/Bookerly-Bold.ttf
    /fonts/Bookerly/Bookerly-Italic.ttf
    /fonts/Bookerly/Bookerly-BoldItalic.ttf

The reader selects regular, bold, italic, and bold italic faces from the font
files. One regular file is enough; the reader derives missing styles. A `.cpfont`
file in the same family folder takes priority over TTF/OTF/TTC files, so keep
the two formats in separate folders. If both font roots contain the same family
name, the copy in `/.fonts/` takes priority.

Direct fonts render at any reader size. The **Fonts** tab in File Transfer
uploads them too (see above). To remove a loose font file, delete that file
from the SD card. The Fonts page can delete families stored in subfolders.

## The system font

The reading font (BoBo 宋体, `BoBoSerifSC`) lives on the SD card; the firmware
carries only a small base font. Onboarding installs it (a mandatory step after
Wi-Fi), and a boot / Home check asks for it again while it is missing or
damaged: download it, or install it offline (copy its files into
`/fonts/BoBoSerifSC/`, or upload them on the Fonts page) and re-check. The
expected files and hashes come from the cloud manifest's `system` entry
(remembered in NVS) or `src/fonts/SystemFontPin.h`. Holding Back for 8 s on
that screen skips the check (developers) until the font is installed.

## Which fonts ship with BoBoOS?

The firmware embeds a BoBo Serif SC base cut for the interface; it is not a Latin-only UI font. See the [font provenance](../assets/fonts/UPSTREAM.txt) and [license notices](../NOTICE.md). The on-device BoBo font library lists available downloads. You can also install licensed compatible reading fonts locally without using the cloud library.

## Converting Custom Fonts

To make `.cpfont` files for any device, convert your TrueType/OpenType fonts:

### Prerequisites

    pip install freetype-py fonttools

### Single font (one style)

    python3 lib/EpdFont/scripts/fontconvert_sdcard.py \
      MyFont-Regular.ttf \
      --intervals latin-ext \
      --sizes 12,14,16,18 \
      --style regular \
      --name MyFont \
      --output-dir ./MyFont/

### Multi-style font

    python3 lib/EpdFont/scripts/fontconvert_sdcard.py \
      --regular MyFont-Regular.ttf \
      --bold MyFont-Bold.ttf \
      --italic MyFont-Italic.ttf \
      --bolditalic MyFont-BoldItalic.ttf \
      --intervals latin-ext \
      --sizes 12,14,16,18 \
      --name MyFont \
      --output-dir ./MyFont/

### Available Unicode interval presets

| Preset | Coverage |
|--------|----------|
| `ascii` | U+0020–U+007E (Basic Latin) |
| `latin1` | U+0080–U+00FF (Latin-1 Supplement) |
| `latin-ext` | European languages (Latin + Extended-A/B + punctuation + ligatures) |
| `greek` | Greek + Extended Greek |
| `cyrillic` | Cyrillic + Supplement |
| `hebrew` | Hebrew + Alphabetic Presentation Forms |
| `arabic` | Arabic + Supplement + Extended-A + Presentation Forms A/B (RTL, contextual shaping) |
| `georgian` | Georgian + Georgian Supplement |
| `armenian` | Armenian |
| `ethiopic` | Ethiopic + Extended |
| `vietnamese` | Vietnamese subset (ơ/ư and combining marks) |
| `ipa-chars` | IPA Extensions + Spacing Modifier Letters (phonetic transcription) |
| `punctuation` | General punctuation (U+2000–U+206F) |
| `cjk` | CJK Unified Ideographs + Hiragana + Katakana + Fullwidth |
| `hangul` | Korean Hangul syllables + Jamo + Compatibility Jamo |
| `cherokee` | Cherokee (historic + supplement block) |
| `tifinagh` | Tifinagh |
| `symbols` | Math, currency, arrows, box-drawing, misc symbols, dingbats |
| `reading` | Literary fiction coverage: Latin, Greek, Cyrillic, math/symbol blocks, supplemental punctuation, and CJK quote marks |
| `builtin` | Matches the firmware's built-in font conversion intervals |

Combine presets with commas: `--intervals latin-ext,greek,cyrillic`

You can also specify arbitrary Unicode ranges directly:
`--intervals latin-ext,(0x2100-0x214F)`

To list all presets with codepoint counts:

    python3 lib/EpdFont/scripts/fontconvert_sdcard.py --list-presets

### Additional options

`--force-autohint` — force FreeType's auto-hinter instead of the font's native hinting (useful when a font's built-in hints produce poor results at small sizes).

Install custom fonts via the web interface or manual SD card copy.
