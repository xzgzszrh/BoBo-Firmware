#pragma once

#include <cstdint>

constexpr uint8_t migrateParagraphIndentSpaces(const bool hasSavedWidth, const int savedWidth,
                                               const bool extraParagraphSpacing) {
  if (!hasSavedWidth) return extraParagraphSpacing ? 0 : 2;
  if (savedWidth < 0) return 0;
  return savedWidth > 5 ? 5 : static_cast<uint8_t>(savedWidth);
}

// 段间距 level (0..4 quarter lines) from a settings file: its "paragraphSpacingLevel" when it has one
// (clamped), else the 段落额外间距 switch older firmware wrote (on = 2, half a line, as it always was).
constexpr uint8_t migrateParagraphSpacingLevel(const bool hasSavedLevel, const int savedLevel,
                                               const bool extraParagraphSpacing) {
  if (!hasSavedLevel) return extraParagraphSpacing ? 2 : 0;
  if (savedLevel < 0) return 0;
  return savedLevel > 4 ? 4 : static_cast<uint8_t>(savedLevel);
}
