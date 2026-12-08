#pragma once
#include <cstdint>
namespace freeink::ui {
enum class ScreenEdge : uint8_t { Top, Bottom, Left, Right };
enum class SwipeDir { None, Left, Right, Up, Down };
inline SwipeDir swipeDirection(int, int, int, int) { return SwipeDir::None; }
// S3 (appcore) passes the band width (fraction of the screen; negative = SDK default).
inline bool edgeSwipe(ScreenEdge, int, int, int, int, int, int, float = -1.0f) { return false; }
}  // namespace freeink::ui
