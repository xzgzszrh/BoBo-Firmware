#pragma once

// Button-only BoBoOS boards (no touch screen): JianShu Y1 and E39P1.
//
// Four keys under the screen, two page keys on the edges, a power key. The UI
// keeps a guide bar of four cells level with the front keys at the bottom of
// every screen, and the home screen maps its six zones straight onto the six
// keys.

#include <BoardConfig.h>
#include <stdint.h>

#if (defined(FREEINK_DEVICE_JIANSHU_Y1) && FREEINK_DEVICE_JIANSHU_Y1) || \
    (defined(FREEINK_DEVICE_E39P1) && FREEINK_DEVICE_E39P1) ||           \
    (defined(FREEINK_DEVICE_E39P1_42) && FREEINK_DEVICE_E39P1_42)
#define BOBO_BUTTON_UI 1
#else
#define BOBO_BUTTON_UI 0
#endif

namespace buttonui {

inline constexpr bool kEnabled = BOBO_BUTTON_UI != 0;

// Where the two page keys sit. Y1: both on the right edge (upper = previous).
// E39P1: one on each side edge (left = previous).
enum class SideKeys : uint8_t { LeftRight, RightPair };
#if defined(FREEINK_DEVICE_JIANSHU_Y1) && FREEINK_DEVICE_JIANSHU_Y1
inline constexpr SideKeys kSideKeys = SideKeys::RightPair;
#else
inline constexpr SideKeys kSideKeys = SideKeys::LeftRight;
#endif

// Front keys left to right are 返回 / 上一个 / 下一个 / 确认. The guide bar gets
// its labels in hardware order (BTN_BACK, BTN_CONFIRM, BTN_LEFT, BTN_RIGHT), so
// this maps a hardware index to its column under the screen.
inline constexpr int kColumnOfHardwareKey[4] = {0, 3, 1, 2};

// Guide bar band at the bottom of the portrait screen (S3 units).
inline constexpr int kGuideBarHeight = 52;

}  // namespace buttonui
