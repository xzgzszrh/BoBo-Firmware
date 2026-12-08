#pragma once

// Back from the right edge, as on the SiFli port (its edge strip, app/edge_nav.h):
// a leftward swipe that starts in the right kBandFrac of the screen and stays
// flatter than 0.45 (24.2 deg). That slope keeps it apart from the right hand's
// thumb arc (arcmenu::SwipeRule: at least 25 deg downward), which ActivityManager
// tries first. Only screens that never page with horizontal swipes turn it on
// (Activity::rightEdgeBack()); the left-edge Back is unchanged.
namespace edgeback {

inline constexpr float kBandFrac = 0.05f;
inline constexpr int kSlopeNum = 45;  // |dy| * 100 < |dx| * 45
inline constexpr int kSlopeDen = 100;

constexpr bool rightEdgeBack(const int sx, const int sy, const int ex, const int ey, const int screenW) {
  const int dx = ex - sx;
  const int ady = ey > sy ? ey - sy : sy - ey;
  return screenW > 0 && sx >= screenW - static_cast<int>(screenW * kBandFrac) && dx < 0 &&
         ady * kSlopeDen < -dx * kSlopeNum;
}

}  // namespace edgeback
