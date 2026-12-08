// bobo-hal: the platform's panel driver object and the panel value types that lib/hal/HalDisplay.h names, so
// HalDisplay.h (and GfxRenderer.h, which includes it) carry no Arduino / FreeRTOS / BoardConfig / driver header
// of their own (GfxRenderer keeps calling
// HalDisplay, HalDisplay is the thin portable layer over the platform's panel).
//
// The backend (<bobo_backend/panel_driver.h>) defines, in namespace bobo::display:
//   PanelDriver   the driver object HalDisplay holds by value (ESP32: freeink-sdk's EInkDisplay, i.e. the
//                 FreeInkDisplay dispatcher over EPDiy / SSD1677 / ...; SiFli: the backend's panel state)
//   Controller    the display controller enum (ESP32: BoardConfig::DisplayController). Portable code compares
//                 against Controller::SSD1677 and Controller::UC8279, so every backend's enum has those names.
//   kPanelWidth, kPanelHeight   native frame size in pixels (constexpr uint16_t; ESP32: EInkDisplay's)
//   ViewableInsets   struct of uint8_t top, right, bottom, left: pixels of the panel's native portrait frame
//                    hidden under the bezel (ESP32: BoardConfig::ViewableInsets)
//   const ViewableInsets& viewableInsets()   this board's insets (BOBO_INLINE; ESP32: BoardConfig::ACTIVE's,
//                    chosen at run time among the boards a build supports; SiFli: a constant)
// The grayscale value types (freeink::GrayscaleMode / GrayscaleCapabilities / ...) come from the portable
// freeink-sdk header <GrayscaleCapabilities.h> (only <stdint.h>), included by HalDisplay.h itself.
// ESP32: the same types as before (aliases), so HalDisplay's layout and every member access compile exactly as
// they did; static_asserts in esp32/bobo_backend/panel_driver.h.
#pragma once

#include <bobo/hal.h>

#include <bobo_backend/panel_driver.h>
