#include "WeReadStyle.h"

#include <HalBuiltinFont.h>
#include <bobo/log.h>
#include <cstdint>
#include <string>
#include <utility>
#include <Memory.h>
#include <VectorFontSupport.h>
#if CROSSPOINT_VECTOR_FONTS
#include <TtfEpdFont.h>
#endif

#include <algorithm>
#include <memory>

#include "activities/RenderLock.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "fontIds.h"

namespace wrui {
namespace {
namespace chrome = ui::chrome;

constexpr int kStroke = ui::pick(1, 2);
constexpr int kPillPadX = ui::pick(10, 14);

#if CROSSPOINT_VECTOR_FONTS
// Renderer ids for the serif faces ("WRH" + n): fixed, non-zero, outside the
// generated font-id hashes.
constexpr int kHeadingId = 0x57524801;
constexpr int kDisplayId = 0x57524802;
constexpr uint8_t kHeadingPt = ui::pick(14, 19);
constexpr uint8_t kDisplayPt = ui::pick(17, 23);

struct SerifFace {
  std::unique_ptr<TtfEpdFont> font;
  bool tried = false;
};
SerifFace heading, display;

// The built-in font borrows its Flash mapping; only rendered glyphs take PSRAM.
int serif(GfxRenderer& renderer, SerifFace& face, const int id, const uint8_t pt) {
  if (face.font) return id;
  if (face.tried) return 0;
  face.tried = true;
  if (!HalBuiltinFont::data()) return 0;
  auto font = makeUniqueNoThrow<TtfEpdFont>();
  if (!font) return 0;
  font->addResidentSource(0, HalBuiltinFont::data(), HalBuiltinFont::size());
  // Headings are set heavy: a lower ink ceiling fills more of every stroke.
  TtfEpdFont::InkStyle ink;
  ink.hi = 0.6f;
  font->setInkStyle(ink);
  if (!font->load(pt, true, 16 * 1024, 192)) {
    LOG_ERR("WRUI", "Serif %upt did not load", pt);
    return 0;
  }
  renderer.insertFont(id, font->family());
  renderer.registerTtfFont(id, font.get());
  face.font = std::move(font);
  return id;
}

void release(GfxRenderer& renderer, SerifFace& face, const int id) {
  if (face.font) {
    renderer.unregisterTtfFont(id);
    renderer.removeFont(id);
    face.font.reset();
  }
  face.tried = false;
}
#endif

GfxRenderer* rendererRef = nullptr;

void magnifier(const GfxRenderer& renderer, const int x, const int y, const int size) {
  const int d = size * 3 / 4;
  chrome::strokeCircle(renderer, x, y, d, 2);
  // Handle from the lens' lower-right rim to the box corner.
  const int rim = d - d * 3 / 20;
  renderer.drawLine(x + rim, y + rim, x + size - 1, y + size - 1, 3, true);
}
}  // namespace

bool contains(const Rect& rect, const int x, const int y) {
  return x >= rect.x && x < rect.x + rect.width && y >= rect.y && y < rect.y + rect.height;
}

int drawStatus(const GfxRenderer& renderer) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int h = MainTabs::statusBarHeight;
  GUI.drawHeader(renderer, Rect{0, m.topPadding, renderer.getScreenWidth(), h}, nullptr, nullptr, false);
  return m.topPadding + h;
}

Rect drawSearch(const GfxRenderer& renderer, const int y, const char* placeholder) {
  const Rect box{kSide, y, renderer.getScreenWidth() - kSide * 2, kSearchH};
  chrome::strokeCapsule(renderer, box, kStroke);
  const int icon = ui::pick(18, 24);
  const int iconX = box.x + kSearchH / 2 - ui::pick(2, 4);
  magnifier(renderer, iconX, y + (kSearchH - icon) / 2, icon);
  const int textX = iconX + icon + ui::pick(8, 10);
  const int lh = renderer.getLineHeight(UI_10_FONT_ID);
  const std::string text = renderer.truncatedText(UI_10_FONT_ID, placeholder, box.x + box.width - textX - kSearchH / 2);
  renderer.drawText(UI_10_FONT_ID, textX, y + (kSearchH - lh) / 2, text.c_str());
  return box;
}

void drawBold(const GfxRenderer& renderer, const int fontId, const int x, const int y, const char* text,
              const bool black) {
  if (fontId == UI_10_FONT_ID || fontId == UI_12_FONT_ID || fontId == SMALL_FONT_ID) {
    renderer.drawText(fontId, x, y, text, black, EpdFontFamily::BOLD);
    return;
  }
  renderer.drawText(fontId, x, y, text, black);
  renderer.drawText(fontId, x + 1, y, text, black);
}

Rect drawPill(const GfxRenderer& renderer, const int right, const int centerY, const char* label, const bool solid) {
  const int w = renderer.getTextWidth(SMALL_FONT_ID, label, EpdFontFamily::BOLD) + kPillPadX * 2;
  const Rect pill{right - w, centerY - kPillH / 2, w, kPillH};
  if (solid)
    chrome::fillCapsule(renderer, pill);
  else
    chrome::strokeCapsule(renderer, pill, kStroke);
  const int lh = renderer.getLineHeight(SMALL_FONT_ID);
  renderer.drawText(SMALL_FONT_ID, pill.x + kPillPadX, pill.y + (kPillH - lh) / 2, label, !solid, EpdFontFamily::BOLD);
  return pill;
}

