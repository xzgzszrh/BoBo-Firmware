#pragma once

#include <cstdint>
#include <cstring>

class GfxRenderer;

// Fast black/white animation, on panels that can (SiFli SF32LB57: pipelined DU - every presented picture starts on
// the glass one scan frame (~12 ms) later and its changes land ~0.2 s after that, while the next pictures already
// start; app/anim_sifli.cpp). Between begin() and end() the caller draws pictures into the renderer's frame and
// presents them at most every kFrameMs; end() waits until the last change has landed. Afterwards the caller refreshes
// normally: the greys and the panel's bookkeeping come back with that refresh. Where available() is false (ESP32
// boards, night mode, 设置 › 显示 › 系统动画 off) the caller just refreshes as before (DisplayAnim.cpp: these defaults).
namespace displayanim {

bool supported();                           // the panel can animate (shows the 系统动画 setting)
bool available();                           // supported, the setting on, not in night mode
bool begin(const GfxRenderer& renderer);    // the renderer's frame is what the glass shows now
bool present(const GfxRenderer& renderer);  // one picture; false: dropped (earlier pictures still landing)
void end();                                 // every change has landed; refresh normally after it

constexpr unsigned long kFrameMs = 33;  // ~30 pictures a second

// Ease-out (cubic): step k of n as 0..1000.
inline int easeOut(const int k, const int n) {
  if (n <= 0 || k >= n) return 1000;
  if (k <= 0) return 0;
  const int64_t u = 1000 - static_cast<int64_t>(k) * 1000 / n;  // 1 - t, in thousandths
  return static_cast<int>(1000 - u * u * u / 1000000);
}

// A sheet pulled down from the top of a portrait screen, over a page, in the renderer's physical frame where a
// portrait row y is the physical column y of every physical row (SiFli's and the Metalio panels' Portrait):
// `visible` portrait rows of the sheet - its rows [sheetBottom - visible, sheetBottom) - at the top, the page below.
// (sheetBottom - visible) must be a multiple of 8; `rows` physical rows of `stride` bytes.
inline void composeTopSheet(uint8_t* dst, const uint8_t* sheet, const uint8_t* page, const int sheetBottom,
                            const int visible, const int rows, const int stride) {
  const int from = (sheetBottom - visible) / 8;
  const int whole = visible / 8, rest = visible % 8;
  const int tail = whole + (rest ? 1 : 0);
  for (int r = 0; r < rows; ++r) {
    uint8_t* d = dst + r * stride;
    const uint8_t* s = sheet + r * stride + from;
    const uint8_t* p = page + r * stride;
    if (whole) memcpy(d, s, whole);
    if (rest) {
      const uint8_t m = static_cast<uint8_t>(0xFF00u >> rest);  // the first `rest` columns (MSB first)
      d[whole] = static_cast<uint8_t>((s[whole] & m) | (p[whole] & ~m));
    }
    if (tail < stride) memcpy(d + tail, p + tail, stride - tail);
  }
}

}  // namespace displayanim
