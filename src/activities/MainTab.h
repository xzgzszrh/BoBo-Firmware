#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

#include "components/UiDensity.h"
#include "components/themes/BaseTheme.h"

// 系统底部导航：左下角是圆形的应用球（Apps），右侧依次是最近阅读（Today 页）、事项、我的。
// 书架属于微信读书 app，不在这个导航里；枚举值保留给 app 自己的标签使用。
enum class MainTab : uint8_t { None, Recent, Shelf, Apps, Me, Tasks };
// 微信读书 app 自己的三个标签：发现、书架、我的。
enum class WeReadTab : uint8_t { None, Discover, Shelf, Me };
enum class MainTabFocus : uint8_t { Tabs, Content };
enum class MainTabContentEdge : uint8_t { First, Last };

struct MainTabLayout {
  Rect tabBar;
  Rect statusBar;
  Rect content;
};

namespace MainTabs {
inline constexpr int controlGap = ui::pickPx(6, 8);
inline constexpr int statusBarHeight = ui::pickPx(28, 34);
// Bottom navigation band.
inline constexpr int bottomBarHeight = ui::pickPx(76, 96);
// 从左到右：应用球、最近阅读、事项、我的。
inline constexpr std::array<MainTab, 4> values = {MainTab::Apps, MainTab::Recent, MainTab::Tasks, MainTab::Me};
// values 中应用球所在的下标，其余下标是三个文字标签。
inline constexpr int orbSlot = 0;
inline constexpr int slotCount = static_cast<int>(values.size()) - 1;
// 应用球：左下角的圆形按钮，顶部高出导航线 orbRise，离左边缘 orbInset（不贴角）。
inline constexpr int orbDiameter = ui::pickPx(64, 80);
inline constexpr int orbRise = ui::pickPx(12, 14);
inline constexpr int orbInset = ui::pickPx(24, 32);
inline constexpr int orbSlotWidth = orbInset * 2 + orbDiameter;

constexpr int indexOf(const MainTab tab) {
  const auto found = std::find(values.begin(), values.end(), tab);
  return found == values.end() ? -1 : static_cast<int>(found - values.begin());
}

constexpr MainTab adjacent(const MainTab tab, const int direction) {
  const int index = indexOf(tab);
  if (index < 0) return MainTab::None;
  const int count = static_cast<int>(values.size());
  return values[(index + (direction < 0 ? count - 1 : 1)) % count];
}

struct TabBounds {
  int left;
  int right;
};

// 触摸列：应用球占左侧 orbSlotWidth，三个标签平分剩下的宽度。
constexpr TabBounds tabBounds(const int index, const int width) {
  if (index == orbSlot) return {0, orbSlotWidth};
  const int tabLeft = orbSlotWidth;
  const int tabWidth = width - orbSlotWidth;
  const int i = index - 1;
  return {tabLeft + tabWidth * i / slotCount + controlGap / 2,
          tabLeft + tabWidth * (i + 1) / slotCount - controlGap / 2};
}

constexpr MainTab fromX(const int x, const int width) {
  if (x < 0 || width <= 0 || x >= width) return MainTab::None;
  for (size_t i = 0; i < values.size(); ++i) {
    const auto bounds = tabBounds(static_cast<int>(i), width);
    if (x >= bounds.left && x < bounds.right) return values[i];
  }
  return MainTab::None;
}

constexpr MainTab backTarget(const MainTab tab) { return tab == MainTab::Recent ? MainTab::None : MainTab::Recent; }

constexpr bool showsStatusBar(const bool usesMainTabs, const bool hasTouch, const bool tabsAtBottom) {
  return usesMainTabs && hasTouch && tabsAtBottom;
}

inline MainTabLayout layout(const Rect& safeArea, const int topPadding, const int tabHeight, const bool tabsAtBottom,
                            const int statusHeight = 0) {
  const int top = safeArea.y + topPadding;
  const int bottom = safeArea.y + safeArea.height;
  const int status = tabsAtBottom ? statusHeight : 0;
  const int gap = status > 0 ? controlGap : 0;
  const int tabTop = tabsAtBottom ? bottom - tabHeight : top;
  const int contentTop = tabsAtBottom ? top + status + gap : top + tabHeight;
  const int contentBottom = tabsAtBottom ? tabTop - gap : bottom;
  return {Rect{safeArea.x, tabTop, safeArea.width, tabHeight}, Rect{safeArea.x, top, safeArea.width, status},
          Rect{safeArea.x, contentTop, safeArea.width, std::max(0, contentBottom - contentTop)}};
}

constexpr int contentEdgeIndex(const MainTabContentEdge edge, const int count) {
  if (count <= 0) return 0;
  switch (edge) {
    case MainTabContentEdge::First:
      return 0;
    case MainTabContentEdge::Last:
      return count - 1;
  }
  return 0;
}
}  // namespace MainTabs
