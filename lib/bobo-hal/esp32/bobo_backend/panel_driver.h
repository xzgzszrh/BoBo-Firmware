// bobo-hal ESP32 backend for <bobo/panel_driver.h>: HalDisplay's driver is freeink-sdk's EInkDisplay, the
// controller enum is BoardConfig's - the same types HalDisplay.h used to include directly (same order:
// Arduino.h, BoardConfig.h, EInkDisplay.h), so nothing about HalDisplay's layout or code changes.
#pragma once

#include <Arduino.h>
#include <BoardConfig.h>
#include <EInkDisplay.h>

#include <cstdint>
#include <type_traits>

namespace bobo::display {

using PanelDriver = ::EInkDisplay;
using Controller = ::BoardConfig::DisplayController;
inline constexpr uint16_t kPanelWidth = ::EInkDisplay::DISPLAY_WIDTH;
inline constexpr uint16_t kPanelHeight = ::EInkDisplay::DISPLAY_HEIGHT;
using ViewableInsets = ::BoardConfig::ViewableInsets;
BOBO_INLINE const ViewableInsets& viewableInsets() { return ::BoardConfig::ACTIVE.viewableInsets; }

}  // namespace bobo::display

static_assert(std::is_same_v<bobo::display::PanelDriver, EInkDisplay>, "PanelDriver is EInkDisplay");
static_assert(std::is_same_v<bobo::display::Controller, BoardConfig::DisplayController>, "Controller is BoardConfig's");
