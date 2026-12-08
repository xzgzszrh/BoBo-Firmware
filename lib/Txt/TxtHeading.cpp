// Chapter-heading recognition for TXT/Markdown books. Pure UTF-8 logic, no I/O.
#include "TxtHeading.h"

#include <strings.h>

#include <cctype>
#include <cstring>
#include <iterator>
#include <string>

namespace txt {
namespace {
// Lines longer than this (in code points) are body text, never headings.
constexpr size_t MAX_HEADING_CODEPOINTS = 50;
constexpr size_t MAX_MARKDOWN_HEADING_CODEPOINTS = 100;
// A title glued to its marker ("第一章风起") or keyword ("番外篇之…") must be short.
constexpr size_t MAX_GLUED_CODEPOINTS = 30;
constexpr size_t MAX_GLUED_SPECIAL_CODEPOINTS = 20;
constexpr size_t MAX_NUMERALS = 12;
constexpr size_t MAX_ENGLISH_HEADING_BYTES = 100;

bool isNumeral(const uint32_t cp) {
  if ((cp >= '0' && cp <= '9') || (cp >= 0xFF10 && cp <= 0xFF19)) return true;
  switch (cp) {
    case U'零':
    case U'〇':
    case U'一':
    case U'二':
    case U'三':
    case U'四':
    case U'五':
    case U'六':
    case U'七':
    case U'八':
    case U'九':
    case U'十':
    case U'百':
    case U'千':
    case U'万':
    case U'萬':
    case U'两':
    case U'兩':
    case U'壹':
    case U'贰':
    case U'貳':
    case U'叁':
    case U'參':
    case U'肆':
    case U'伍':
    case U'陆':
    case U'陸':
    case U'柒':
    case U'捌':
    case U'玖':
    case U'拾':
    case U'佰':
    case U'仟':
      return true;
    default:
      return false;
  }
}

HeadingKind markerKind(const uint32_t cp) {
  switch (cp) {
    case U'章':
    case U'回':
    case U'节':
    case U'節':
    case U'话':
    case U'話':
    case U'幕':
      return HeadingKind::Chapter;
    case U'卷':
    case U'部':
    case U'集':
    case U'篇':
      return HeadingKind::Volume;
    default:
      return HeadingKind::None;
  }
}

// Characters that may separate a chapter marker from its title.
bool isSeparator(const uint32_t cp) {
  if (isLineSpace(cp)) return true;
  switch (cp) {
    case ':':
    case '.':
    case ',':
    case '-':
    case '_':
    case '(':
    case '[':
    case U'：':
    case U'、':
    case U'，':
    case U'．':
    case U'—':
    case U'–':
    case U'·':
    case U'・':
    case U'（':
    case U'【':
    case U'「':
    case U'《':
    case U'〔':
    case U'〈':
      return true;
    default:
      return false;
  }
}

bool isBracket(const uint32_t cp) {
  switch (cp) {
    case '(':
    case ')':
    case '[':
    case ']':
    case U'（':
    case U'）':
    case U'【':
    case U'】':
    case U'〔':
    case U'〕':
      return true;
    default:
      return false;
  }
}

bool isSentencePunct(const uint32_t cp) {
  switch (cp) {
    case U'。':
    case U'，':
    case U'！':
    case U'？':
    case U'；':
    case U'…':
    case ',':
    case ';':
      return true;
    default:
      return false;
  }
}

// Endings that mark a sentence rather than a title ("第一章就这样结束了。").
bool endsLikeSentence(const uint32_t cp) {
  return cp == U'。' || cp == U'，' || cp == U'；' || cp == U'、' || cp == ',' || cp == ';';
}

size_t countCodepoints(const char* s, const size_t len) {
  size_t count = 0;
  for (size_t i = 0; i < len; ++i) {
    if ((static_cast<uint8_t>(s[i]) & 0xC0) != 0x80) count++;
  }
  return count;
}

uint32_t lastCodepoint(const char* s, const size_t len) {
  if (len == 0) return 0;
  size_t start = len - 1;
  while (start > 0 && (static_cast<uint8_t>(s[start]) & 0xC0) == 0x80) start--;
  size_t n = 0;
  return utf8At(s, len, start, n);
}

bool containsSentencePunct(const char* s, const size_t len) {
  for (size_t pos = 0; pos < len;) {
    size_t n = 0;
    if (isSentencePunct(utf8At(s, len, pos, n))) return true;
    pos += n;
  }
  return false;
}

// Bytes of `word` matched at s[pos], or 0.
size_t matchWord(const char* s, const size_t len, const size_t pos, const char32_t* word) {
  size_t p = pos;
  for (; *word; ++word) {
    if (p >= len) return 0;
    size_t n = 0;
    if (utf8At(s, len, p, n) != static_cast<uint32_t>(*word)) return 0;
    p += n;
  }
  return p - pos;
}

size_t skipSpaces(const char* s, const size_t len, size_t pos) {
  while (pos < len) {
    size_t n = 0;
    if (!isLineSpace(utf8At(s, len, pos, n))) break;
    pos += n;
  }
  return pos;
}

size_t skipNumerals(const char* s, const size_t len, size_t pos, size_t& count) {
  count = 0;
  while (pos < len) {
    size_t n = 0;
    if (!isNumeral(utf8At(s, len, pos, n))) break;
    pos += n;
    count++;
  }
  return pos;
}

// "完", "（完）", "未完待续": end-of-chapter notes, not chapter starts.
bool isEndNote(const char* s, const size_t len) {
  char32_t core[5] = {};
  size_t coreLen = 0;
  for (size_t pos = 0; pos < len;) {
    size_t n = 0;
    const uint32_t cp = utf8At(s, len, pos, n);
    pos += n;
    if (isSeparator(cp) || isBracket(cp)) continue;
    if (coreLen == 4) return false;
    core[coreLen++] = static_cast<char32_t>(cp);
  }
  if (coreLen == 0) return false;
  static constexpr const char32_t* kNotes[] = {U"完", U"完结", U"完結", U"结束",    U"結束",
                                               U"终", U"終",   U"待续", U"未完待续"};
  for (const char32_t* note : kNotes) {
    if (std::char_traits<char32_t>::length(note) == coreLen &&
        std::char_traits<char32_t>::compare(note, core, coreLen) == 0) {
      return true;
    }
  }
  return false;
}

// The text after a chapter marker reads as a title (or is absent).
bool acceptTitleTail(const char* s, const size_t len, const size_t pos) {
  if (pos >= len) return true;
  size_t n = 0;
  const uint32_t cp = utf8At(s, len, pos, n);
  if (isSeparator(cp)) {
    return !isEndNote(s + pos, len - pos) && !endsLikeSentence(lastCodepoint(s, len));
  }
  return countCodepoints(s, len) <= MAX_GLUED_CODEPOINTS && !containsSentencePunct(s, len);
}

// 第[number][marker]...
HeadingKind classifyNumbered(const char* s, const size_t len) {
  size_t n = 0;
  if (utf8At(s, len, 0, n) != U'第') return HeadingKind::None;
  size_t pos = skipSpaces(s, len, n);
  size_t numerals = 0;
  pos = skipNumerals(s, len, pos, numerals);
  if (numerals == 0 || numerals > MAX_NUMERALS) return HeadingKind::None;
  pos = skipSpaces(s, len, pos);
  if (pos >= len) return HeadingKind::None;
  const HeadingKind kind = markerKind(utf8At(s, len, pos, n));
  if (kind == HeadingKind::None) return HeadingKind::None;
  return acceptTitleTail(s, len, pos + n) ? kind : HeadingKind::None;
}

HeadingKind classifySpecial(const char* s, const size_t len) {
  // Longest first, so "序章" wins over "序".
  static constexpr const char32_t* kKeywords[] = {U"完本感言", U"大结局", U"大結局", U"序章", U"序言", U"序幕", U"楔子",
                                                  U"引子",     U"引言",   U"前言",   U"番外", U"后记", U"後記", U"后序",
                                                  U"自序",     U"尾声",   U"尾聲",   U"终章", U"終章", U"序"};
  for (const char32_t* keyword : kKeywords) {
    const size_t matched = matchWord(s, len, 0, keyword);
    if (matched == 0) continue;
    size_t numerals = 0;
    size_t pos = skipNumerals(s, len, matched, numerals);
    size_t n = 0;
    if (pos < len) {
      const uint32_t cp = utf8At(s, len, pos, n);
      if (cp == U'篇' || cp == U'章') pos += n;
    }
    if (pos >= len) return HeadingKind::Special;
    const uint32_t next = utf8At(s, len, pos, n);
    if (isSeparator(next)) {
      return endsLikeSentence(lastCodepoint(s, len)) ? HeadingKind::None : HeadingKind::Special;
    }
    // Glued text after common words ("前言不搭后语") is prose.
    const bool proseWord = keyword[1] == 0 || matchWord(s, len, 0, U"前言") || matchWord(s, len, 0, U"引言");
    if (proseWord) return HeadingKind::None;
    return countCodepoints(s, len) <= MAX_GLUED_SPECIAL_CODEPOINTS && !containsSentencePunct(s, len)
               ? HeadingKind::Special
               : HeadingKind::None;
  }
  return HeadingKind::None;
}

bool isRomanNumeral(const char* s, const size_t len) {
  if (len == 0 || len > 7) return false;
  for (size_t i = 0; i < len; ++i) {
    if (!strchr("ivxlcdmIVXLCDM", s[i])) return false;
  }
  return true;
}

bool isNumberWord(const char* s, const size_t len) {
  static constexpr const char* kWords[] = {
      "one",       "two",      "three",    "four",    "five",     "six",      "seven",   "eight",
      "nine",      "ten",      "eleven",   "twelve",  "thirteen", "fourteen", "fifteen", "sixteen",
      "seventeen", "eighteen", "nineteen", "twenty",  "thirty",   "forty",    "fifty",   "sixty",
      "seventy",   "eighty",   "ninety",   "hundred", "first",    "second",   "third",   "last"};
  for (const char* word : kWords) {
    const size_t wordLen = strlen(word);
    if (len >= wordLen && strncasecmp(s, word, wordLen) == 0) return true;
  }
  return false;
}

// "Chapter 12", "PART II", "Book One: …", "Prologue".
HeadingKind classifyEnglish(const char* s, const size_t len) {
  if (len > MAX_ENGLISH_HEADING_BYTES || !isupper(static_cast<unsigned char>(s[0]))) return HeadingKind::None;
  const char last = s[len - 1];
  if (last == ',' || last == ';') return HeadingKind::None;

  struct Numbered {
    const char* word;
    HeadingKind kind;
  };
  static constexpr Numbered kNumbered[] = {{"chapter", HeadingKind::Chapter},
                                           {"part", HeadingKind::Volume},
                                           {"book", HeadingKind::Volume},
                                           {"volume", HeadingKind::Volume},
                                           {"vol.", HeadingKind::Volume}};
  for (const auto& numbered : kNumbered) {
    const size_t wordLen = strlen(numbered.word);
    if (len <= wordLen || strncasecmp(s, numbered.word, wordLen) != 0) continue;
    size_t pos = wordLen;
    if (s[pos] != ' ' && s[pos] != '\t' && numbered.word[wordLen - 1] != '.') return HeadingKind::None;
    while (pos < len && (s[pos] == ' ' || s[pos] == '\t')) pos++;
    const size_t tokenStart = pos;
    while (pos < len && (isalnum(static_cast<unsigned char>(s[pos])) || s[pos] == '-')) pos++;
    const char* token = s + tokenStart;
    const size_t tokenLen = pos - tokenStart;
    bool digits = tokenLen > 0 && tokenLen <= 4;
    for (size_t i = 0; digits && i < tokenLen; ++i) digits = isdigit(static_cast<unsigned char>(token[i])) != 0;
    if (!digits && !isRomanNumeral(token, tokenLen) && !isNumberWord(token, tokenLen)) return HeadingKind::None;
    if (pos >= len) return numbered.kind;
    size_t n = 0;
    return isSeparator(utf8At(s, len, pos, n)) || s[pos] == ')' ? numbered.kind : HeadingKind::None;
  }

  static constexpr const char* kSpecial[] = {"prologue", "epilogue", "interlude", "afterword", "preface", "foreword"};
  for (const char* word : kSpecial) {
    const size_t wordLen = strlen(word);
    if (len < wordLen || strncasecmp(s, word, wordLen) != 0) continue;
    if (len == wordLen) return HeadingKind::Special;
    size_t n = 0;
    return isSeparator(utf8At(s, len, wordLen, n)) ? HeadingKind::Special : HeadingKind::None;
  }
  return HeadingKind::None;
}
}  // namespace

uint32_t utf8At(const char* s, const size_t len, const size_t pos, size_t& n) {
  const auto* p = reinterpret_cast<const uint8_t*>(s) + pos;
  const size_t avail = len - pos;
  const uint8_t b = p[0];
  if (b < 0x80) {
    n = 1;
    return b;
  }
  if ((b & 0xE0) == 0xC0 && avail >= 2) {
    n = 2;
    return ((b & 0x1F) << 6) | (p[1] & 0x3F);
  }
  if ((b & 0xF0) == 0xE0 && avail >= 3) {
    n = 3;
    return ((b & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F);
  }
  if ((b & 0xF8) == 0xF0 && avail >= 4) {
    n = 4;
    return ((b & 0x07) << 18) | ((p[1] & 0x3F) << 12) | ((p[2] & 0x3F) << 6) | (p[3] & 0x3F);
  }
  n = 1;
  return 0xFFFD;
}

bool isLineSpace(const uint32_t cp) {
  return cp == ' ' || cp == '\t' || cp == 0x0B || cp == 0x0C || cp == 0xA0 || cp == 0x1680 ||
         (cp >= 0x2000 && cp <= 0x200B) || cp == 0x202F || cp == 0x205F || cp == 0x3000 || cp == 0xFEFF;
}

size_t trimTrailingSpace(const char* line, size_t len) {
  while (len > 0) {
    size_t start = len - 1;
    while (start > 0 && (static_cast<uint8_t>(line[start]) & 0xC0) == 0x80) start--;
    size_t n = 0;
    if (!isLineSpace(utf8At(line, len, start, n))) break;
    len = start;
  }
  return len;
}

size_t normalizeTitle(const char* title, const size_t len, char* out, const size_t outSize) {
  if (outSize == 0) return 0;
  size_t outLen = 0;
  bool pendingSpace = false;
  for (size_t pos = 0; pos < len;) {
    size_t n = 0;
    const uint32_t cp = utf8At(title, len, pos, n);
    if (isLineSpace(cp) || cp < 0x20) {
      pendingSpace = outLen > 0;
      pos += n;
      continue;
    }
    const size_t need = n + (pendingSpace ? 1 : 0);
    if (outLen + need + 1 > outSize) break;
    if (pendingSpace) out[outLen++] = ' ';
    pendingSpace = false;
    memcpy(out + outLen, title + pos, n);
    outLen += n;
    pos += n;
  }
  out[outLen] = '\0';
  return outLen;
}

Heading classifyHeading(const char* line, size_t len, const bool markdown) {
  Heading heading;
  len = trimTrailingSpace(line, len);
  if (len == 0) return heading;

  if (markdown && line[0] == '#') {
    size_t level = 0;
    while (level < len && line[level] == '#') level++;
    if (level > 6 || level >= len || (line[level] != ' ' && line[level] != '\t')) return heading;
    size_t end = len;
    while (end > level && (line[end - 1] == '#' || line[end - 1] == ' ' || line[end - 1] == '\t')) end--;
    const size_t start = skipSpaces(line, end, level);
    if (start >= end || countCodepoints(line + start, end - start) > MAX_MARKDOWN_HEADING_CODEPOINTS) return heading;
    heading.kind = HeadingKind::Chapter;
    heading.markdownLevel = static_cast<uint8_t>(level);
    heading.titleStart = start;
    heading.titleLen = end - start;
    return heading;
  }

  if (countCodepoints(line, len) > MAX_HEADING_CODEPOINTS) return heading;
  HeadingKind kind = classifyNumbered(line, len);
  if (kind == HeadingKind::None) kind = classifySpecial(line, len);
  if (kind == HeadingKind::None) kind = classifyEnglish(line, len);
  if (kind == HeadingKind::None) return heading;
  heading.kind = kind;
  heading.titleStart = 0;
  heading.titleLen = len;
  return heading;
}

}  // namespace txt
