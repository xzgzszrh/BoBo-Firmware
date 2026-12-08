#pragma once

#include <cstddef>
#include <string>
#include <vector>

class Hyphenator {
 public:
  struct BreakInfo {
    size_t byteOffset;            // Byte position inside the UTF-8 word where a break may occur.
    bool requiresInsertedHyphen;  // true = a visible '-' must be rendered at the break (soft hyphen/fallback).
                                  // false = break occurs at an existing visible separator boundary
                                  //         (explicit '-' or eligible apostrophe contraction boundary).
  };

  // Returns byte offsets where the word may be split.
  //
  // Break sources (in priority order):
  //   1. Explicit hyphens already present in the word (e.g. '-' or soft-hyphen U+00AD).
  //   2. Apostrophe contractions between letters (e.g. all'improvviso). A break at the
  //      apostrophe is allowed only when both sides have at least 3 letters, avoiding short
  //      clitics (e.g. l', d') and contraction tails (e.g. 've, 're, 'll).
  //   3. Fallback every-character splitting (only when includeFallback is true). Used as a
  //      last resort to keep a single oversized word from overflowing the page width.
  static std::vector<BreakInfo> breakOffsets(const std::string& word, bool includeFallback);
};
