#pragma once

#include <BoardConfig.h>
#include <GfxRenderer.h>

#include <cstddef>
#include <cstdint>

#include "components/UiDensity.h"
#include "components/themes/BaseTheme.h"

namespace freeink {
struct Icon;
}

// Shapes and formatting shared by BoBo阅读's screens: the 书房 look (seals,
// letter-spaced labels, hairline progress lines) on the 24 px content margin.
namespace boboread {

inline constexpr int kPillH = ui::pick(34, 42);

#if FREEINK_CAP_USB_MSC
inline constexpr bool kHasUsbDrive = true;
#else
inline constexpr bool kHasUsbDrive = false;
#endif

inline bool hit(const Rect& r, const int x, const int y) {
  return r.width > 0 && r.height > 0 && x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}
inline constexpr int kToggleW = ui::pick(50, 62);
inline constexpr int kToggleH = ui::pick(28, 34);

// Four equal touch targets; the selected glyph is reversed without a divider.
inline constexpr int kTabBarH = ui::pick(56, 70);
inline constexpr int kTabBarPad = ui::pick(12, 15);
// Page head: the status strip's bottom to the hairline under the big title.
inline constexpr int kHeadH = ui::pick(62, 78);
// Letter spacing of the small section labels ("正 在 读").
inline constexpr int kKickerTracking = ui::pick(3, 4);
// "‹ 1 / 2 ›" above the tab bar.
inline constexpr int kPagerH = ui::pick(30, 38);
inline constexpr int kPagerGap = ui::pick(20, 25);
inline constexpr int kSealRadius = ui::pick(5, 6);

// "1.2 MB" / "820 KB".
void formatSize(uint32_t bytes, char* out, size_t size);
// "11-05 21:30" this year, "2025-11-05" before; false for 0.
bool formatWhen(uint32_t utc, char* out, size_t size);
// A FAT timestamp (date << 16 | time) as "2026-11-05"; false for 0.
bool formatFatDate(uint32_t fat, char* out, size_t size);
// "11 月 3 日" style local month and day of a UTC time; false for 0.
bool localMonthDay(uint32_t utc, int& month, int& day);
// 1..31 as Chinese numerals ("七", "十一", "二十三").
void chineseNumeral(int n, char* out, size_t size);

// A seal (印章): a black rounded square with `text` centered in white. `ring`
// > 0 frames it in white first, so it stands off a cover.
void drawSeal(const GfxRenderer& renderer, const Rect& rect, int fontId, const char* text, int ring = 0);
// The small letter-spaced caption of a section; returns its width.
int drawKicker(const GfxRenderer& renderer, int x, int y, const char* text, bool black = true);
int kickerWidth(const GfxRenderer& renderer, const char* text);
// Reading progress: a 1 px track and a fillH px fill, centered on cy.
void drawProgressLine(const GfxRenderer& renderer, int x, int cy, int width, int permille, int fillH);
// A small outlined tag ("已在书架"), its right edge at rightX, centered on cy.
// Returns its width.
int drawTag(const GfxRenderer& renderer, int rightX, int cy, const char* label);
// Thin chevron centered on (cx, cy) pointing right, left or down; `half` is an
// arm's reach.
enum class Chevron : uint8_t { Right, Left, Down };
void drawChevron(const GfxRenderer& renderer, int cx, int cy, int half, Chevron dir, bool black = true,
                 int stroke = 2);
// A Lucide list icon (components/icons/listIcons.h) in black or white.
void drawIcon(const GfxRenderer& renderer, const freeink::Icon& icon, int x, int y, bool black = true);
// Black capsule with a white label and a chevron after it (继续阅读 ›). The
// width grows with the label; returns the drawn rect.
Rect drawActionPill(const GfxRenderer& renderer, int x, int y, int minWidth, int height, int fontId,
                    const char* label);

// Slide switch: capsule track, round knob; on = black track, white knob.
void drawToggle(const GfxRenderer& renderer, int rightX, int centerY, bool on);
// Ringed "i": the detail affordance on a list row.
void drawInfo(const GfxRenderer& renderer, int centerX, int centerY, int diameter);
// A book block (outline, spine and label) in a w x h box: 浏览's book rows.
void drawBookGlyph(const GfxRenderer& renderer, int x, int y, int w, int h);
// The cover-grid and list glyphs of the view toggle.
void drawGridGlyph(const GfxRenderer& renderer, int cx, int cy);
void drawListGlyph(const GfxRenderer& renderer, int cx, int cy);
// Wrapped text, centered in [x, x + width); returns the y below it.
int drawCenteredLines(const GfxRenderer& renderer, int fontId, int x, int y, int width, const char* text,
                      int maxLines);

}  // namespace boboread
