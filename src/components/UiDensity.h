#pragma once

// Pixel density is selected at compile time. S3 readers (including the button
// boards) keep the base geometry; the 4.7" Plus has its own larger UI.
namespace ui {

#if defined(FREEINK_DEVICE_METALIO_EINK4PLUS) && FREEINK_DEVICE_METALIO_EINK4PLUS
inline constexpr bool kLargeScreen = true;
inline constexpr int kScaleNum = 7, kScaleDen = 5;
#else
inline constexpr bool kLargeScreen = false;
inline constexpr int kScaleNum = 1, kScaleDen = 1;
#endif

// S3 units; use for geometry shared across targets.
constexpr int px(const int base) { return (base * kScaleNum + kScaleDen / 2) / kScaleDen; }

// Optical scale of existing Plus-designed sizes (including UI font ppem).
inline constexpr int kPlusScalePermille = 1120;
constexpr int plusUnit(const int size) { return (size * kPlusScalePermille + 500) / 1000; }

// Board selector for non-pixel values and dimensions constrained by the panel.
template <typename T>
constexpr T pick(const T small, const T large) {
  return kLargeScreen ? large : small;
}

// A hand-tuned pixel pair, expressed in the original units of each board.
constexpr int pickPx(const int small, const int plus) { return pick(small, plusUnit(plus)); }

// A size designed in original Plus units, with S3 using 0.8x that geometry.
constexpr int sz(const int plus) { return pick((plus * 4 + 2) / 5, plusUnit(plus)); }

// Fixed bitmap assets in components/icons: must match their generated size.
inline constexpr int kIconPx = pickPx(32, 40);

}  // namespace ui
