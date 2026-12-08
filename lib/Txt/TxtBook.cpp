// TXT/Markdown books: one streaming scan splits the file into virtual chapters
// (heading lines, else fixed-size parts) and records their source byte offsets; each
// chapter is converted to XHTML later by reading only its own byte range.
#include "TxtBook.h"

#include <Arduino.h>
#include <BufferedFile.h>
#include <FsHelpers.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <Serialization.h>
#include <Utf8.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>

#include "TxtHeading.h"
#include <bobo/time.h>
namespace txt {
namespace {
constexpr char INDEX_FILE[] = "/txt.idx";
constexpr char TOC_FILE[] = "/txt.toc";
constexpr char INDEX_TMP_FILE[] = "/txt.idx.tmp";
constexpr char TOC_TMP_FILE[] = "/txt.toc.tmp";
constexpr char INDEX_MAGIC[4] = {'B', 'T', 'X', 'I'};
// Bump when the index layout, the split rules or the generated XHTML change: a stale
// index rebuilds the book's whole cache (book.bin, html/, sections/).
// 2: a line's own leading indentation is dropped; the reader's 首行缩进 indents every paragraph.
constexpr uint8_t INDEX_VERSION = 2;
constexpr size_t HEADER_SIZE = 28;
constexpr uint8_t FLAG_MARKDOWN = 1 << 0;
constexpr uint8_t FLAG_MOSTLY_CJK = 1 << 1;
// The book has real chapter headings: chapters without one continue the previous TOC entry.
constexpr uint8_t FLAG_HEADED = 1 << 2;
// Paragraphs are separated by blank lines, so only a run of two or more marks a break.
constexpr uint8_t FLAG_BLANK_SEPARATED = 1 << 3;

constexpr size_t READ_BUFFER_SIZE = 8192;
constexpr size_t HTML_BUFFER_SIZE = 4096;
constexpr size_t RECORD_BUFFER_SIZE = 1024;
constexpr size_t HASH_BYTES = 1024;
// Heading candidates are judged on the first bytes of a line after its indentation.
constexpr size_t LINE_PREFIX_CAP = 192;
constexpr size_t TITLE_CAP = 128;

// Books without chapter headings are cut into parts of about this size, at a line end.
constexpr uint32_t PART_BYTES = 28 * 1024;
// A headed chapter longer than this is continued in a further spine entry.
constexpr uint32_t MAX_CHAPTER_BYTES = 96 * 1024;
// A heading this close after the previous one (a contents list at the top of the file,
// "第一卷" right before "第一章") shares its chapter instead of starting an empty one.
constexpr uint32_t MIN_CHAPTER_BODY = 192;
constexpr uint32_t MIN_HEADED_CHAPTERS = 2;
constexpr uint32_t MAX_CHAPTERS = 8000;

struct Header {
  Encoding encoding = Encoding::Utf8;
  uint8_t flags = 0;
  uint32_t sourceSize = 0;
  uint32_t sourceHash = 0;
  uint32_t chapterCount = 0;
  uint32_t tocCount = 0;
  uint32_t volumeCount = 0;
};

void putU32(uint8_t* p, const uint32_t v) { memcpy(p, &v, sizeof(v)); }

uint32_t getU32(const uint8_t* p) {
  uint32_t v;
  memcpy(&v, p, sizeof(v));
  return v;
}

void encodeHeader(const Header& h, uint8_t (&out)[HEADER_SIZE]) {
  memcpy(out, INDEX_MAGIC, sizeof(INDEX_MAGIC));
  out[4] = INDEX_VERSION;
  out[5] = static_cast<uint8_t>(h.encoding);
  out[6] = h.flags;
  out[7] = 0;
  putU32(out + 8, h.sourceSize);
  putU32(out + 12, h.sourceHash);
  putU32(out + 16, h.chapterCount);
  putU32(out + 20, h.tocCount);
  putU32(out + 24, h.volumeCount);
}

bool readHeader(bobo::storage::File& file, Header& h) {
  uint8_t raw[HEADER_SIZE];
  if (!file.seek(0) || file.read(raw, HEADER_SIZE) != static_cast<int>(HEADER_SIZE)) return false;
  if (memcmp(raw, INDEX_MAGIC, sizeof(INDEX_MAGIC)) != 0 || raw[4] != INDEX_VERSION ||
      raw[5] > static_cast<uint8_t>(Encoding::Gb18030)) {
    return false;
  }
  h.encoding = static_cast<Encoding>(raw[5]);
  h.flags = raw[6];
  h.sourceSize = getU32(raw + 8);
  h.sourceHash = getU32(raw + 12);
  h.chapterCount = getU32(raw + 16);
  h.tocCount = getU32(raw + 20);
  h.volumeCount = getU32(raw + 24);
  return h.chapterCount > 0 && h.chapterCount <= MAX_CHAPTERS;
}

bool openIndex(const std::string& cacheDir, bobo::storage::File& file, Header& h) {
  const std::string path = cacheDir + INDEX_FILE;
  if (!bobo::storage::exists(path.c_str()) || !bobo::storage::openFileForRead("TXT", path, file)) return false;
  return readHeader(file, h);
}

// FNV-1a over the first HASH_BYTES of the source: with the size, detects a replaced file.
bool hashSourceHead(bobo::storage::File& source, uint32_t& hash) {
  if (!source.seek(0)) return false;
  hash = 2166136261u;
  uint8_t chunk[128];
  size_t total = 0;
  while (total < HASH_BYTES) {
    const int got = source.read(chunk, std::min(sizeof(chunk), HASH_BYTES - total));
    if (got < 0) return false;
    if (got == 0) break;
    for (int i = 0; i < got; ++i) {
      hash ^= chunk[i];
      hash *= 16777619u;
    }
    total += static_cast<size_t>(got);
  }
  return true;
}

bool chapterRange(const std::string& cacheDir, const uint32_t index, Header& h, uint32_t& start, uint32_t& end) {
  bobo::storage::File file;
  if (!openIndex(cacheDir, file, h) || index >= h.chapterCount) return false;
  uint8_t raw[8];
  if (!file.seek(HEADER_SIZE + static_cast<size_t>(index) * sizeof(uint32_t)) ||
      file.read(raw, sizeof(raw)) != static_cast<int>(sizeof(raw))) {
    return false;
  }
  start = getU32(raw);
  end = getU32(raw + 4);
  return start <= end && end <= h.sourceSize;
}

size_t encodeUtf8(const uint32_t cp, char* out) {
  if (cp < 0x80) {
    out[0] = static_cast<char>(cp);
    return 1;
  }
  if (cp < 0x800) {
    out[0] = static_cast<char>(0xC0 | (cp >> 6));
    out[1] = static_cast<char>(0x80 | (cp & 0x3F));
    return 2;
  }
  if (cp < 0x10000) {
    out[0] = static_cast<char>(0xE0 | (cp >> 12));
    out[1] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out[2] = static_cast<char>(0x80 | (cp & 0x3F));
    return 3;
  }
  out[0] = static_cast<char>(0xF0 | (cp >> 18));
  out[1] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
  out[2] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
  out[3] = static_cast<char>(0x80 | (cp & 0x3F));
  return 4;
}

bool isCjk(const uint32_t cp) {
  return (cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0x3400 && cp <= 0x4DBF) || (cp >= 0x3040 && cp <= 0x30FF) ||
         (cp >= 0xAC00 && cp <= 0xD7AF) || (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0x20000 && cp <= 0x323AF);
}

bool endsSentence(const uint32_t cp) {
  return cp == U'。' || cp == U'！' || cp == U'？' || cp == U'…' || cp == U'”' || cp == U'」' || cp == '.' ||
         cp == '!' || cp == '?' || cp == '"';
}

bool isLineBreak(const uint32_t cp) { return cp == '\n' || cp == '\r' || cp == 0x2028 || cp == 0x2029; }

// Text the XML parser accepts: no C0/C1 controls, surrogates or non-characters. 0 drops.
uint32_t sanitize(const uint32_t cp) {
  if (cp == '\t') return cp;
  if (cp == 0x0B || cp == 0x0C) return ' ';
  if (cp < 0x20 || cp == 0x7F || (cp >= 0x80 && cp <= 0x9F) || cp == 0xFEFF) return 0;
  if ((cp >= 0xD800 && cp <= 0xDFFF) || cp == 0xFFFE || cp == 0xFFFF || cp > 0x10FFFF) return 0xFFFD;
  return cp;
}

// Walks the decoded text line by line (CR, LF and CRLF all end a line) and calls
// sink.codepoint(cp, offset) / sink.endLine(contentEnd, nextLineStart).
template <typename Sink>
bool forEachLine(CodepointReader& reader, Sink& sink) {
  bool pendingCr = false;
  uint32_t cp = 0;
  uint32_t offset = 0;
  while (reader.next(cp, offset)) {
    if (cp == '\n' && pendingCr) {
      pendingCr = false;
      sink.lineStartsAt(reader.position());
      continue;
    }
    pendingCr = cp == '\r';
    if (isLineBreak(cp)) {
      sink.endLine(offset);
      sink.lineStartsAt(reader.position());
      continue;
    }
    sink.codepoint(cp, offset);
  }
  sink.endLine(reader.position());
  return !reader.failed();
}

class Scanner {
 public:
  Scanner(serialization::BufferedFileWriter& offsets, serialization::BufferedFileWriter& toc, const bool markdown)
      : offsets(offsets), toc(toc), markdown(markdown) {}

