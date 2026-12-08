#pragma once

#include <cstdint>

#include "components/UiDensity.h"

class GfxRenderer;
namespace freeink {
struct Icon;
}

// ET66 round keys: a kStroke outline circle with a
// line glyph in it and a SMALL label under it. The key under the button cursor
// is a solid black disc with the glyph in white. 我的 uses them for the device
// keys, 应用 for the apps.
namespace ui::keys {

// Device keys on 我的; app keys on 应用.
inline constexpr int kDeviceKey = pickPx(52, 66);
inline constexpr int kAppKey = pickPx(64, 86);
// Air between a device key and its label (the app grid sets its own).
inline constexpr int kLabelGap = pickPx(4, 5);
// Box of the built-in glyphs: the Lucide list icons' small size.
inline constexpr int kGlyphBox = pickPx(24, 30);

enum class Glyph : uint8_t { None, Wifi, Display, Sleep, System };

// What a key shows. The first one set wins: glyph, icon, bits, text.
struct Face {
  Glyph glyph = Glyph::None;
  const freeink::Icon* icon = nullptr;
  // 1 bpp, rows MSB-first, bit 0 = ink (freeink::Icon and an app's icon.bin).
  const uint8_t* bits = nullptr;
  int bitsW = 0, bitsH = 0;
  // A short text, e.g. the first letter of an app without an icon.
  const char* text = nullptr;
  int textFont = 0;
};

// The key disc of diameter d centred on (cx, cy), outlined, or black when
// focused, with the face inside in the other ink. Bitmaps are clipped to the
// inside of the outline.
void roundKey(const GfxRenderer& renderer, int cx, int cy, int d, const Face& face, bool focused);
// Same, plus label centred under the disc (kLabelGap below it, truncated to
// labelWidth). Returns the label's bottom.
int roundKey(const GfxRenderer& renderer, int cx, int cy, int d, const Face& face, const char* label, int labelWidth,
             bool focused);
// A SMALL label centred on cx with its top at y, truncated to maxWidth.
// Returns its bottom.
int label(const GfxRenderer& renderer, int cx, int y, int maxWidth, const char* text);
// A built-in glyph centred on (cx, cy) in kGlyphBox, black or white ink.
void drawGlyph(const GfxRenderer& renderer, Glyph glyph, int cx, int cy, bool black);
// A 1 bpp bitmap (bit 0 = ink) with its top-left at (x, y). clipD > 0 keeps
// only the pixels inside the circle of that diameter at (clipX, clipY).
void drawBits(const GfxRenderer& renderer, const uint8_t* bits, int w, int h, int x, int y, bool black, int clipX = 0,
              int clipY = 0, int clipD = 0);

}  // namespace ui::keys
