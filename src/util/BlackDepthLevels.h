#pragma once

#include <cstdint>
#include <cstdlib>

// 2.6 黑色深度 levels, plain C++ (host-tested, both boards compile it).
//
// 2.5 offered the three presets of the vendor firmware v2.0.77 in reference/
// (main/display/epd_refresh.cc kBlackDepthMv {1200, 1600, 2000}: 默认 / 中 / 强)
// and stored their index 0..2 under settings.json "panelBlackDepth".
// For 2.6: the vendor range
// 1.2-1.6 V in 0.1 V steps, five levels, stored as the level 0..4 under
// "panelBlackDepthLevel". A 2.5 value moves once to the nearest new level
// (1.2 -> 1.2, 1.6 -> 1.6, 2.0 -> 1.6); "panelBlackDepth" keeps being written
// with the nearest old preset so a downgrade to 2.5 still reads a sane value.
// Millivolts are the magnitude of the negative VCOM (1300 = -1.3 V).
namespace blackdepth {

inline constexpr int kLevels = 5;
inline constexpr int kLevelMv[kLevels] = {1200, 1300, 1400, 1500, 1600};
inline constexpr int kLegacyCount = 3;
inline constexpr int kLegacyMv[kLegacyCount] = {1200, 1600, 2000};

// The level whose voltage is nearest to mv (ties toward the lower, safer voltage).
inline uint8_t nearestLevel(const int mv) {
  uint8_t best = 0;
  for (uint8_t i = 1; i < kLevels; ++i)
    if (std::abs(kLevelMv[i] - mv) < std::abs(kLevelMv[best] - mv)) best = i;
  return best;
}

// 2.5's stored index (out of range = its default) -> the 2.6 level.
inline uint8_t fromLegacyIndex(const unsigned legacy) {
  return nearestLevel(kLegacyMv[legacy < kLegacyCount ? legacy : 0]);
}

// The 2.6 level -> the nearest 2.5 preset index (ties toward the lower voltage).
inline uint8_t toLegacyIndex(const unsigned level) {
  const int mv = kLevelMv[level < kLevels ? level : 0];
  uint8_t best = 0;
  for (uint8_t i = 1; i < kLegacyCount; ++i)
    if (std::abs(kLegacyMv[i] - mv) < std::abs(kLegacyMv[best] - mv)) best = i;
  return best;
}

}  // namespace blackdepth
