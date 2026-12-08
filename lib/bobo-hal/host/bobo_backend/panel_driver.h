// bobo-hal host backend for <bobo/panel_driver.h>: a test that compiles the real lib/hal/HalDisplay.h gives it
// the same stub headers as before (Arduino.h, BoardConfig.h, EInkDisplay.h), and HalDisplay names them through
// these aliases.
#pragma once

#include <Arduino.h>
#include <BoardConfig.h>
#include <EInkDisplay.h>

#include <cstdint>

namespace bobo::display {

using PanelDriver = ::EInkDisplay;
using Controller = ::BoardConfig::DisplayController;
inline constexpr uint16_t kPanelWidth = ::EInkDisplay::DISPLAY_WIDTH;
inline constexpr uint16_t kPanelHeight = ::EInkDisplay::DISPLAY_HEIGHT;
struct ViewableInsets {
  uint8_t top = 0, right = 0, bottom = 0, left = 0;
};
inline const ViewableInsets& viewableInsets() {
  static const ViewableInsets none;
  return none;
}

}  // namespace bobo::display
