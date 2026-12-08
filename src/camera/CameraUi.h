#pragma once

#include <GfxRenderer.h>

#include <algorithm>
#include <cmath>

#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "components/themes/BaseTheme.h"

// Drawing shared by the capsule photo screens (the
// camera icon, the ring).
namespace camera::ui {

// The camera glyph centred on (cx, cy); scale 1 is 26x23 px on the 480 screen.
inline void drawGlyph(const GfxRenderer& r, const int cx, const int cy, const float scale, const bool black) {
  auto s = [scale](const float v) { return static_cast<int>(std::lround(v * scale * ::ui::px(100) / 100.0f)); };
  const int stroke = std::max(2, s(2));
  r.drawRoundedRect(cx - s(13), cy - s(8), s(26), s(19), stroke, s(4), black);
  r.drawLine(cx - s(5), cy - s(8), cx - s(3), cy - s(12), stroke, black);
  r.drawLine(cx - s(3), cy - s(12), cx + s(3), cy - s(12), stroke, black);
  r.drawLine(cx + s(3), cy - s(12), cx + s(5), cy - s(8), stroke, black);
  const int lens = s(11);
  ::ui::chrome::strokeCircle(r, cx - lens / 2, cy + s(1.5f) - lens / 2, lens, stroke, black);
}

// A black arc `width` px thick inside the circle of `radius`, clockwise from
// 12 o'clock over `fraction` of the turn.
inline void drawArc(const GfxRenderer& r, const int cx, const int cy, const int radius, const int width,
                    const float fraction) {
  if (fraction <= 0) return;
  const int inner = radius - width;
  const float limit = fraction * 2.0f * static_cast<float>(M_PI);
  for (int dy = -radius; dy <= radius; ++dy) {
    for (int dx = -radius; dx <= radius; ++dx) {
      const int d2 = dx * dx + dy * dy;
      if (d2 > radius * radius || d2 < inner * inner) continue;
      float a = std::atan2(static_cast<float>(dx), static_cast<float>(-dy));
      if (a < 0) a += 2.0f * static_cast<float>(M_PI);
      if (a <= limit) r.drawPixel(cx + dx, cy + dy, true);
    }
  }
}

// The JPEG (in memory) into `area`: luma only, its levels stretched (1% clipped at
// each end), scaled to fit with its aspect, a 4x4 ordered dither to black and white
// (stable between frames, so a fast refresh flips few pixels). False when it does
// not decode. CameraPreview.cpp; the live view's frames and its frozen shot.
bool drawJpeg(const GfxRenderer& r, const uint8_t* jpeg, size_t len, const Rect& area);

}  // namespace camera::ui
