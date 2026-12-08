#include "WeReadTabBar.h"

#include <algorithm>

#include "HapticFeedback.h"
#include "activities/Activity.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "components/icons/tabIcons.h"

namespace WeReadTabBar {
namespace {
namespace chrome = ui::chrome;

constexpr int kSide = ui::pick(24, 32);
// The tab icons are the shared anti-aliased set (components/icons/tabIcons.h).
constexpr int kIcon = TAB_ICON_PX;
// The three tabs sit in fixed slots from the left: the first icon lines up with
// the page margin and the icons stay close together. The page-up / page-down
// capsule keeps the right end; the space between them stays empty.
constexpr int kTabPitch = ui::pick(72, 88);
constexpr int kIconInset = (kTabPitch - kIcon) / 2;
constexpr int kTabsLeft = kSide - kIconInset;
constexpr int kCapsuleW = ui::pick(124, 156);
constexpr int kCapsuleH = ui::pick(50, 62);
constexpr int kChevron = ui::pick(8, 10);
constexpr int kTabCount = 3;
constexpr WeReadTab kTabs[kTabCount] = {WeReadTab::Discover, WeReadTab::Shelf, WeReadTab::Me};

int iconTop(const GfxRenderer& renderer) { return top(renderer) + std::max(0, (kHeight - kIcon) / 2); }

Rect capsule(const GfxRenderer& renderer) {
  const int y = top(renderer) + (kHeight - kCapsuleH) / 2;
  return Rect{renderer.getScreenWidth() - kSide - kCapsuleW, y, kCapsuleW, kCapsuleH};
}

// Tabs occupy [kTabsLeft, tabsRight()), one kTabPitch slot each.
int slotWidth(const GfxRenderer&) { return kTabPitch; }
int tabsRight(const GfxRenderer& renderer) { return kTabsLeft + slotWidth(renderer) * kTabCount; }
int iconLeft(const GfxRenderer& renderer, const int i) { return kSide + slotWidth(renderer) * i; }

void drawChevron(const GfxRenderer& renderer, int cx, int cy, bool up, bool enabled) {
  const int dy = up ? -kChevron / 2 : kChevron / 2;
  if (enabled) {
    renderer.drawLine(cx - kChevron, cy - dy, cx, cy + dy, 2, true);
    renderer.drawLine(cx, cy + dy, cx + kChevron, cy - dy, 2, true);
    return;
  }
  // Disabled: a dotted chevron reads as grey on the 1-bit UI frame.
  for (int i = 0; i <= kChevron; i += 2) {
    renderer.drawPixel(cx - kChevron + i, cy - dy + (2 * dy * i) / kChevron, true);
    renderer.drawPixel(cx + kChevron - i, cy - dy + (2 * dy * i) / kChevron, true);
  }
}
}  // namespace

int top(const GfxRenderer& renderer) { return renderer.getScreenHeight() - kHeight; }

void draw(const GfxRenderer& renderer, const WeReadTab active, const bool canPageUp, const bool canPageDown) {
  const int w = renderer.getScreenWidth();
  const int y = top(renderer);
  renderer.fillRect(0, y, w, kHeight, false);
  chrome::rule(renderer, 0, y, w);
  const int iy = iconTop(renderer);
  for (int i = 0; i < kTabCount; ++i) {
    const bool selected = kTabs[i] == active;
    const uint8_t* icon = nullptr;
    switch (kTabs[i]) {
      case WeReadTab::Discover:
        icon = selected ? TabDiscoverSolidIcon : TabDiscoverLineIcon;
        break;
      case WeReadTab::Shelf:
        icon = selected ? TabShelfSolidIcon : TabShelfLineIcon;
        break;
      default:
        icon = selected ? TabMeSolidIcon : TabMeLineIcon;
        break;
    }
    renderer.drawIconGray(icon, iconLeft(renderer, i), iy, kIcon);
  }
  const Rect pill = capsule(renderer);
  chrome::strokeCapsule(renderer, pill, ui::pick(1, 2));
  const int mid = pill.x + pill.width / 2;
  renderer.drawLine(mid, pill.y, mid, pill.y + pill.height - 1, ui::pick(1, 2), true);
  const int cy = pill.y + pill.height / 2;
  drawChevron(renderer, pill.x + pill.width / 4, cy, true, canPageUp);
  drawChevron(renderer, pill.x + pill.width * 3 / 4, cy, false, canPageDown);
}

bool handleTap(const GfxRenderer& renderer, const int x, const int y, const WeReadTab current, int& pageDelta) {
  pageDelta = 0;
  if (y < top(renderer)) return false;
  const Rect pill = capsule(renderer);
  if (x >= pill.x - kSide / 2) {
    pageDelta = x < pill.x + pill.width / 2 ? -1 : 1;
    return true;
  }
  if (x >= kTabsLeft && x < tabsRight(renderer)) {
    const int slot = (x - kTabsLeft) / slotWidth(renderer);
    if (slot < kTabCount && kTabs[slot] != current) {
      haptic_feedback::touchAction();
      activityManager.goToWeRead(kTabs[slot]);
    }
  }
  return true;
}

}  // namespace WeReadTabBar