  void begin(const uint32_t textStart) {
    lineStart = textStart;
    chapterStart = textStart;
    writeOffset(textStart);
    chapterCount = 1;
  }

  void lineStartsAt(const uint32_t offset) { lineStart = offset; }

  void codepoint(const uint32_t cp, const uint32_t offset) {
    // Files without line breaks would otherwise make one enormous chapter: cut inside
    // the line, after a sentence end when there is one.
    if (lineHasContent && chapterCount < MAX_CHAPTERS && offset > chapterStart) {
      const uint32_t size = offset - chapterStart;
      const uint32_t limit = splitLimit();
      if ((size >= limit + limit / 4 && prevSentenceEnd) || size >= 2 * limit) {
        startChapter(offset);
        lineStart = offset;
      }
    }
    if (!lineHasContent) {
      if (isLineSpace(cp)) return;
      lineHasContent = true;
    }
    prevSentenceEnd = endsSentence(cp);
    if (isCjk(cp)) {
      cjk++;
    } else if (cp < 0x80 && isalpha(static_cast<int>(cp))) {
      latin++;
    }
    if (prefixOverflow) return;
    char utf8[4];
    const size_t n = encodeUtf8(cp, utf8);
    if (prefixLen + n > LINE_PREFIX_CAP) {
      prefixOverflow = true;
      return;
    }
    memcpy(prefix + prefixLen, utf8, n);
    prefixLen += n;
  }

