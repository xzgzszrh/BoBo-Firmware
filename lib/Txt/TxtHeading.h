#pragma once

#include <cstddef>
#include <cstdint>

namespace txt {

enum class HeadingKind : uint8_t { None = 0, Volume = 1, Chapter = 2, Special = 3 };

struct Heading {
  HeadingKind kind = HeadingKind::None;
  // 1..6 for a Markdown "#" heading, else 0.
  uint8_t markdownLevel = 0;
  // Title bytes within the classified line.
  size_t titleStart = 0;
  size_t titleLen = 0;
};

// Classifies one line of UTF-8 text with its leading whitespace already removed:
// "第十二章 …", "第三卷", "楔子", "番外一", "Chapter 7", "PART II", "Prologue", and in
// Markdown files "# …" headings.
Heading classifyHeading(const char* line, size_t len, bool markdown);

// Blank characters that indent or pad TXT lines (ASCII blanks, NBSP, U+3000, BOM, ...).
bool isLineSpace(uint32_t cp);

// Length of `line` without trailing whitespace.
size_t trimTrailingSpace(const char* line, size_t len);

// Copies `title` to `out` (NUL-terminated) with whitespace runs collapsed to one space,
// cut at a UTF-8 boundary to fit `outSize`. Returns the length written.
size_t normalizeTitle(const char* title, size_t len, char* out, size_t outSize);

// Decodes the (valid) UTF-8 code point at s[pos]; `n` receives its byte length.
uint32_t utf8At(const char* s, size_t len, size_t pos, size_t& n);

}  // namespace txt
