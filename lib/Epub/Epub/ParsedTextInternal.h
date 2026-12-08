#pragma once

// Private helpers shared by the ParsedText*.cpp translation units (tokenizing,
// line breaking and line extraction). Not part of the public layout API.

#include <EpdFontFamily.h>
#include <Utf8.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "hyphenation/Hyphenator.h"

class GfxRenderer;

namespace parsedTextDetail {

// Soft hyphen byte pattern used throughout EPUBs (UTF-8 for U+00AD).
constexpr char SOFT_HYPHEN_UTF8[] = "\xC2\xAD";
constexpr size_t SOFT_HYPHEN_BYTES = 2;

// Returns the first rendered codepoint of a word (skipping leading soft hyphens).
inline uint32_t firstCodepoint(const std::string_view word) {
  const auto* ptr = reinterpret_cast<const unsigned char*>(word.data());
  const auto* const end = ptr + word.size();
  while (ptr < end) {
    const uint32_t cp = utf8NextCodepoint(&ptr);
    if (cp == 0) return 0;
    if (cp != 0x00AD) return cp;  // skip soft hyphens
  }
  return 0;
}

// Returns the last codepoint of a word by scanning backward for the start of the last UTF-8 sequence.
inline uint32_t lastCodepoint(const std::string_view word) {
  if (word.empty()) return 0;
  // UTF-8 continuation bytes start with 10xxxxxx; scan backward to find the leading byte.
  size_t i = word.size() - 1;
  while (i > 0 && (static_cast<uint8_t>(word[i]) & 0xC0) == 0x80) {
    --i;
  }
  const auto* ptr = reinterpret_cast<const unsigned char*>(word.data() + i);
  return utf8NextCodepoint(&ptr);
}

inline bool containsSoftHyphen(const std::string_view word) {
  return word.find(SOFT_HYPHEN_UTF8) != std::string_view::npos;
}

// Removes every soft hyphen in-place so rendered glyphs match measured widths.
inline void stripSoftHyphensInPlace(std::string& word) {
  size_t pos = 0;
  while ((pos = word.find(SOFT_HYPHEN_UTF8, pos)) != std::string::npos) {
    word.erase(pos, SOFT_HYPHEN_BYTES);
  }
}

constexpr int scaleSpace(const int advance, const uint8_t wordSpacingPercent) {
  return wordSpacingPercent == 100 ? advance : (advance * wordSpacingPercent + 50) / 100;
}

// Word measurement (defined in ParsedTextLineBreak.cpp).
uint16_t measureWordWidth(const GfxRenderer& renderer, int fontId, std::string_view word, EpdFontFamily::Style style,
                          int8_t characterSpacing, uint8_t wordSpacingPercent, bool appendHyphen = false);
uint16_t measureFocusPrefixAdvance(const GfxRenderer& renderer, int fontId, std::string_view word,
                                   EpdFontFamily::Style style, uint8_t focusBoundary, int8_t characterSpacing);
uint16_t measureFocusWordWidth(const GfxRenderer& renderer, int fontId, std::string_view word,
                               EpdFontFamily::Style style, uint8_t focusBoundary, int8_t characterSpacing,
                               uint8_t wordSpacingPercent, bool appendHyphen = false);

// Line-end split points inside a Hangul word (defined in ParsedText.cpp).
std::vector<Hyphenator::BreakInfo> hangulLineEndBreaks(const std::string& word);

}  // namespace parsedTextDetail
