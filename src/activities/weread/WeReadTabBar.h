#pragma once

#include <GfxRenderer.h>

#include "activities/MainTab.h"

// Bottom bar of the 微信读书 app, after the official e-ink client: the 发现 /
// 书架 / 我 icons on the left and a page-up / page-down capsule on the right.
namespace WeReadTabBar {

inline constexpr int kHeight = MainTabs::bottomBarHeight;

int top(const GfxRenderer& renderer);
void draw(const GfxRenderer& renderer, WeReadTab active, bool canPageUp, bool canPageDown);

// A tap at or below top(): switches to another tab and returns true. Sets
// pageDelta to -1 / +1 for the capsule halves, 0 otherwise.
bool handleTap(const GfxRenderer& renderer, int x, int y, WeReadTab current, int& pageDelta);

}  // namespace WeReadTabBar
