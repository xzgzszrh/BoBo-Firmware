# File Formats

These formats describe the SD-card cache files under `/.bobo/epub_<hash>/`.
All POD fields are written in the ESP32 little-endian representation used by
`Serialization.h`; strings are length-prefixed UTF-8.

## `book.bin`

### Version 10

`book.bin` stores EPUB metadata plus lookup tables for spine and TOC entries.
The current firmware writes this version from `BookMetadataCache`.

ImHex pattern:

```c++
import std.mem;
import std.string;
import std.core;

#define EXPECTED_VERSION 10
#define MAX_STRING_LENGTH 65535

struct String {
    u32 length [[hidden, comment("String byte length")]];
    if (length > MAX_STRING_LENGTH) {
        std::warning(std::format("Unusually large string length: {} bytes", length));
    }
    char data[length] [[comment("UTF-8 string data")]];
} [[sealed, format("format_string"), comment("Length-prefixed UTF-8 string")]];

fn format_string(String s) {
    return s.data;
};

struct Metadata {
    String title [[comment("Book title")]];
    String author [[comment("Book author")]];
    String language [[comment("Book language code")]];
    String coverItemHref [[comment("Path to cover image")]];
    String textReferenceHref [[comment("Path to guided first text reference")]];
};

struct SpineEntry {
    String href [[comment("Resource path")]];
    u32 cumulativeSize [[comment("Cumulative uncompressed spine size through this entry")]];
    s16 tocIndex [[comment("Index into TOC, or inherited/previous TOC index when no direct entry exists")]];
};

struct TocEntry {
    String title [[comment("Chapter/section title")]];
    String href [[comment("Resource path")]];
    String anchor [[comment("Fragment identifier")]];
    u8 level [[comment("Nesting level")]];
    s16 spineIndex [[comment("Index into spine (-1 if none)")]];
};

struct BookBin {
    u8 version;
    if (version != EXPECTED_VERSION) {
        std::error(std::format("Unsupported version: {} (expected {})", version, EXPECTED_VERSION));
    }

    u32 lutOffset [[comment("Offset to lookup tables")]];
    u16 spineCount;
    u16 tocCount;

    Metadata metadata;

    u32 currentOffset = $;
    if (currentOffset != lutOffset) {
        std::warning(std::format("LUT offset mismatch: expected 0x{:X}, got 0x{:X}", lutOffset, currentOffset));
    }

    u32 spineLut[spineCount] [[comment("Spine entry offsets")]];
    u32 tocLut[tocCount] [[comment("TOC entry offsets")]];

    SpineEntry spines[spineCount];
    TocEntry toc[tocCount];
};

BookBin book @ 0x00;

u32 fileSize = std::mem::size();
u32 parsedSize = $;
if (parsedSize != fileSize) {
    std::warning(std::format("Unparsed data detected: {} bytes remaining at offset 0x{:X}", fileSize - parsedSize, parsedSize));
}
```

## Plain-text books (`.txt`, `.md`)

A plain-text book uses the same `epub_<hash>` directory and `book.bin` layout
(version 10, unchanged) as an EPUB, plus two files written by `lib/Txt`:

- `txt.idx`: encoding, source fingerprint and the source byte offset of every
  virtual chapter.
- `txt.toc`: the heading lines found while indexing.

