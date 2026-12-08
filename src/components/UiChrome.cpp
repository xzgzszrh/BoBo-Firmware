#include "UiChrome.h"

#include <algorithm>

#include "components/UITheme.h"
#include "fontIds.h"

namespace ui::chrome {

namespace {
Color ink(const bool black) { return black ? Color::Black : Color::White; }
}  // namespace

bool braun() { return UITheme::getInstance().getMetrics().chromeStyle == 1; }

void fillCircle(const GfxRenderer& renderer, const int x, const int y, const int diameter, const bool black) {
  renderer.fillRoundedRect(x, y, diameter, diameter, diameter / 2, ink(black));
}

void strokeCircle(const GfxRenderer& renderer, const int x, const int y, const int diameter, const int stroke,
                  const bool black) {
  renderer.drawRoundedRect(x, y, diameter, diameter, stroke, diameter / 2, black);
}

void fillCapsule(const GfxRenderer& renderer, const Rect& rect, const bool black) {
  renderer.fillRoundedRect(rect.x, rect.y, rect.width, rect.height, std::min(rect.width, rect.height) / 2, ink(black));
}

void strokeCapsule(const GfxRenderer& renderer, const Rect& rect, const int stroke, const bool black) {
  renderer.drawRoundedRect(rect.x, rect.y, rect.width, rect.height, stroke, std::min(rect.width, rect.height) / 2,
                           black);
}

void rule(const GfxRenderer& renderer, const int x, const int y, const int width, const int thickness,
          const bool black) {
  renderer.fillRect(x, y, width, thickness, black);
}

void grille(const GfxRenderer& renderer, const Rect& rect, const bool capsule, const int pitch) {
  if (rect.width < kGrilleDot || rect.height < kGrilleDot || pitch < kGrilleDot) return;
  const int cols = (rect.width - kGrilleDot) / pitch + 1;
  const int rows = (rect.height - kGrilleDot) / pitch + 1;
  const int x0 = rect.x + (rect.width - ((cols - 1) * pitch + kGrilleDot)) / 2;
  const int y0 = rect.y + (rect.height - ((rows - 1) * pitch + kGrilleDot)) / 2;
  // Stadium clip: dots whose center falls outside either end cap are skipped.
  const bool wide = rect.width >= rect.height;
  const int r2 = (wide ? rect.height : rect.width) * 2;  // doubled units keep the center on the half pixel
  const int capA = wide ? rect.x * 2 + r2 / 2 : rect.y * 2 + r2 / 2;
  const int capB = wide ? (rect.x + rect.width) * 2 - r2 / 2 : (rect.y + rect.height) * 2 - r2 / 2;
  const int axis = wide ? rect.y * 2 + rect.height : rect.x * 2 + rect.width;
  const int limit = r2 / 2 - kGrilleDot;  // keep the whole dot inside the outline
  for (int row = 0; row < rows; ++row) {
    const int y = y0 + row * pitch;
    for (int col = 0; col < cols; ++col) {
      const int x = x0 + col * pitch;
      if (capsule) {
        const int cx = x * 2 + kGrilleDot;
        const int cy = y * 2 + kGrilleDot;
        const int along = wide ? cx : cy;
        const int across = (wide ? cy : cx) - axis;
        const int end = along < capA ? capA : along > capB ? capB : along;
        const int d = along - end;
        if (d * d + across * across > limit * limit) continue;
      }
      renderer.fillRect(x, y, kGrilleDot, kGrilleDot, true);
    }
  }
}

void card(const GfxRenderer& renderer, const Rect& rect, const bool outline, const int radius) {
  renderer.fillRoundedRect(rect.x, rect.y, rect.width, rect.height, radius, Color::White);
  if (outline) renderer.drawRoundedRect(rect.x, rect.y, rect.width, rect.height, kHairline, radius, true);
}

void controlSurface(const GfxRenderer& renderer, const Rect& rect, const bool active, const int classicRadius) {
  const int radius = braun() ? std::min(rect.width, rect.height) / 2 : classicRadius;
  if (active) {
    renderer.fillRoundedRect(rect.x, rect.y, rect.width, rect.height, radius, Color::Black);
    return;
  }
  renderer.fillRoundedRect(rect.x, rect.y, rect.width, rect.height, radius, Color::White);
  renderer.drawRoundedRect(rect.x, rect.y, rect.width, rect.height, kStroke, radius, true);
}

void pageDots(const GfxRenderer& renderer, const Rect& band, const int count, const int active) {
  if (count <= 1) return;
  const bool round = braun();
  const int dot = round ? kDot : pickPx(8, 10);
  const int gap = round ? kDot + kDot / 2 : dot;
  const int ring = round ? kHairline : 1;
  // The current page is a short capsule (the brand's key shape), the others rings.
  const int wide = round ? dot * 2 + dot / 2 : dot;
  const int total = (count - 1) * (dot + gap) + wide;
  int x = band.x + (band.width - total) / 2;
  const int y = band.y + (band.height - dot) / 2;
  for (int i = 0; i < count; ++i) {
    if (i == active) {
      if (round)
        fillCapsule(renderer, Rect{x, y, wide, dot}, true);
      else
        fillCircle(renderer, x, y, dot);
      x += wide + gap;
    } else {
      strokeCircle(renderer, x, y, dot, ring);
      x += dot + gap;
    }
  }
}

void sectionLabel(const GfxRenderer& renderer, const int x, const int y, const char* text, const bool black) {
  if (!text || !*text) return;
  renderer.drawText(SMALL_FONT_ID, x, y, text, black, EpdFontFamily::REGULAR, BidiUtils::BidiBaseDir::AUTO,
                    static_cast<int8_t>(kLabelTracking));
}

int sectionLabelWidth(const GfxRenderer& renderer, const char* text) {
  if (!text || !*text) return 0;
  return renderer.getTextAdvanceX(SMALL_FONT_ID, text, EpdFontFamily::REGULAR, static_cast<int8_t>(kLabelTracking));
}

void progressTrack(const GfxRenderer& renderer, const Rect& rect, int percent, const bool onBlack) {
  if (rect.width <= 0 || rect.height <= 0) return;
  percent = std::clamp(percent, 0, 100);
  const bool black = !onBlack;
  // Thin tracks are a plain fill on a hairline; taller ones get an outlined
  // capsule with the fill floating one gap inside it.
  const bool outlined = rect.height >= pickPx(6, 8);
  const int inset = outlined ? kHairline * 2 : 0;
  if (outlined) {
    strokeCapsule(renderer, rect, kHairline, black);
  } else {
    rule(renderer, rect.x, rect.y + (rect.height - kHairline) / 2, rect.width, kHairline, black);
  }
  const int innerW = rect.width - inset * 2;
  const int innerH = rect.height - inset * 2;
  if (percent == 0 || innerW <= 0 || innerH <= 0) return;
  // At least a dot of fill, so a started task never reads as empty.
  const int fillW = std::max(innerH, innerW * percent / 100);
  fillCapsule(renderer, Rect{rect.x + inset, rect.y + inset, std::min(fillW, innerW), innerH}, black);
}

int pillWidth(const GfxRenderer& renderer, const int fontId, const char* label) {
  return renderer.getTextWidth(fontId, label) + kGrid * 4;
}

void pill(const GfxRenderer& renderer, const Rect& rect, const int fontId, const char* label, const bool solid,
          const int stroke) {
  if (solid) {
    fillCapsule(renderer, rect, true);
  } else {
    fillCapsule(renderer, rect, false);
    strokeCapsule(renderer, rect, stroke);
  }
  if (!label || !*label) return;
  const auto text = renderer.truncatedText(fontId, label, std::max(0, rect.width - kGrid * 2));
  const int textW = renderer.getTextWidth(fontId, text.c_str());
  renderer.drawText(fontId, rect.x + (rect.width - textW) / 2, textTop(renderer, fontId, rect.y, rect.height),
                    text.c_str(), !solid);
}

void chevron(const GfxRenderer& renderer, const int rightX, const int centerY, const bool black) {
  // Two 45 degree arms; one-pixel lines stacked sideways give an even ~2 px
  // stroke along the diagonal.
  const int x = rightX - kChevronWidth;
  for (int i = 0; i <= kStroke; ++i) {
    renderer.drawLine(x + i, centerY - kChevronHalf, x + i + kChevronHalf, centerY, black);
    renderer.drawLine(x + i + kChevronHalf, centerY, x + i, centerY + kChevronHalf, black);
  }
}

int textTop(const GfxRenderer& renderer, const int fontId, const int bandY, const int bandHeight) {
  return bandY + (bandHeight - renderer.getLineHeight(fontId)) / 2;
}

Rect segmentRect(const Rect& rect, const int count, const int index) {
  if (count <= 0) return rect;
  const int x0 = rect.x + rect.width * index / count;
  const int x1 = rect.x + rect.width * (index + 1) / count;
  return Rect{x0, rect.y, x1 - x0, rect.height};
}

void segmented(const GfxRenderer& renderer, const Rect& rect, const char* const* labels, const int count,
               const int selected, const int fontId) {
  fillCapsule(renderer, rect, false);
  strokeCapsule(renderer, rect);
  for (int i = 0; i < count; ++i) {
    const Rect seg = segmentRect(rect, count, i);
    const bool on = i == selected;
    if (on) fillCapsule(renderer, seg, true);
    if (!labels || !labels[i]) continue;
    const auto text = renderer.truncatedText(fontId, labels[i], std::max(0, seg.width - kGrid));
    const int textW = renderer.getTextWidth(fontId, text.c_str());
    renderer.drawText(fontId, seg.x + (seg.width - textW) / 2, textTop(renderer, fontId, seg.y, seg.height),
                      text.c_str(), !on);
  }
}

int chipWidth(const GfxRenderer& renderer, const int fontId, const char* label, const int leading) {
  return renderer.getTextWidth(fontId, label) + kChipPad * 2 + leading;
}

void chip(const GfxRenderer& renderer, const Rect& rect, const int fontId, const char* label, const bool selected,
          const int leading) {
  if (selected) {
    fillCapsule(renderer, rect, true);
  } else {
    fillCapsule(renderer, rect, false);
    strokeCapsule(renderer, rect);
  }
  if (!label || !*label) return;
  const int x = rect.x + kChipPad + leading;
  const auto text = renderer.truncatedText(fontId, label, std::max(0, rect.x + rect.width - kChipPad - x));
  renderer.drawText(fontId, x, textTop(renderer, fontId, rect.y, rect.height), text.c_str(), !selected);
}

}  // namespace ui::chrome
