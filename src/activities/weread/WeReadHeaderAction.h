#pragma once

#include <GfxRenderer.h>

#include "components/HeaderBackTapTarget.h"
#include "components/UITheme.h"
#include "components/UiDensity.h"
#include "components/icons/refresh.h"

// Refresh button at the right of a WeRead header: the glyph is centred in a
// touch target spanning the band below the status strip, so it lines up with
// the header title whatever the theme's header metrics are.
namespace WeReadHeaderAction {
// S3: the 64px-wide refresh target the WeRead screens used before.
constexpr int kTargetWidth = ui::pick(64, 80);
constexpr int kIconSize = ui::kIconPx;  // RefreshIcon is a fixed-size bitmap

inline Rect rect(const int screenWidth) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int top = m.topPadding + m.batteryBarHeight;
  return Rect{screenWidth - kTargetWidth, top, kTargetWidth, m.headerHeight - m.batteryBarHeight};
}

// Same rect as the registered tap target, for taps that land before the
// screen has re-registered it.
inline bool contains(const int screenWidth, const int x, const int y) {
  const Rect r = rect(screenWidth);
  return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}

inline void draw(const GfxRenderer& renderer) {
  const Rect r = rect(renderer.getScreenWidth());
  HeaderActionTapTarget::set(r.x, r.y, r.width, r.height);
  renderer.drawIcon(RefreshIcon, r.x + (r.width - kIconSize) / 2, r.y + (r.height - kIconSize) / 2, kIconSize);
}
}  // namespace WeReadHeaderAction