In `book.bin` each virtual chapter is one spine entry with href `c<N>.html` and
its size in source bytes (so progress follows the file). TOC entries point at
spine indices; `coverItemHref` is the absolute SD path of a companion image
(`<name>.jpg/.jpeg/.png/.bmp` or `cover.*` in the book's folder) or empty, and
`language` is `zh` for mostly-CJK text, else `en`. `css_rules.cache` is an empty
complete rule cache, so sections built with embedded style are not rebuilt on
every open. `html/<N>.html` is chapter N converted to XHTML the first time it is
laid out, read from only `[offsets[N], offsets[N+1])` of the source.

`txt.idx` is current when its version equals `INDEX_VERSION` in
`lib/Txt/TxtBook.cpp` and the source size and the FNV-1a hash of its first
1024 bytes match the header. A stale index removes `book.bin`, `html/` and
`sections/` and re-indexes the file; a current index with a missing or older
`book.bin` only rebuilds `book.bin`. Bump `INDEX_VERSION` when the index layout,
the split rules or the generated XHTML change.

### `txt.idx` version 1

```c++
struct TxtIdx {
    char magic[4];         // "BTXI"
    u8 version;            // 1
    u8 encoding;           // 0 UTF-8, 1 UTF-16LE, 2 UTF-16BE, 3 GBK/GB18030
    u8 flags;              // bit0 Markdown, bit1 mostly CJK, bit2 headed book,
                           // bit3 paragraphs separated by blank lines
    u8 reserved;
    u32 sourceSize;
    u32 sourceHash;        // FNV-1a of the first 1024 source bytes
    u32 chapterCount;      // 1..8000
    u32 tocCount;          // records in txt.toc
    u32 volumeCount;       // volume records; > 0 nests chapters at TOC level 2
    u32 offsets[chapterCount + 1];  // chapter i = [offsets[i], offsets[i+1]);
                                    // offsets[0] skips the BOM, the last is sourceSize
};
```

### `txt.toc` version 1

```c++
struct TxtTocRecord {      // tocCount records in spine order
    u32 spineIndex;
    u8 kind;               // 1 volume (卷部集篇, Part/Book/Volume N)
                           // 2 chapter (章回节话幕, Chapter N, Markdown # / ##)
                           // 3 special (序章 楔子 番外 后记 尾声 ..., Prologue/Epilogue)
    u8 markdownLevel;      // 1..2 for Markdown headings, else 0
    u16 titleLength;       // < 128, whitespace runs collapsed
    char title[titleLength];
};
```

Chapters are split at heading lines (`第…章`, `第…卷`, `楔子`, `番外一`, `Chapter 7`,
`PART II`, Markdown `#`/`##`). A heading less than 192 bytes of text after the
previous one shares its chapter (a contents list at the top of the file, or
`第一卷` directly before `第一章`, which then gives the chapter two TOC entries).
Without headings the text is cut into parts of about 28 KB at a line end, titled
`STR_TXT_PART` ("第 N 部分"); in a headed book a chapter over 96 KB continues in a
further spine entry under the same TOC entry, and spine 0 without a heading is
titled with the book title. A line with no line break is cut at a sentence end
past 1.25x the limit, or anywhere past 2x.

The generated XHTML has one `<p>` per text line and `<h3>` for heading lines.
Leading indentation (U+3000, spaces, tabs) is kept as text with
`style="text-indent:0"`, so the reader adds no second indent; `& < >` are
escaped, controls and non-characters dropped or replaced by U+FFFD. Blank lines
become one `<br/>` scene break: a single blank line counts when the book does not
separate every paragraph with one (flags bit3), otherwise a run of two or more.

`lib/Txt/GbkTable.h` (GBK/GB18030 two-byte table without private-use codes,
plus the four-byte BMP runs; about 44 KB of flash, no RAM copy) is generated
by `scripts/gen_gbk_table.py` from Python's `gb18030` codec and committed.

## Comic books (`.cbz`, image folders)

`lib/Comic` reads a `.cbz` (a ZIP of JPEG/PNG pages; stored or deflated entries,
no ZIP64, no encryption) or a folder of images as one book, one image per page,
pages in natural name order (`page2` before `page10`). Hidden names and
`__MACOSX/` are not pages; other files (`ComicInfo.xml`, `.nfo`) are ignored. A
folder is a book when it holds at least two page images and no subfolder or
book file, and is not `/sleep` or `/sleep-overlay`. The library index lists an
image folder as a record named after the folder, in its parent folder, with the
folder name as its title and the total bytes of its images as its size
(`LibraryBuilder.cpp`, `reading::comics::folderIdentitySize`).

Nothing is cached per page: the reader decodes pages into PSRAM. The book's
`epub_<hash>` directory holds only `progress.bin`, written through
`ProgressFile::writeAtomic` like every reader's:

```c++
struct ComicProgress {     // 8 bytes; no EPUB/TXT record has this size
    u8 magic;              // 'C'
    u8 version;            // 1
    u16 page;              // 0-based page on screen; == total after the end page
    u16 total;             // page count when saved
    u8 flags;              // bit0 black and white, bit1 rotated a quarter turn,
                           // bit2 right-to-left page order
    u8 reserved;           // 0
};
```

The library thumbnail is the first page cropped to 0.6 : 1 as a 1-bit BMP at
`library/covers/<hash>.bmp`, like an EPUB's.

## `section.bin`

### Version 56

The header byte after `lineCompression` is `paragraphSpacing`, the 段间距 level
(0..4 quarter lines; it was the `extraParagraphSpacing` switch, same size). The
book's vertical paragraph margins collapse with it instead of adding up.

### Version 55

Same layout. `paragraphIndentSpaces` counts full-width cells (U+3000) instead of
Latin spaces and overrides the book's non-negative `text-indent`.

### Version 53

The header drops `hyphenationEnabled` (language hyphenation was removed; an
overlong word is still split at a line end). Version 52 caches are rebuilt.

### Version 50

The header adds `paragraphIndentSpaces` after `extraParagraphSpacing`. The value
participates in cache validation, so sections with different indentation settings
are rebuilt. Version 49 was used by pre-release builds with a different header
layout and is skipped to prevent reuse of those caches.

### Version 48

Version 48 keeps the version 47 serialized layout unchanged. It was bumped
because Hangul text no longer has implicit line-break opportunities between
syllables: Korean words wrap at spaces (like CSS `word-break: keep-all`), and
with hyphenation enabled a word may also split at the end of a line wherever the
CJK line-breaking rules allow, without an inserted hyphen. Justification stretches only word spaces. Cached line breaks and word
positions from version 47 no longer match.

### Version 47

The section header adds signed `characterSpacing` (pixels) and unsigned
`wordSpacingPercent` after `focusReadingEnabled`; both participate in cache
validation. Each TextBlock's BlockStyle stores only `characterSpacing` after
`directionDefined`. Word spacing is resolved into cached word positions during
layout. Sections from earlier versions are rebuilt.

### Version 46

Version 46 keeps the version 45 serialized layout unchanged. It was bumped
because ordered lists now number their items, `list-style-type: none`
suppresses list markers, and `<ul>`/`<ol>` containers contribute their own
margins and padding to child block insets, changing cached word contents and
page layout.

### Version 45

Version 45 keeps the version 44 serialized layout unchanged. It was bumped
because internal EPUB links now preserve CSS superscript and subscript styles,
changing their cached word-style flags and page layout.

### Version 44

Each file in `sections/*.bin` stores one laid-out spine section. The header is
also the cache-busting key: if any layout-affecting setting differs from the
current reader settings, the section is discarded and rebuilt.

Version 44 appends the internal-link rectangles produced during text layout to
each serialized page. The reader uses these rectangles for touch navigation;
older caches are rebuilt because they contain no link geometry.

Version 43 keeps the version 42 serialized layout unchanged. It was bumped
because paragraph base direction now excludes direction changes from inline
elements.

Version 42 keeps the version 41 serialized layout unchanged. It was bumped
because closing a block now strips inherited vertical margins and padding.

Version 41 keeps the version 40 serialized layout unchanged. It was bumped
because simple HTML table rows are now laid out as positioned columns rather
than flattened paragraphs with synthetic row/cell labels.

Version 40 keeps the version 39 serialized layout unchanged. It was bumped
because ruby groups now remain intact when large text blocks are soft-flushed.

Version 39 keeps the version 38 serialized layout unchanged. It was bumped
because image top margins are now clamped to keep full-height images within the
page viewport.

Version 38 keeps the version 37 serialized layout unchanged. It was bumped
because Focus Reading now permits line breaks at visible hyphens and dashes
and hyphenates focus-split words as a whole, changing cached page layout.

Version 37 increases the fixed-size footnote href field from 96 to 256 bytes.
This changes each serialized footnote record from 128 to 288 bytes, so older
section caches must be discarded and rebuilt.

Version 36 keeps the version 35 serialized layout unchanged. It was bumped
because ruby and justified text positioning and CJK line breaking now use
corrected word measurements, so version 35 cached page layouts no longer match.

Version 35 adds a header offset and a `uint32_t` entry per page for the
visible-text offset LUT. The other section LUTs remain unchanged.

Version 34 is binary-identical to version 33. The version was bumped because
word-gap suppression was narrowed to tokens glued together in the source: v33
dropped the gap between any two words meeting at a CJK break opportunity, which
collapsed the spaces between Hangul words, so v33 word positions no longer match
what the layout engine now produces.

Version 30 is binary-identical to version 29. The version was bumped because
Arabic contextual shaping changed text measurement (`getTextAdvanceX` now
measures the shaped visual text), so word positions cached by v29 no longer
match what `drawText` renders.

Version 28 introduced serialized word style bits for underline, strikethrough,
superscript, and subscript. The format also includes:

- cache-busting fields for paragraph alignment, embedded CSS, image rendering
  mode, and Focus Reading
- page offset LUT
- per-page visible-text offset LUT (zero-based Unicode codepoints in `<body>`)
- anchor-to-page map for fragment and footnote navigation
- paragraph and list-item LUTs retained for navigation
- optional per-word Focus Reading split metadata
- per-page footnote entries
- serialized word style bits for underline, strikethrough, superscript, and
  subscript
- flat TextBlock word storage (v29): per-word arrays plus one shared
  NUL-terminated text blob, replacing v28's length-prefixed word strings. The
  on-disk order mirrors the in-RAM arena so the firmware reads a whole block
  payload with a single allocation and a single SD read

ImHex pattern:

```c++
import std.mem;
import std.string;
import std.core;

#define EXPECTED_VERSION 50
#define MAX_STRING_LENGTH 65535
#define FOOTNOTE_NUMBER_LEN 32
#define FOOTNOTE_HREF_LEN 256

struct String {
    u32 length [[hidden, comment("String byte length")]];
    if (length > MAX_STRING_LENGTH) {
        std::warning(std::format("Unusually large string length: {} bytes", length));
    }
    char data[length] [[comment("UTF-8 string data")]];
} [[sealed, format("format_string"), comment("Length-prefixed UTF-8 string")]];

fn format_string(String s) {
    return s.data;
};

enum PageElementTag : u8 {
    TAG_PageLine = 1,
    TAG_PageImage = 2,
    TAG_PageHorizontalRule = 3
};

enum WordStyle : u8 {
    REGULAR = 0,
    BOLD = 1,
    ITALIC = 2,
    BOLD_ITALIC = 3,
    UNDERLINE = 4,
    STRIKETHROUGH = 8,
    SUP = 16,
    SUB = 32
};

enum TextAlign : u8 {
    JUSTIFIED = 0,
    LEFT_ALIGN = 1,
    CENTER_ALIGN = 2,
    RIGHT_ALIGN = 3,
    NONE = 4
};

struct BlockStyle {
    TextAlign alignment;
    bool textAlignDefined;
    s16 marginTop;
    s16 marginBottom;
    s16 marginLeft;
    s16 marginRight;
    s16 paddingTop;
    s16 paddingBottom;
    s16 paddingLeft;
    s16 paddingRight;
    s16 textIndent;
    bool textIndentDefined;
    bool isRtl;
    bool directionDefined;
    s8 characterSpacing;
};

struct TextBlock {
    u16 wordCount;
    u8 hasFocus;
    u16 textBytes [[comment("Total size of text[], including one NUL per word")]];

    if (wordCount > 0) {
        u16 textOff[wordCount] [[comment("Byte offset of word i's text within text[]")]];
        s16 wordXPos[wordCount];
        if (hasFocus != 0) {
            u16 wordFocusSuffixX[wordCount] [[comment("Suffix x offset from word start")]];
        }
        WordStyle wordStyle[wordCount];
        if (hasFocus != 0) {
            u8 wordFocusBoundary[wordCount] [[comment("UTF-8 byte boundary between bold prefix and suffix")]];
        }
        char text[textBytes] [[comment("All words back to back, each NUL-terminated")]];
    }

    BlockStyle blockStyle;
};

struct ImageBlock {
    String imagePath;
    String srcPath;
    s16 width;
    s16 height;
};

struct PageLine {
    s16 xPos;
    s16 yPos;
    TextBlock block;
};

struct PageImage {
    s16 xPos;
    s16 yPos;
    ImageBlock image;
};

struct PageHorizontalRule {
    s16 xPos;
    s16 yPos;
    u16 width;
    u8 thickness;
};

struct PageElement {
    PageElementTag pageElementType;
    if (pageElementType == TAG_PageLine) {
        PageLine pageLine [[inline]];
    } else if (pageElementType == TAG_PageImage) {
        PageImage pageImage [[inline]];
    } else if (pageElementType == TAG_PageHorizontalRule) {
        PageHorizontalRule horizontalRule [[inline]];
    } else {
        std::error(std::format("Unknown page element type: {}", pageElementType));
    }
};

struct FootnoteEntry {
    char number[FOOTNOTE_NUMBER_LEN];
    char href[FOOTNOTE_HREF_LEN];
};

struct Page {
    u16 elementCount;
    PageElement elements[elementCount] [[inline]];

    u16 footnoteCount;
    FootnoteEntry footnotes[footnoteCount];
};

struct AnchorEntry {
    String anchor;
    u16 page;
};

struct AnchorMap {
    u16 count;
    AnchorEntry entries[count];
};

struct ParagraphLut {
    u16 count;
    u16 paragraphIndex[count];
};

struct SectionBin {
    u8 version;
    if (version != EXPECTED_VERSION) {
        std::error(std::format("Unsupported version: {} (expected {})", version, EXPECTED_VERSION));
    }

    s32 fontId;
    float lineCompression;
    u8 paragraphSpacing;        // 段间距, quarter lines 0..4
    u8 paragraphIndentSpaces;   // 首行缩进, full-width cells
    u8 paragraphAlignment;
    u16 viewportWidth;
    u16 viewportHeight;
    bool embeddedStyle;
    u8 imageRendering;
    bool focusReadingEnabled;
    s8 characterSpacing;
    u8 wordSpacingPercent;

    u16 pageCount;
    u32 pageLutOffset;
    u32 anchorMapOffset;
    u32 paragraphLutOffset;
    u32 listItemLutOffset;
    u32 visibleTextLutOffset;

    Page pages[pageCount];

    u32 currentOffset = $;
    if (currentOffset != pageLutOffset) {
        std::warning(std::format("Page LUT offset mismatch: expected 0x{:X}, got 0x{:X}", pageLutOffset, currentOffset));
    }

    u32 pageLut[pageCount] [[comment("Page data offsets")]];

    if (anchorMapOffset != 0) {
        AnchorMap anchorMap @ anchorMapOffset;
    }

    if (paragraphLutOffset != 0) {
        ParagraphLut paragraphLut @ paragraphLutOffset;
    }

    if (listItemLutOffset != 0 && paragraphLutOffset != 0) {
        u16 listItemIndex[paragraphLut.count] @ listItemLutOffset;
    }

    if (visibleTextLutOffset != 0) {
	u32 visibleTextOffset[pageCount] @ visibleTextLutOffset;
    }
};

SectionBin section @ 0x00;

u32 fileSize = std::mem::size();
u32 parsedSize = $;
if (parsedSize != fileSize) {
    std::warning(std::format("Unparsed data detected: {} bytes remaining at offset 0x{:X}", fileSize - parsedSize, parsedSize));
}
```