  void endLine(const uint32_t contentEnd) {
    if (!lineHasContent) {
      blankRun++;
      resetLine();
      return;
    }
    if (blankRun > 0) blankRuns++;
    blankRun = 0;
    textLines++;

    Heading heading;
    if (!prefixOverflow) heading = classifyHeading(prefix, prefixLen, markdown);
    // Markdown "###" and deeper stay inside their chapter.
    if (heading.markdownLevel > 2) heading.kind = HeadingKind::None;
    if (heading.kind != HeadingKind::None) {
      onHeading(heading);
    } else {
      if (splitPending && chapterCount < MAX_CHAPTERS && lineStart > chapterStart) startChapter(lineStart);
      chapterBody += contentEnd - lineStart;
    }
    if (contentEnd - chapterStart >= splitLimit()) splitPending = true;
    resetLine();
  }

  void finish(const uint32_t sourceSize) { writeOffset(sourceSize); }

  void fillHeader(Header& h) const {
    h.chapterCount = chapterCount;
    h.tocCount = tocCount;
    h.volumeCount = volumeCount;
    h.flags = 0;
    if (markdown) h.flags |= FLAG_MARKDOWN;
    if (cjk * 4 > latin) h.flags |= FLAG_MOSTLY_CJK;
    if (headingChapters >= MIN_HEADED_CHAPTERS) h.flags |= FLAG_HEADED;
    if (textLines >= 8 && blankRuns * 2 >= textLines) h.flags |= FLAG_BLANK_SEPARATED;
  }

  uint32_t chapters() const { return chapterCount; }
  uint32_t headings() const { return tocCount; }

 private:
  uint32_t splitLimit() const { return headingChapters >= MIN_HEADED_CHAPTERS ? MAX_CHAPTER_BYTES : PART_BYTES; }

  void writeOffset(const uint32_t offset) { serialization::writePod(offsets, offset); }

  void startChapter(const uint32_t at) {
    writeOffset(at);
    chapterCount++;
    chapterStart = at;
    chapterBody = 0;
    chapterRecords = 0;
    firstKind = HeadingKind::None;
    chapterHasHeading = false;
    splitPending = false;
  }

