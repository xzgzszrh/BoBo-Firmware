#pragma once

#include <GfxRenderer.h>
#include <MappedInputManager.h>

#include <algorithm>
#include <cmath>

#include "activities/Activity.h"
#include "activities/ActivityManager.h"
#include "activities/MainTab.h"
#include "components/ButtonDevice.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "components/icons/appsOrbIcon.h"
#include "components/icons/tabIcons.h"

namespace MainTabBarHelper {
// Button boards have no tab bar: the band at the foot is the page's guide bar.
constexpr int TAB_BAR_HEIGHT = buttonui::kEnabled ? buttonui::kGuideBarHeight : MainTabs::bottomBarHeight;
// Native-size tab masks, generated for the display density.
constexpr int ICON_SIZE = TAB_ICON_PX;
constexpr int UNDERLINE_HEIGHT = ui::pickPx(2, 3);
constexpr int UNDERLINE_GAP = ui::pickPx(6, 8);
// 导航线到图标顶部的距离，比原来大，让图标不贴线。
constexpr int BAR_TOP_GAP = ui::pickPx(12, 16);
constexpr int UNDERLINE_OVERHANG = 2;
// 应用球：黑色实心球，内嵌白色 Lucide layout-grid 图标，构建期预渲染（icons/appsOrbIcon.h）。
constexpr int ORB_DIAMETER = ui::pickPx(72, 90);
// Center offsets are independent of the radius; MainTabs owns the touch columns.
constexpr int ORB_CENTER_RIGHT = ui::pickPx(6, 8);
constexpr int ORB_CENTER_UP = ui::pickPx(6, 8);
constexpr int ORB_RISE = MainTabs::orbRise + (ORB_DIAMETER - MainTabs::orbDiameter) / 2 + ORB_CENTER_UP;
constexpr int ORB_HALO = ui::pickPx(3, 4);
constexpr int ORB_ACTIVE_GAP = ui::pickPx(3, 4);
// Content above the bar must clear the active ring, not just the disc.
constexpr int ORB_CONTENT_RISE = buttonui::kEnabled ? 0 : ORB_RISE + ORB_HALO + ORB_ACTIVE_GAP;
// The pre-rendered orb is drawn for exactly this geometry.
static_assert(apps_orb_icon::kDiameter == ORB_DIAMETER && apps_orb_icon::kHalo == ORB_HALO &&
              apps_orb_icon::kActiveGap == ORB_ACTIVE_GAP);

inline Rect getTabBarRect(const GfxRenderer& renderer) {
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  return Rect{0, h - TAB_BAR_HEIGHT, w, TAB_BAR_HEIGHT};
}

inline Rect getAppsOrbRect(const GfxRenderer& renderer) {
  const auto slot = MainTabs::tabBounds(MainTabs::orbSlot, renderer.getScreenWidth());
  const int cx = (slot.left + slot.right) / 2 + ORB_CENTER_RIGHT;
  return Rect{cx - ORB_DIAMETER / 2, renderer.getScreenHeight() - TAB_BAR_HEIGHT - ORB_RISE, ORB_DIAMETER,
              ORB_DIAMETER};
}

inline const uint8_t* tabIcon(const MainTab tab, const bool solid) {
  switch (tab) {
    case MainTab::Recent:
      return solid ? TabRecentSolidIcon : TabRecentLineIcon;
    case MainTab::Shelf:
      return solid ? TabShelfSolidIcon : TabShelfLineIcon;
    case MainTab::Tasks:
      return solid ? TabTasksSolidIcon : TabTasksLineIcon;
    case MainTab::Apps:
      return solid ? TabAppsSolidIcon : TabAppsLineIcon;
    default:
      return solid ? TabMeSolidIcon : TabMeLineIcon;
  }
}

// 应用球，以 (cx, cy) 为中心。白色底盘清出触摸圆（球 + 外晕，选中时再加外环间隔），
// 再贴预渲染的 1 bpp 墨迹：未选中是实心球，选中多一圈细黑环。
inline void drawAppsOrb(const GfxRenderer& renderer, const int cx, const int cy, const bool active) {
  namespace orb = apps_orb_icon;
  const int footprint = ORB_DIAMETER + 2 * (ORB_HALO + (active ? ORB_ACTIVE_GAP : 0));
  ui::chrome::fillCircle(renderer, cx - footprint / 2, cy - footprint / 2, footprint, false);
  const int size = active ? orb::kActiveSize : orb::kBallSize;
  renderer.drawInkMask(active ? orb::kActiveInk : orb::kBallInk, cx - size / 2, cy - size / 2, size, size);
}

inline void drawBottomBar(GfxRenderer& renderer, MainTab activeTab) {
  if constexpr (buttonui::kEnabled) return;  // the page draws its guide bar there
  namespace chrome = ui::chrome;
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  const int y = h - TAB_BAR_HEIGHT;
  // Braun: a hairline closes the page above the tabs and a dot marks the
  // selected one. Classic: open white band with an underline.
  const bool braun = chrome::braun();
  const int side = UITheme::getInstance().getMetrics().contentSidePadding;

  renderer.fillRect(0, y, w, TAB_BAR_HEIGHT, false);
  if (braun) chrome::rule(renderer, side, y, w - side * 2);

  // Icon plus marker are centered in the visible part of the bar, with
  // BAR_TOP_GAP of air between the top of the bar and the icon.
  int viewTop, viewRight, viewBottom, viewLeft;
  renderer.getOrientedViewableTRBL(&viewTop, &viewRight, &viewBottom, &viewLeft);
  const int visibleH = TAB_BAR_HEIGHT - viewBottom;
  const int markHeight = braun ? chrome::kDot : UNDERLINE_HEIGHT;
  const int groupH = ICON_SIZE + UNDERLINE_GAP + markHeight;
  const int iconY = y + std::max(BAR_TOP_GAP, (visibleH - groupH) / 2);
  const int markY = iconY + ICON_SIZE + UNDERLINE_GAP;

  // 从下标 1 开始：下标 0 是左下角的应用球。
  for (int i = 1; i < static_cast<int>(MainTabs::values.size()); ++i) {
    const MainTab tab = MainTabs::values[i];
    const bool isSelected = tab == activeTab;
    const auto bounds = MainTabs::tabBounds(i, w);
    const int iconX = (bounds.left + bounds.right - ICON_SIZE) / 2;
    renderer.drawIconGray(tabIcon(tab, isSelected), iconX, iconY, ICON_SIZE);

    if (!isSelected) continue;
    if (braun) {
      chrome::fillCircle(renderer, iconX + (ICON_SIZE - chrome::kDot) / 2, markY, chrome::kDot);
    } else {
      renderer.fillRect(iconX - UNDERLINE_OVERHANG, markY, ICON_SIZE + UNDERLINE_OVERHANG * 2, UNDERLINE_HEIGHT, true);
    }
  }

  const auto orb = getAppsOrbRect(renderer);
  drawAppsOrb(renderer, orb.x + orb.width / 2, orb.y + orb.height / 2, activeTab == MainTab::Apps);
}

inline MainTab tabAt(const int x, const int y, const GfxRenderer& renderer, const MainTab currentTab = MainTab::None) {
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  if (x < 0 || x >= w || y < 0 || y >= h) return MainTab::None;

  const auto orb = getAppsOrbRect(renderer);
  const int diameter = orb.width + 2 * (ORB_HALO + (currentTab == MainTab::Apps ? ORB_ACTIVE_GAP : 0));
  // Pixel centers keep the circular cap symmetric and its right/bottom edges half-open.
  const int dx = 2 * (x - orb.x) + 1 - orb.width;
  const int dy = 2 * (y - orb.y) + 1 - orb.height;
  if (dx * dx + dy * dy <= diameter * diameter) return MainTab::Apps;
  // Keep the full touch columns below the bar; only the raised circle claims page content.
  return y >= h - TAB_BAR_HEIGHT ? MainTabs::fromX(x, w) : MainTab::None;
}

inline bool handleTouch(int x, int y, const GfxRenderer& renderer, MainTab currentTab = MainTab::None) {
  const MainTab targetTab = tabAt(x, y, renderer, currentTab);
  if (targetTab == MainTab::None) {
    return x >= 0 && x < renderer.getScreenWidth() && y >= renderer.getScreenHeight() - TAB_BAR_HEIGHT &&
           y < renderer.getScreenHeight();
  }
  if (targetTab != currentTab) activityManager.goToMainTab(targetTab);
  return true;
}
}  // namespace MainTabBarHelper
