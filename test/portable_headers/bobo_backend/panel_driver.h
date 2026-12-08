#pragma once
#include <cstdint>
namespace bobo::display {
struct PanelDriver { uint8_t* frame = nullptr; };
enum class Controller : uint8_t { SSD1677, UC8279, Other };
inline constexpr uint16_t kPanelWidth = 480, kPanelHeight = 800;
struct ViewableInsets { uint8_t top = 0, right = 0, bottom = 0, left = 0; };
inline const ViewableInsets& viewableInsets() { static const ViewableInsets v; return v; }
}
