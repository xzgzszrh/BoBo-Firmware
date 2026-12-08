#pragma once
// Line breaking of GfxRenderer::wrappedText (BoBoOS 2.6): greedy, at spaces and at the
// CJK break opportunities of freeink::ui::textbreak (freeink-sdk FreeInkUICore.h), which
// FreeInkUI's layoutText uses to measure the rows (list subtitles) this then draws; the two
// must split every line alike (test/text_wrap checks them against each other).
//
// A line may break at a space, or between two code points when either is a Han, Kana,
// CJK-punctuation or fullwidth character (utf8IsCjkBreakable without Hangul, which is
// space-delimited) -- never before closing punctuation and never after opening punctuation.
// So a break may fall between any two CJK characters and before/after a Latin word; a Latin
// word is split (by characters) only when it alone is wider than the line. Lines never start
// with a space; '\n' is an ordinary character here (callers split paragraphs themselves).
#include <Utf8.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace textwrap {

inline bool cjk(const uint32_t cp) { return utf8IsCjkBreakable(cp) && !utf8IsHangul(cp); }

// Never starts a line (the same set as freeink::ui::textbreak::closing).
inline bool closing(const uint32_t cp) {
  switch (cp) {
    case ',': case '.': case ';': case ':': case '?': case '!': case ')': case ']': case '}': case '%':
    case 0x00B7: case 0x2019: case 0x201D: case 0x2026: case 0x3001: case 0x3002: case 0x3009:
    case 0x300B: case 0x300D: case 0x300F: case 0x3011: case 0x3015: case 0x30FB: case 0xFF01:
    case 0xFF05: case 0xFF09: case 0xFF0C: case 0xFF0E: case 0xFF1A: case 0xFF1B: case 0xFF1F:
    case 0xFF3D: case 0xFF5D:
      return true;
    default:
      return false;
  }
}

// Never ends a line (the same set as freeink::ui::textbreak::opening).
inline bool opening(const uint32_t cp) {
  switch (cp) {
    case '(': case '[': case '{': case 0x2018: case 0x201C: case 0x3008: case 0x300A: case 0x300C:
    case 0x300E: case 0x3010: case 0x3014: case 0xFF08: case 0xFF3B: case 0xFF5B:
      return true;
    default:
      return false;
  }
}

// A line may break between `before` and `after` (neither a space).
inline bool allowed(const uint32_t before, const uint32_t after) {
  if (closing(after) || opening(before)) return false;
  return cjk(before) || cjk(after);
}

// End (byte offset) of the run starting at `from`: the next break opportunity, a space or the
// end of the text. A run holds at least one code point.
inline size_t runEnd(const std::string& s, const size_t from) {
  size_t i = from;
  uint32_t prev = 0;
  bool first = true;
  while (i < s.size() && s[i] != ' ') {
    const auto* p = reinterpret_cast<const unsigned char*>(s.c_str()) + i;
    const auto* next = p;
    const uint32_t cp = utf8NextCodepoint(&next);
    if (next == p) break;  // cannot happen inside the string; never loop forever
    if (!first && allowed(prev, cp)) break;
    prev = cp;
    first = false;
    i += static_cast<size_t>(next - p);
  }
  return i;
}

// `widthOf(const std::string&) -> int` measures a candidate line; the last allowed line takes
// the rest of the text through `lastLine(const std::string& rest) -> std::string` (ellipsis).
template <typename Width, typename Last>
std::vector<std::string> wrap(const std::string& s, const int maxWidth, const int maxLines, Width widthOf,
                              Last lastLine) {
  std::vector<std::string> lines;
  if (maxWidth <= 0 || maxLines <= 0) return lines;
  size_t pos = 0;
  while (true) {
    while (pos < s.size() && s[pos] == ' ') ++pos;
    if (pos >= s.size()) break;
    if (static_cast<int>(lines.size()) == maxLines - 1) {
      lines.push_back(lastLine(s.substr(pos)));
      break;
    }
    // Greedy: extend to the next break opportunity while the line still fits.
    size_t fit = pos;
    size_t scan = pos;
    while (true) {
      const size_t end = runEnd(s, scan);
      if (widthOf(s.substr(pos, end - pos)) > maxWidth) break;
      fit = end;
      scan = end;
      while (scan < s.size() && s[scan] == ' ') ++scan;
      if (scan >= s.size()) break;
    }
    if (fit == pos) {
      // One run wider than the line (a long Latin word, a file name): split it by characters,
      // at least one code point per line.
      const size_t run = runEnd(s, pos);
      size_t cut = pos;
      while (cut < run) {
        size_t next = cut + 1;
        while (next < run && (static_cast<unsigned char>(s[next]) & 0xC0) == 0x80) ++next;
        if (cut > pos && widthOf(s.substr(pos, next - pos)) > maxWidth) break;
        cut = next;
      }
      fit = cut;
    }
    lines.push_back(s.substr(pos, fit - pos));
    pos = fit;
  }
  return lines;
}

}  // namespace textwrap