  void onHeading(const Heading& heading) {
    if (chapterBody >= MIN_CHAPTER_BODY && chapterCount < MAX_CHAPTERS && lineStart > chapterStart) {
      startChapter(lineStart);
      chapterHasHeading = true;
      headingChapters++;
      addRecord(heading);
      return;
    }
    if (chapterRecords == 0) {
      addRecord(heading);
      if (!chapterHasHeading) {
        chapterHasHeading = true;
        headingChapters++;
      }
    } else if (chapterRecords == 1 && firstKind == HeadingKind::Volume && heading.kind != HeadingKind::Volume) {
      addRecord(heading);
    }
  }

  // txt.toc record: u32 spine, u8 kind, u8 markdownLevel, u16 titleLen, title bytes.
  void addRecord(const Heading& heading) {
    const size_t len = normalizeTitle(prefix + heading.titleStart, heading.titleLen, title, sizeof(title));
    if (len == 0) return;
    const uint32_t spine = chapterCount - 1;
    serialization::writePod(toc, spine);
    serialization::writePod(toc, static_cast<uint8_t>(heading.kind));
    serialization::writePod(toc, heading.markdownLevel);
    serialization::writePod(toc, static_cast<uint16_t>(len));
    toc.write(title, len);
    tocCount++;
    if (heading.kind == HeadingKind::Volume) volumeCount++;
    if (chapterRecords == 0) firstKind = heading.kind;
    chapterRecords++;
  }

  void resetLine() {
    lineHasContent = false;
    prefixOverflow = false;
    prefixLen = 0;
    prevSentenceEnd = false;
  }

  serialization::BufferedFileWriter& offsets;
  serialization::BufferedFileWriter& toc;
  const bool markdown;

  uint32_t lineStart = 0;
  uint32_t chapterStart = 0;
  uint32_t chapterBody = 0;
  uint32_t chapterCount = 0;
  uint32_t headingChapters = 0;
  uint32_t tocCount = 0;
  uint32_t volumeCount = 0;
  uint32_t cjk = 0;
  uint32_t latin = 0;
  uint32_t textLines = 0;
  uint32_t blankRuns = 0;
  uint32_t blankRun = 0;
  uint8_t chapterRecords = 0;
  HeadingKind firstKind = HeadingKind::None;
  bool chapterHasHeading = false;
  bool splitPending = false;
  bool lineHasContent = false;
  bool prefixOverflow = false;
  bool prevSentenceEnd = false;
  size_t prefixLen = 0;
  char prefix[LINE_PREFIX_CAP];
  char title[TITLE_CAP];
};

class HtmlWriter {
 public:
  HtmlWriter(Print& out, uint8_t* buffer, const size_t capacity) : out(out), buffer(buffer), capacity(capacity) {}

  void raw(const char* s) {
    while (*s) byte(static_cast<uint8_t>(*s++));
  }

  // UTF-8 text with the XML specials escaped.
  void text(const char* s, const size_t len) {
    for (size_t i = 0; i < len; ++i) {
      const char c = s[i];
      if (c == '&') {
        raw("&amp;");
      } else if (c == '<') {
        raw("&lt;");
      } else if (c == '>') {
        raw("&gt;");
      } else {
        byte(static_cast<uint8_t>(c));
      }
    }
  }

  void codepoint(const uint32_t cp) {
    char utf8[4];
    text(utf8, encodeUtf8(cp, utf8));
  }

  bool flush() {
    if (fill > 0) {
      ok = ok && out.write(buffer, fill) == fill;
      fill = 0;
    }
    return ok;
  }

 private:
  void byte(const uint8_t b) {
    buffer[fill++] = b;
    if (fill == capacity) flush();
  }

  Print& out;
  uint8_t* const buffer;
  const size_t capacity;
  size_t fill = 0;
  bool ok = true;
};

// One chapter -> XHTML: a <p> per text line, recognised headings as <h3>, a <br/> for
// a paragraph break made of blank lines. A line's own leading indentation (full-width or
// ASCII spaces, tabs) is dropped: the reader's 首行缩进 indents every paragraph alike, so the
// setting works on indented and unindented files, with or without the book's style.
class ChapterConverter {
 public:
  ChapterConverter(HtmlWriter& writer, const bool markdown, const bool blankSeparated)
      : writer(writer), markdown(markdown), breakAfterBlankLines(blankSeparated ? 2 : 1) {}

