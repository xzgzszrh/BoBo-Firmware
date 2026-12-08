#pragma once
#include <BoardConfig.h>

#include <cstdint>

// 4.7" (Metalio E-Ink 4 Plus) 黑色深度: the vendor firmware's user VCOM setting.
// 2.6: five levels -1.2 .. -1.6 V in 0.1 V steps (freeink-sdk MetalioPlusVcom.h,
// util/BlackDepthLevels.h); 2.5 had three presets (-1.2 / -1.6 / -2.0 V).
// SETTINGS.panelBlackDepth keeps the level (0..4, settings.json "panelBlackDepthLevel";
// a 2.5 "panelBlackDepth" migrates to the nearest level once, CrossPointSettings.cpp).
// It is applied after the display starts at every boot and when the page changes it,
// and takes effect at the next refresh. The PMIC's EEPROM is never written.
// Other boards: no-ops.
#if FREEINK_DEVICE_METALIO_EINK4PLUS
#include <MetalioPlusVcom.h>

#include "CrossPointSettings.h"
#include "util/BlackDepthLevels.h"

namespace panelvcom {
constexpr uint8_t kDepthCount = freeink::metalioplus::BLACK_DEPTH_COUNT;
static_assert(kDepthCount == blackdepth::kLevels, "SDK black-depth table and the app's levels differ");
static_assert(freeink::metalioplus::BLACK_DEPTH_MV[0] == blackdepth::kLevelMv[0] &&
                  freeink::metalioplus::BLACK_DEPTH_MV[kDepthCount - 1] == blackdepth::kLevelMv[kDepthCount - 1],
              "SDK black-depth table and the app's levels differ");

inline int depthMv(const uint8_t depth) {
  return freeink::metalioplus::BLACK_DEPTH_MV[depth < kDepthCount ? depth : 0];
}

// The depth the panel driver targets now (0..4; 0 when the driver holds anything else).
inline uint8_t activeDepth() {
  const int mv = freeink::metalioplus::panelVcomTargetMv();
  for (uint8_t i = 0; i < kDepthCount; ++i)
    if (freeink::metalioplus::BLACK_DEPTH_MV[i] == mv) return i;
  return 0;
}

// Out of range is refused (the five levels only).
inline bool apply(const uint8_t depth) {
  return depth < kDepthCount && freeink::metalioplus::requestPanelVcom(depthMv(depth));
}

// Boot: the saved choice (a value out of range was already reset to 0 by the settings load).
inline void applySaved() { apply(SETTINGS.panelBlackDepth < kDepthCount ? SETTINGS.panelBlackDepth : 0); }
}  // namespace panelvcom
#else
namespace panelvcom {
inline void applySaved() {}
}  // namespace panelvcom
#endif
