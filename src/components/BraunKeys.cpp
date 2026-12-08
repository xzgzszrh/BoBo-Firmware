#include "BraunKeys.h"

#include <GfxRenderer.h>

#include <algorithm>
#include <cmath>
#include <string>

#include "components/UiChrome.h"
#include "components/icons/listIcons.h"
#include "fontIds.h"

namespace ui::keys {

namespace {

namespace chrome = ui::chrome;

// The Lucide list icons at kGlyphBox (the "_30" names are the 24 px set on the S3).
const freeink::Icon* glyphIcon(const Glyph glyph) {
  switch (glyph) {
    case Glyph::Wifi:
      return &icon_wifi_30;
    case Glyph::Display:
      return &icon_sun_30;
    case Glyph::Sleep:
      return &icon_moon_30;
    default:
      return nullptr;
  }
}

// System: a gear in the same 2 px line as the Lucide glyphs (the mockup's
// gear: a hub ring, a body ring and six teeth), rasterized at pixel centres.
// Sizes are in units of the 24 px box.
void drawGear(const GfxRenderer& renderer, const int cx, const int cy, const bool black) {
  constexpr float kUnit = kGlyphBox / 24.0f;
  constexpr float kHalfStroke = 1.0f;
  constexpr float kHub = 3.5f * kUnit;     // outer edge of the hub ring
  constexpr float kBody = 7.5f * kUnit;    // outer edge of the body ring
  constexpr float kTooth = 10.0f * kUnit;  // centreline end of a tooth (round cap beyond)
  constexpr float kCos60 = 0.5f, kSin60 = 0.8660254f;
  constexpr float kTeeth[6][2] = {{1, 0},  {kCos60, kSin60},   {-kCos60, kSin60},
                                  {-1, 0}, {-kCos60, -kSin60}, {kCos60, -kSin60}};
  const int left = cx - kGlyphBox / 2, top = cy - kGlyphBox / 2;
  for (int py = 0; py < kGlyphBox; ++py) {
    for (int px = 0; px < kGlyphBox; ++px) {
      const float dx = px + 0.5f - kGlyphBox / 2.0f;
      const float dy = py + 0.5f - kGlyphBox / 2.0f;
      const float r = std::sqrt(dx * dx + dy * dy);
      bool ink = (r <= kHub && r > kHub - 2 * kHalfStroke) || (r <= kBody && r > kBody - 2 * kHalfStroke);
      for (int i = 0; !ink && r > kBody - kHalfStroke && i < 6; ++i) {
        // Distance to the tooth's centreline, from the body ring's middle out to kTooth.
        const float along = std::clamp(dx * kTeeth[i][0] + dy * kTeeth[i][1], kBody - kHalfStroke, kTooth);
        const float ex = dx - kTeeth[i][0] * along, ey = dy - kTeeth[i][1] * along;
        ink = ex * ex + ey * ey <= kHalfStroke * kHalfStroke + 0.25f;
      }
      if (ink) renderer.drawPixel(left + px, top + py, black);
    }
  }
}

}  // namespace

void drawBits(const GfxRenderer& renderer, const uint8_t* bits, const int w, const int h, const int x, const int y,
              const bool black, const int clipX, const int clipY, const int clipD) {
  if (!bits || w <= 0 || h <= 0) return;
  const int rowBytes = (w + 7) / 8;
  for (int row = 0; row < h; ++row) {
    const uint8_t* line = bits + row * rowBytes;
    for (int col = 0; col < w; ++col) {
      if ((line[col >> 3] >> (7 - (col & 7))) & 1) continue;  // bit 1 = paper
      if (clipD > 0) {
        // Doubled units put the pixel centre and the circle centre on integers.
        const int dx = 2 * (x + col - clipX) + 1 - clipD;
        const int dy = 2 * (y + row - clipY) + 1 - clipD;
        if (dx * dx + dy * dy > clipD * clipD) continue;
      }
      renderer.drawPixel(x + col, y + row, black);
    }
  }
}

void drawGlyph(const GfxRenderer& renderer, const Glyph glyph, const int cx, const int cy, const bool black) {
  if (glyph == Glyph::System) {
    drawGear(renderer, cx, cy, black);
    return;
  }
  if (const freeink::Icon* icon = glyphIcon(glyph))
    drawBits(renderer, icon->bits, icon->w, icon->h, cx - icon->w / 2, cy - icon->h / 2, black);
}

void roundKey(const GfxRenderer& renderer, const int cx, const int cy, const int d, const Face& face,
              const bool focused) {
  const int x = cx - d / 2, y = cy - d / 2;
  if (focused) {
    chrome::fillCircle(renderer, x, y, d, true);
  } else {
    chrome::fillCircle(renderer, x, y, d, false);
    chrome::strokeCircle(renderer, x, y, d, chrome::kStroke, true);
  }
  // Bitmaps stay inside the outline, a stroke's width clear of it.
  const int clip = d - 4 * chrome::kStroke;
  const int clipX = x + 2 * chrome::kStroke, clipY = y + 2 * chrome::kStroke;
  const bool ink = !focused;
  if (face.glyph != Glyph::None) {
    drawGlyph(renderer, face.glyph, cx, cy, ink);
  } else if (face.icon) {
    drawBits(renderer, face.icon->bits, face.icon->w, face.icon->h, cx - face.icon->w / 2, cy - face.icon->h / 2, ink,
             clipX, clipY, clip);
  } else if (face.bits) {
    drawBits(renderer, face.bits, face.bitsW, face.bitsH, cx - face.bitsW / 2, cy - face.bitsH / 2, ink, clipX, clipY,
             clip);
  } else if (face.text && *face.text) {
    const int font = face.textFont ? face.textFont : UI_12_FONT_ID;
    const int tw = renderer.getTextWidth(font, face.text);
    renderer.drawText(font, cx - tw / 2, cy - renderer.getLineHeight(font) / 2, face.text, ink);
  }
}

int label(const GfxRenderer& renderer, const int cx, const int y, const int maxWidth, const char* text) {
  const int lineH = renderer.getLineHeight(SMALL_FONT_ID);
  if (!text || !*text) return y + lineH;
  const std::string fitted = renderer.truncatedText(SMALL_FONT_ID, text, std::max(0, maxWidth));
  const int w = renderer.getTextWidth(SMALL_FONT_ID, fitted.c_str());
  renderer.drawText(SMALL_FONT_ID, cx - w / 2, y, fitted.c_str());
  return y + lineH;
}

int roundKey(const GfxRenderer& renderer, const int cx, const int cy, const int d, const Face& face,
             const char* labelText, const int labelWidth, const bool focused) {
  roundKey(renderer, cx, cy, d, face, focused);
  return label(renderer, cx, cy - d / 2 + d + kLabelGap, labelWidth, labelText);
}

}  // namespace ui::keys