  void lineStartsAt(uint32_t) {}

  void codepoint(uint32_t cp, uint32_t) {
    cp = sanitize(cp);
    if (cp == 0) return;
    if (!lineHasContent) {
      if (isLineSpace(cp)) return;
      lineHasContent = true;
    }
    if (streaming) {
      writer.codepoint(cp);
      return;
    }
    char utf8[4];
    const size_t n = encodeUtf8(cp, utf8);
    if (prefixLen + n > LINE_PREFIX_CAP) {
      // Too long for a heading: a paragraph, streamed straight through.
      openParagraph();
      writer.text(prefix, prefixLen);
      writer.text(utf8, n);
      streaming = true;
      return;
    }
    memcpy(prefix + prefixLen, utf8, n);
    prefixLen += n;
  }

  void endLine(uint32_t) {
    if (!lineHasContent) {
      blankRun++;
      resetLine();
      return;
    }
    if (streaming) {
      writer.raw("</p>\n");
      resetLine();
      return;
    }
    const Heading heading = classifyHeading(prefix, prefixLen, markdown);
    if (heading.kind != HeadingKind::None) {
      separate();
      writer.raw("<h3>");
      writer.text(prefix + heading.titleStart, heading.titleLen);
      writer.raw("</h3>\n");
      emitted = true;
    } else {
      openParagraph();
      writer.text(prefix, trimTrailingSpace(prefix, prefixLen));
      writer.raw("</p>\n");
    }
    resetLine();
  }

  void finish() {
    if (!emitted) writer.raw("<p>&#160;</p>\n");
  }

 private:
  void separate() {
    if (emitted && blankRun >= breakAfterBlankLines) writer.raw("<br/>\n");
    blankRun = 0;
  }

  void openParagraph() {
    separate();
    writer.raw("<p>");
    emitted = true;
  }

  void resetLine() {
    lineHasContent = false;
    streaming = false;
    prefixLen = 0;
  }

