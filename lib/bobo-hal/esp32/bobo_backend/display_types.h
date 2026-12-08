// bobo-hal ESP32 backend: the refresh modes of <bobo/display.h> are HalDisplay's RefreshMode values
// themselves, with HalDisplay's underlying type, so converting between the two is no instruction at all.
// FreeInkDisplay has three modes; the other names map onto the nearest one (Auto, Partial, Text, Ui -> Fast:
// the differential update; Init -> Full: the ghost-clearing one).
#pragma once

#include <HalDisplay.h>

#include <type_traits>

namespace bobo::display {

enum class Waveform : std::underlying_type_t<HalDisplay::RefreshMode> {
  Full = HalDisplay::FULL_REFRESH,
  Half = HalDisplay::HALF_REFRESH,
  Fast = HalDisplay::FAST_REFRESH,
  Auto = HalDisplay::FAST_REFRESH,
  Partial = HalDisplay::FAST_REFRESH,
  Text = HalDisplay::FAST_REFRESH,
  Ui = HalDisplay::FAST_REFRESH,
  Init = HalDisplay::FULL_REFRESH,
};

}  // namespace bobo::display
