#include "BoBoReadUi.h"

#include <Icon.h>

#include <algorithm>
#include <cstdio>
#include <ctime>

#include "components/BraunKeys.h"
#include "components/UiChrome.h"
#include "fontIds.h"
#include "util/TimeUtils.h"

namespace boboread {
namespace chrome = ui::chrome;

void formatSize(const uint32_t bytes, char* out, const size_t size) {
  if (bytes >= 1024u * 1024u)
    snprintf(out, size, "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
  else
    snprintf(out, size, "%u KB", static_cast<unsigned>((bytes + 1023) / 1024));
}

bool formatWhen(const uint32_t utc, char* out, const size_t size) {
  if (!utc || !size) return false;
  const time_t at = static_cast<time_t>(utc);
  const time_t now = time(nullptr);
  struct tm when {};
  struct tm today {};
  localtime_r(&at, &when);
  localtime_r(&now, &today);
  if (when.tm_year == today.tm_year)
    snprintf(out, size, "%02d-%02d %02d:%02d", when.tm_mon + 1, when.tm_mday, when.tm_hour, when.tm_min);
  else
    snprintf(out, size, "%04d-%02d-%02d", when.tm_year + 1900, when.tm_mon + 1, when.tm_mday);
  return true;
}

bool formatFatDate(const uint32_t fat, char* out, const size_t size) {
  const unsigned date = fat >> 16;
  if (!date || !size) return false;
  snprintf(out, size, "%04u-%02u-%02u", 1980 + (date >> 9), (date >> 5) & 0x0F, date & 0x1F);
  return true;
}

bool localMonthDay(const uint32_t utc, int& month, int& day) {
  std::tm local{};
  if (!utc || !TimeUtils::getLocalDateTime(utc, local)) return false;
  month = local.tm_mon + 1;
  day = local.tm_mday;
  return true;
}

void chineseNumeral(const int n, char* out, const size_t size) {
  static constexpr const char* kDigits[] = {"", "一", "二", "三", "四", "五", "六", "七", "八", "九"};
  if (n <= 0 || n >= 100) {
    snprintf(out, size, "%d", n);
  } else if (n < 10) {
    snprintf(out, size, "%s", kDigits[n]);
  } else {
    // 十, 十一 .. 十九, 二十, 二十一 ..
    snprintf(out, size, "%s十%s", n < 20 ? "" : kDigits[n / 10], kDigits[n % 10]);
  }
}

void drawSeal(const GfxRenderer& renderer, const Rect& rect, const int fontId, const char* text, const int ring) {
  if (ring > 0)
    renderer.fillRoundedRect(rect.x - ring, rect.y - ring, rect.width + ring * 2, rect.height + ring * 2,
                             kSealRadius + ring, Color::White);
  renderer.fillRoundedRect(rect.x, rect.y, rect.width, rect.height, kSealRadius, Color::Black);
  if (!text || !*text) return;
  const int tw = renderer.getTextWidth(fontId, text);
  renderer.drawText(fontId, rect.x + (rect.width - tw) / 2, chrome::textTop(renderer, fontId, rect.y, rect.height),
                    text, false);
}

int drawKicker(const GfxRenderer& renderer, const int x, const int y, const char* text, const bool black) {
  if (!text || !*text) return 0;
  renderer.drawText(SMALL_FONT_ID, x, y, text, black, EpdFontFamily::REGULAR, BidiUtils::BidiBaseDir::AUTO,
                    static_cast<int8_t>(kKickerTracking));
  return kickerWidth(renderer, text);
}

int kickerWidth(const GfxRenderer& renderer, const char* text) {
  if (!text || !*text) return 0;
  return renderer.getTextAdvanceX(SMALL_FONT_ID, text, EpdFontFamily::REGULAR, static_cast<int8_t>(kKickerTracking));
}

void drawProgressLine(const GfxRenderer& renderer, const int x, const int cy, const int width, const int permille,
                      const int fillH) {
  if (width <= 0) return;
  chrome::rule(renderer, x, cy, width);
  if (permille <= 0) return;
  const int fill = std::clamp(width * std::min(permille, 1000) / 1000, fillH, width);
  renderer.fillRect(x, cy - (fillH - 1) / 2, fill, fillH, true);
}

int drawTag(const GfxRenderer& renderer, const int rightX, const int cy, const char* label) {
  const int pad = ui::pick(6, 8);
  const int lh = renderer.getLineHeight(SMALL_FONT_ID);
  const int w = renderer.getTextWidth(SMALL_FONT_ID, label) + pad * 2;
  const int h = lh + ui::pick(2, 3);
  const int x = rightX - w;
  const int y = cy - h / 2;
  renderer.drawRoundedRect(x, y, w, h, chrome::kStroke, ui::pick(3, 4), true);
  renderer.drawText(SMALL_FONT_ID, x + pad, y + (h - lh) / 2, label);
  return w;
}

void drawChevron(const GfxRenderer& renderer, const int cx, const int cy, const int half, const Chevron dir,
                 const bool black, const int stroke) {
  // Arms stacked one pixel apart along x (or y for Down) give an even diagonal stroke.
  for (int i = 0; i < stroke; ++i) {
    switch (dir) {
      case Chevron::Right:
        renderer.drawLine(cx - half / 2 + i, cy - half, cx + half / 2 + i, cy, black);
        renderer.drawLine(cx + half / 2 + i, cy, cx - half / 2 + i, cy + half, black);
        break;
      case Chevron::Left:
        renderer.drawLine(cx + half / 2 - i, cy - half, cx - half / 2 - i, cy, black);
        renderer.drawLine(cx - half / 2 - i, cy, cx + half / 2 - i, cy + half, black);
        break;
      case Chevron::Down:
        renderer.drawLine(cx - half, cy - half / 2 + i, cx, cy + half / 2 + i, black);
        renderer.drawLine(cx, cy + half / 2 + i, cx + half, cy - half / 2 + i, black);
        break;
    }
  }
}

void drawIcon(const GfxRenderer& renderer, const freeink::Icon& icon, const int x, const int y, const bool black) {
  ui::keys::drawBits(renderer, icon.bits, icon.w, icon.h, x, y, black);
}

Rect drawActionPill(const GfxRenderer& renderer, const int x, const int y, const int minWidth, const int height,
                    const int fontId, const char* label) {
  const int8_t tracking = static_cast<int8_t>(ui::pick(2, 2));
  const int tw = renderer.getTextAdvanceX(fontId, label, EpdFontFamily::REGULAR, tracking);
  const int half = ui::pick(4, 5);
  const int gap = ui::pick(12, 15);
  const int content = tw + gap + half;
  const Rect pill{x, y, std::max(minWidth, content + height), height};
  chrome::fillCapsule(renderer, pill, true);
  const int tx = pill.x + (pill.width - content) / 2;
  renderer.drawText(fontId, tx, chrome::textTop(renderer, fontId, pill.y, pill.height), label, false,
                    EpdFontFamily::REGULAR, BidiUtils::BidiBaseDir::AUTO, tracking);
  drawChevron(renderer, tx + tw + gap + half / 2, pill.y + pill.height / 2, half, Chevron::Right, false);
  return pill;
}

void drawToggle(const GfxRenderer& renderer, const int rightX, const int centerY, const bool on) {
  const Rect track{rightX - kToggleW, centerY - kToggleH / 2, kToggleW, kToggleH};
  const int knob = kToggleH - ui::pick(10, 12);
  const int inset = (kToggleH - knob) / 2;
  if (on) {
    chrome::fillCapsule(renderer, track, true);
    chrome::fillCircle(renderer, track.x + track.width - inset - knob, track.y + inset, knob, false);
  } else {
    chrome::fillCapsule(renderer, track, false);
    chrome::strokeCapsule(renderer, track, chrome::kStroke);
    chrome::strokeCircle(renderer, track.x + inset, track.y + inset, knob, chrome::kStroke);
  }
}

void drawInfo(const GfxRenderer& renderer, const int centerX, const int centerY, const int diameter) {
  chrome::strokeCircle(renderer, centerX - diameter / 2, centerY - diameter / 2, diameter, chrome::kStroke);
  const int stem = diameter / 3;
  const int w = ui::pick(2, 3);
  renderer.fillRect(centerX - w / 2, centerY - stem / 2 + ui::pick(1, 2), w, stem, true);
  renderer.fillRect(centerX - w / 2, centerY - stem / 2 - ui::pick(4, 5), w, w, true);
}

void drawBookGlyph(const GfxRenderer& renderer, const int x, const int y, const int w, const int h) {
  renderer.drawRoundedRect(x, y, w, h, chrome::kStroke, ui::pick(2, 3), true);
  // The spine near the right edge, and a title label in the upper left.
  const int spine = x + w - ui::pick(6, 7);
  renderer.fillRect(spine, y + 1, chrome::kHairline, h - 2, true);
  const int inset = ui::pick(5, 6);
  renderer.drawRect(x + inset, y + inset, std::max(3, (w - inset) / 3), std::max(4, h - inset * 2 - ui::pick(5, 6)),
                    true);
}

void drawGridGlyph(const GfxRenderer& renderer, const int cx, const int cy) {
  const int cell = ui::pick(9, 11), gap = ui::pick(3, 4);
  const int x0 = cx - cell - gap / 2, y0 = cy - cell - gap / 2;
  for (int r = 0; r < 2; ++r)
    for (int c = 0; c < 2; ++c)
      renderer.drawRect(x0 + c * (cell + gap), y0 + r * (cell + gap), cell, cell, ui::pick(1, 2), true);
}

void drawListGlyph(const GfxRenderer& renderer, const int cx, const int cy) {
  const int w = ui::pick(20, 24), h = ui::pick(2, 3), gap = ui::pick(5, 6);
  for (int i = -1; i <= 1; ++i) renderer.fillRect(cx - w / 2, cy + i * (h + gap) - h / 2, w, h, true);
}

int drawCenteredLines(const GfxRenderer& renderer, const int fontId, const int x, int y, const int width,
                      const char* text, const int maxLines) {
  const int lh = renderer.getLineHeight(fontId);
  for (const auto& line : renderer.wrappedText(fontId, text, width, maxLines)) {
    const int lw = renderer.getTextWidth(fontId, line.c_str());
    renderer.drawText(fontId, x + (width - lw) / 2, y, line.c_str());
    y += lh;
  }
  return y;
}

}  // namespace boboread