  HtmlWriter& writer;
  const bool markdown;
  const uint32_t breakAfterBlankLines;
  uint32_t blankRun = 0;
  bool emitted = false;
  bool lineHasContent = false;
  bool streaming = false;
  size_t prefixLen = 0;
  char prefix[LINE_PREFIX_CAP];
};

struct TocRecord {
  uint32_t spine = 0;
  HeadingKind kind = HeadingKind::None;
  uint8_t markdownLevel = 0;
  std::string title;
};

bool readTocRecord(serialization::BufferedFileReader& in, TocRecord& record) {
  uint8_t head[8];
  if (in.read(head, sizeof(head)) != sizeof(head)) return false;
  record.spine = getU32(head);
  record.kind = static_cast<HeadingKind>(head[4]);
  record.markdownLevel = head[5];
  const uint16_t len = static_cast<uint16_t>(head[6] | (head[7] << 8));
  if (len == 0 || len >= TITLE_CAP) return false;
  record.title.resize(len);
  return in.read(&record.title[0], len) == len;
}

bool trimToken(std::string& s, const bool front, const char* token) {
  const size_t n = strlen(token);
  if (s.size() < n) return false;
  if (front ? s.compare(0, n, token) == 0 : s.compare(s.size() - n, n, token) == 0) {
    s.erase(front ? 0 : s.size() - n, n);
    return true;
  }
  return false;
}

// Strips separators and brackets around a title/author taken from a file name.
void trimDecoration(std::string& s) {
  static constexpr const char* kTokens[] = {" ",  "_",  "-",  ".",  ":",  "(",  ")",  "[", "]",
                                            "：", "（", "）", "【", "】", "　", "，", ","};
  for (const bool front : {true, false}) {
    bool trimmed = true;
    while (trimmed && !s.empty()) {
      trimmed = false;
      for (const char* token : kTokens) {
        if (trimToken(s, front, token)) {
          trimmed = true;
          break;
        }
      }
    }
  }
}
}  // namespace

bool isPlainTextBook(const std::string_view path) { return FsHelpers::hasPlainTextBookExtension(path); }

std::string chapterHref(const uint32_t index) { return "c" + std::to_string(index) + ".html"; }

bool parseChapterHref(const std::string_view href, uint32_t& index) {
  constexpr std::string_view suffix = ".html";
  if (href.size() < 2 + suffix.size() || href[0] != 'c' || href.substr(href.size() - suffix.size()) != suffix) {
    return false;
  }
  const std::string_view digits = href.substr(1, href.size() - 1 - suffix.size());
  if (digits.empty() || digits.size() > 6) return false;
  uint32_t value = 0;
  for (const char c : digits) {
    if (c < '0' || c > '9') return false;
    value = value * 10 + static_cast<uint32_t>(c - '0');
  }
  index = value;
  return true;
}

bool isIndexCurrent(const std::string& sourcePath, const std::string& cacheDir) {
  bobo::storage::File index;
  Header h;
  if (!openIndex(cacheDir, index, h)) return false;
  index.close();
  bobo::storage::File source;
  uint32_t hash = 0;
  if (!bobo::storage::openFileForRead("TXT", sourcePath, source) || source.fileSize64() != h.sourceSize ||
      !hashSourceHead(source, hash) || hash != h.sourceHash) {
    LOG_DBG("TXT", "Index stale for %s", sourcePath.c_str());
    return false;
  }
  return h.tocCount == 0 || bobo::storage::exists((cacheDir + TOC_FILE).c_str());
}

bool readIndexInfo(const std::string& cacheDir, IndexInfo& info) {
  bobo::storage::File index;
  Header h;
  if (!openIndex(cacheDir, index, h)) return false;
  info.encoding = h.encoding;
  info.chapterCount = h.chapterCount;
  info.mostlyCjk = (h.flags & FLAG_MOSTLY_CJK) != 0;
  return true;
}

void removeIndex(const std::string& cacheDir) {
  for (const char* name : {INDEX_FILE, TOC_FILE, INDEX_TMP_FILE, TOC_TMP_FILE}) {
    const std::string path = cacheDir + name;
    if (bobo::storage::exists(path.c_str())) bobo::storage::remove(path.c_str());
  }
}

bool buildIndex(const std::string& sourcePath, const std::string& cacheDir) {
  const uint32_t started = bobo::time::millis();
  bobo::storage::File source;
  if (!bobo::storage::openFileForRead("TXT", sourcePath, source)) return false;
  const uint64_t size64 = source.fileSize64();
  if (size64 >= UINT32_MAX) {
    LOG_ERR("TXT", "File too large: %s", sourcePath.c_str());
    return false;
  }
  const auto sourceSize = static_cast<uint32_t>(size64);

  auto buffer = makeUniqueNoThrow<uint8_t[]>(READ_BUFFER_SIZE);
  if (!buffer) {
    LOG_ERR("TXT", "OOM: index read buffer");
    return false;
  }
  Header header;
  header.sourceSize = sourceSize;
  if (!hashSourceHead(source, header.sourceHash)) return false;
  uint32_t bom = 0;
  header.encoding = detectEncoding(source, buffer.get(), READ_BUFFER_SIZE, bom);
  const bool markdown = FsHelpers::hasMarkdownExtension(sourcePath);

  const std::string indexTmp = cacheDir + INDEX_TMP_FILE;
  const std::string tocTmp = cacheDir + TOC_TMP_FILE;
  bobo::storage::File indexFile;
  bobo::storage::File tocFile;
  if (!bobo::storage::openFileForWrite("TXT", indexTmp, indexFile) || !bobo::storage::openFileForWrite("TXT", tocTmp, tocFile)) {
    return false;
  }

  bool ok = false;
  {
    serialization::BufferedFileWriter offsetsOut(indexFile, RECORD_BUFFER_SIZE);
    serialization::BufferedFileWriter tocOut(tocFile, RECORD_BUFFER_SIZE);
    const uint8_t placeholder[HEADER_SIZE] = {};
    offsetsOut.write(placeholder, sizeof(placeholder));
    // The scanner's line buffers stay off the caller's stack.
    auto scanner = makeUniqueNoThrow<Scanner>(offsetsOut, tocOut, markdown);
    if (!scanner) {
      LOG_ERR("TXT", "OOM: index scanner");
    } else {
      CodepointReader reader(source, header.encoding, buffer.get(), READ_BUFFER_SIZE);
      if (reader.begin(bom, sourceSize)) {
        scanner->begin(bom);
        ok = forEachLine(reader, *scanner);
        scanner->finish(sourceSize);
        scanner->fillHeader(header);
      }
    }
    ok = offsetsOut.flush() && ok;
    ok = tocOut.flush() && ok;
  }
  if (ok) {
    uint8_t raw[HEADER_SIZE];
    encodeHeader(header, raw);
    ok = indexFile.seek(0) && indexFile.write(raw, HEADER_SIZE) == HEADER_SIZE;
  }
  // Explicit close() before rename/remove.
  ok = indexFile.close() && ok;
  ok = tocFile.close() && ok;
  if (!ok) {
    LOG_ERR("TXT", "Failed to index %s", sourcePath.c_str());
    bobo::storage::remove(indexTmp.c_str());
    bobo::storage::remove(tocTmp.c_str());
    return false;
  }
  // The index is promoted last: its presence marks a complete build.
  const std::string indexPath = cacheDir + INDEX_FILE;
  const std::string tocPath = cacheDir + TOC_FILE;
  for (const std::string* path : {&indexPath, &tocPath}) {
    if (bobo::storage::exists(path->c_str())) bobo::storage::remove(path->c_str());
  }
  if (!bobo::storage::rename(tocTmp.c_str(), tocPath.c_str()) || !bobo::storage::rename(indexTmp.c_str(), indexPath.c_str())) {
    LOG_ERR("TXT", "Failed to promote index for %s", sourcePath.c_str());
    removeIndex(cacheDir);
    return false;
  }
  LOG_INF("TXT", "Indexed %s: %s, %u bytes, %u chapters, %u headings, flags 0x%02x, %lu ms", sourcePath.c_str(),
          encodingName(header.encoding), static_cast<unsigned>(sourceSize), static_cast<unsigned>(header.chapterCount),
          static_cast<unsigned>(header.tocCount), header.flags, bobo::time::millis() - started);
  return true;
}

bool forEachChapter(const std::string& cacheDir, void* ctx, const ChapterFn fn) {
  bobo::storage::File file;
  Header h;
  if (!openIndex(cacheDir, file, h) || !file.seek(HEADER_SIZE)) return false;
  serialization::BufferedFileReader in(file, RECORD_BUFFER_SIZE);
  uint32_t previous = 0;
  if (in.read(&previous, sizeof(previous)) != sizeof(previous)) return false;
  for (uint32_t i = 0; i < h.chapterCount; ++i) {
    uint32_t next = 0;
    if (in.read(&next, sizeof(next)) != sizeof(next) || next < previous || next > h.sourceSize) {
      LOG_ERR("TXT", "Corrupt chapter index in %s", cacheDir.c_str());
      return false;
    }
    fn(ctx, i, std::max<uint32_t>(1, next - previous));
    previous = next;
  }
  return true;
}

bool forEachTocEntry(const std::string& cacheDir, const std::string& bookTitle, void* ctx, const TocFn fn) {
  bobo::storage::File file;
  Header h;
  if (!openIndex(cacheDir, file, h)) return false;
  file.close();
  const bool headed = (h.flags & FLAG_HEADED) != 0;
  const bool markdown = (h.flags & FLAG_MARKDOWN) != 0;
  const bool nested = h.volumeCount > 0;

  bobo::storage::File tocFile;
  std::unique_ptr<serialization::BufferedFileReader> in;
  if (h.tocCount > 0) {
    if (!bobo::storage::openFileForRead("TXT", cacheDir + TOC_FILE, tocFile)) return false;
    in = makeUniqueNoThrow<serialization::BufferedFileReader>(tocFile, RECORD_BUFFER_SIZE);
    if (!in) {
      LOG_ERR("TXT", "OOM: TOC reader");
      return false;
    }
  }
  TocRecord record;
  uint32_t remaining = h.tocCount;
  const auto nextRecord = [&]() {
    if (remaining == 0) return false;
    remaining--;
    return readTocRecord(*in, record);
  };
  bool have = nextRecord();
  char partTitle[64];
  for (uint32_t spine = 0; spine < h.chapterCount; ++spine) {
    bool any = false;
    while (have && record.spine <= spine) {
      if (record.spine == spine) {
        uint8_t level = 1;
        if (markdown) {
          level = record.markdownLevel > 1 ? 2 : 1;
        } else if (nested && record.kind != HeadingKind::Volume) {
          level = 2;
        }
        fn(ctx, spine, level, record.title);
        any = true;
      }
      have = nextRecord();
    }
    if (any) continue;
    if (headed) {
      if (spine == 0) fn(ctx, 0, 1, bookTitle);
      continue;
    }
    snprintf(partTitle, sizeof(partTitle), tr(STR_TXT_PART), static_cast<unsigned>(spine + 1));
    fn(ctx, spine, 1, partTitle);
  }
  return true;
}

bool chapterSize(const std::string& cacheDir, const uint32_t index, size_t& size) {
  Header h;
  uint32_t start = 0;
  uint32_t end = 0;
  if (!chapterRange(cacheDir, index, h, start, end)) return false;
  size = end - start;
  return true;
}

bool streamChapterHtml(const std::string& sourcePath, const std::string& cacheDir, const uint32_t index, Print& out) {
  Header h;
  uint32_t start = 0;
  uint32_t end = 0;
  if (!chapterRange(cacheDir, index, h, start, end)) {
    LOG_ERR("TXT", "No chapter %u in index of %s", static_cast<unsigned>(index), sourcePath.c_str());
    return false;
  }
  bobo::storage::File source;
  if (!bobo::storage::openFileForRead("TXT", sourcePath, source)) return false;
  if (source.fileSize64() != h.sourceSize) {
    LOG_ERR("TXT", "Source changed since indexing: %s", sourcePath.c_str());
    return false;
  }

  auto readBuffer = makeUniqueNoThrow<uint8_t[]>(READ_BUFFER_SIZE);
  auto htmlBuffer = makeUniqueNoThrow<uint8_t[]>(HTML_BUFFER_SIZE);
  if (!readBuffer || !htmlBuffer) {
    LOG_ERR("TXT", "OOM: chapter conversion buffers");
    return false;
  }
  HtmlWriter writer(out, htmlBuffer.get(), HTML_BUFFER_SIZE);
  auto converter = makeUniqueNoThrow<ChapterConverter>(writer, (h.flags & FLAG_MARKDOWN) != 0,
                                                       (h.flags & FLAG_BLANK_SEPARATED) != 0);
  if (!converter) {
    LOG_ERR("TXT", "OOM: chapter converter");
    return false;
  }

  writer.raw(
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
      "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title></title></head><body>\n");
  CodepointReader reader(source, h.encoding, readBuffer.get(), READ_BUFFER_SIZE);
  if (!reader.begin(start, end) || !forEachLine(reader, *converter)) {
    LOG_ERR("TXT", "Read error converting chapter %u of %s", static_cast<unsigned>(index), sourcePath.c_str());
    return false;
  }
  converter->finish();
  writer.raw("</body></html>\n");
  if (!writer.flush()) {
    LOG_ERR("TXT", "Write error converting chapter %u (disk full?)", static_cast<unsigned>(index));
    return false;
  }
  return true;
}

void titleFromFileName(const std::string& path, std::string& title, std::string& author) {
  const std::string name = FsHelpers::getFileNameWithoutExtension(path);
  title = name;
  author.clear();
  std::string rest = name;
  constexpr char OPEN[] = "《";
  constexpr char CLOSE[] = "》";
  constexpr char AUTHOR[] = "作者";
  if (name.compare(0, strlen(OPEN), OPEN) == 0) {
    const size_t close = name.find(CLOSE, strlen(OPEN));
    if (close != std::string::npos) {
      title = name.substr(strlen(OPEN), close - strlen(OPEN));
      rest = name.substr(close + strlen(CLOSE));
    }
  }
  const size_t key = rest.find(AUTHOR);
  if (key != std::string::npos) {
    author = rest.substr(key + strlen(AUTHOR));
    trimDecoration(author);
    if (title == name) title = name.substr(0, key);
  }
  trimDecoration(title);
  if (title.empty()) title = name;
  title = utf8ComposeNfc(title);
  author = utf8ComposeNfc(author);
}

std::string findCompanionCover(const std::string& sourcePath) {
  const std::string folder = FsHelpers::extractFolderPath(sourcePath);
  const std::string dir = folder == "/" ? "" : folder;
  const std::string base = FsHelpers::getFileNameWithoutExtension(sourcePath);
  static constexpr const char* kExtensions[] = {".jpg", ".jpeg", ".png", ".bmp"};
  for (const std::string& name : {base, std::string("cover")}) {
    for (const char* extension : kExtensions) {
      std::string candidate = dir + "/" + name + extension;
      if (bobo::storage::exists(candidate.c_str())) return candidate;
    }
  }
  return "";
}

}  // namespace txt
