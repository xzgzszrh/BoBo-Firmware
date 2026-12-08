#pragma once

#include <cstdint>

// The system font: BoBo 宋体 (BoBo Serif SC), a cut of Source Han Serif SC
// under the SIL Open Font License 1.1 (assets/fonts/: the TTF, OFL.txt,
// UPSTREAM.txt). scripts/embed_base_font.py compiles it into the application
// image, so it lives in flash .rodata and FreeType reads it in place. It draws
// all UI text (BuiltinFonts.cpp) and is the reader's last per-glyph fallback;
// the full reading font is downloaded to the SD card.
class HalBuiltinFont {
 public:
  static constexpr const char* PATH = "builtin:/BoBoSerifSC-Base.ttf";
  // Font registry and settings name of the embedded cut. A downloaded family
  // with another name is listed beside it rather than hidden by it.
  static constexpr const char* FAMILY = "BoBo 宋体 基础版";

  // Always true: the font is part of the firmware image. Kept for callers that
  // check before registering the family.
  static bool begin();

  // Read-only bytes in flash, valid for the whole run (no copy, no mapping).
  static const uint8_t* data();
  static uint32_t size();
};
