#pragma once
// Host double: GfxRenderer.h only names these types.
#include <cstdint>

struct EpdFontData;
struct EpdGlyph;

class EpdFontFamily {
 public:
  enum Style : uint8_t { REGULAR = 0, BOLD = 1, ITALIC = 2, BOLD_ITALIC = 3 };
};
