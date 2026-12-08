#pragma once

#include <cstddef>
#include <cstdint>

// What a font file on the card is and which Chinese it can draw, from its sfnt
// header, table directory and cmap (no FreeType face is opened). Used by the
// web upload (accept, report coverage), the font list and the registry (the
// firmware's FreeType has no CFF driver: such files are named, not listed).
struct FontCoverageInfo {
  enum class Outline : uint8_t { Unknown, TrueType, Cff, CpFont, NotFont };
  Outline outline = Outline::Unknown;
  bool collection = false;  // 'ttcf': the first face was inspected
  bool cmapRead = false;
  uint32_t hanzi = 0;   // CJK Unified Ideographs (U+4E00..9FFF) with a glyph
  uint16_t gb2312 = 0;  // of the 6763 GB2312 hanzi

  uint16_t gb2312Permille() const { return static_cast<uint16_t>(static_cast<uint32_t>(gb2312) * 1000 / kGb2312Hanzi); }
  // Fewer hanzi than the 3500 most common characters: better as a 西文 (Latin) font.
  bool latinOnlySuggested() const { return cmapRead && hanzi < kLatinOnlyBelow; }

  static constexpr uint16_t kGb2312Hanzi = 6763;
  static constexpr uint32_t kLatinOnlyBelow = 3500;
};

namespace fontcoverage {

// Outline only: header and table directory (a few hundred bytes).
FontCoverageInfo::Outline sniffOutline(const char* path, bool* collection = nullptr);

// Outline and cmap coverage. False when the file cannot be read; a file that is
// no font comes back as Outline::NotFont with true.
bool analyze(const char* path, FontCoverageInfo& out);

// <familyDir>/coverage.txt caches analyze() of the family's regular file.
bool loadCached(const char* familyDir, FontCoverageInfo& out);
void saveCached(const char* familyDir, const FontCoverageInfo& info);

const char* outlineName(FontCoverageInfo::Outline outline);

}  // namespace fontcoverage
