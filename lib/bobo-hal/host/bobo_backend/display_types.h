// bobo-hal host backend: refresh modes of <bobo/display.h> on the PC, all distinct (see config.h).
#pragma once

#include <cstdint>

namespace bobo::display {

enum class Waveform : uint8_t { Full = 0, Half = 1, Fast = 2, Auto = 3, Partial = 4, Text = 5, Init = 6, Ui = 7 };

}  // namespace bobo::display