int drawSection(const GfxRenderer& renderer, const int y, const char* title, const char* pillLabel, Rect* pill) {
  const int font = headingFont();
  const int id = font ? font : UI_12_FONT_ID;
  const int lh = renderer.getLineHeight(id);
  drawBold(renderer, id, kSide, y, title);
  const int w = renderer.getScreenWidth();
  if (pillLabel) {
    const Rect r = drawPill(renderer, w - kSide, y + lh / 2, pillLabel);
    if (pill) *pill = r;
  }
  const int ruleY = y + lh + ui::pick(8, 12);
  chrome::rule(renderer, kSide, ruleY, w - kSide * 2, 1);
  return ruleY + 1;
}

void chevronRight(const GfxRenderer& renderer, const int rightX, const int centerY) {
  chrome::chevron(renderer, rightX, centerY);
}

void circleIcon(const GfxRenderer& renderer, const int x, const int y, const int size, const Glyph glyph) {
  chrome::strokeCircle(renderer, x, y, size, kStroke);
  const int c = size / 2, g = size / 4;
  const int cx = x + c, cy = y + c;
  switch (glyph) {
    case Glyph::Account:  // a card
      renderer.drawRect(cx - g - 2, cy - g + 2, 2 * g + 4, 2 * g - 4, kStroke, true);
      renderer.drawLine(cx - g - 2, cy - g + 6, cx + g + 2, cy - g + 6, kStroke, true);
      break;
    case Glyph::Stats:  // three bars
      renderer.fillRect(cx - g, cy, 3, g, true);
      renderer.fillRect(cx - 1, cy - g / 2, 3, g + g / 2, true);
      renderer.fillRect(cx + g - 2, cy - g, 3, 2 * g, true);
      break;
    case Glyph::Reader:  // a reader with a page
      renderer.drawRoundedRect(cx - g + 1, cy - g - 2, 2 * g - 2, 2 * g + 4, kStroke, 3, true);
      renderer.drawLine(cx - g + 4, cy + g - 2, cx + g - 4, cy + g - 2, kStroke, true);
      break;
    case Glyph::Settings:  // two sliders
      renderer.drawLine(cx - g, cy - g / 2, cx + g, cy - g / 2, kStroke, true);
      renderer.drawLine(cx - g, cy + g / 2, cx + g, cy + g / 2, kStroke, true);
      chrome::fillCircle(renderer, cx + g / 3 - 3, cy - g / 2 - 3, 6);
      chrome::fillCircle(renderer, cx - g / 2 - 3, cy + g / 2 - 3, 6);
      break;
    case Glyph::Download:  // an arrow into a tray
      renderer.drawLine(cx, cy - g, cx, cy + g / 3, kStroke, true);
      renderer.drawLine(cx - g / 2, cy - g / 6, cx, cy + g / 3, kStroke, true);
      renderer.drawLine(cx + g / 2, cy - g / 6, cx, cy + g / 3, kStroke, true);
      renderer.drawLine(cx - g, cy + g, cx + g, cy + g, kStroke, true);
      break;
    case Glyph::Cloud:  // a cloud
      chrome::strokeCircle(renderer, cx - g, cy - 2, g + 2, kStroke);
      chrome::strokeCircle(renderer, cx - g / 2, cy - g, g + 4, kStroke);
      renderer.drawLine(cx - g, cy + g / 2 + 1, cx + g, cy + g / 2 + 1, kStroke, true);
      break;
    case Glyph::Home:  // a house
      renderer.drawLine(cx - g, cy, cx, cy - g, kStroke, true);
      renderer.drawLine(cx, cy - g, cx + g, cy, kStroke, true);
      renderer.drawRect(cx - g + 3, cy, 2 * g - 6, g, kStroke, true);
      break;
  }
}

// Loads here, under the caller's render lock: registering a face while the
// render task draws would race the renderer's font tables.
void attach(GfxRenderer& renderer) {
  rendererRef = &renderer;
#if CROSSPOINT_VECTOR_FONTS
  serif(renderer, heading, kHeadingId, kHeadingPt);
  serif(renderer, display, kDisplayId, kDisplayPt);
#endif
}

int headingFont() {
#if CROSSPOINT_VECTOR_FONTS
  return heading.font ? kHeadingId : 0;
#else
  return 0;
#endif
}

int displayFont() {
#if CROSSPOINT_VECTOR_FONTS
  return display.font ? kDisplayId : 0;
#else
  return 0;
#endif
}

void releaseFonts() {
#if CROSSPOINT_VECTOR_FONTS
  if (!rendererRef) return;
  // The next screen may be drawing on the render task.
  RenderLock lock;
  release(*rendererRef, heading, kHeadingId);
  release(*rendererRef, display, kDisplayId);
#endif
}

}  // namespace wrui
