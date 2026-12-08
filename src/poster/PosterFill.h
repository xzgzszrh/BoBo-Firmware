#pragma once

#include <cstdint>

// Where a 画报 lands on the lock screen: it always fills the screen (cover),
// centred, the screen edge cutting whatever overflows, whatever
// sleepScreenCoverMode says. A poster smaller than the screen on either side
// (a 480x800 one on the 684x1216 Plus) is enlarged until both sides reach the
// screen (GfxRenderer::drawBitmapUpscaled). One at least as large both ways is
// scaled down by drawBitmap bounded on one side only: the side that needs the
// least shrinking ends exactly at the screen's edges, the other overflows.
namespace poster {

struct FillPlacement {
  int x = 0;
  int y = 0;
  // upscale: the enlarged size (at least the bitmap's). Otherwise drawBitmap's
  // maxWidth / maxHeight, 0 = unbounded.
  int width = 0;
  int height = 0;
  bool upscale = false;
};

inline FillPlacement fillPlacement(const int bitmapW, const int bitmapH, const int screenW, const int screenH) {
  FillPlacement f;
  if (bitmapW <= 0 || bitmapH <= 0 || screenW <= 0 || screenH <= 0) return f;
  const int64_t bw = bitmapW, bh = bitmapH, sw = screenW, sh = screenH;
  // Cover: the larger of the two scales; the width's when sw / bw >= sh / bh.
  const bool widthBinds = sw * bh >= sh * bw;
  if (bw < sw || bh < sh) {
    if (widthBinds) {
      f.width = screenW;
      f.height = static_cast<int>((bh * sw + bw - 1) / bw);
    } else {
      f.height = screenH;
      f.width = static_cast<int>((bw * sh + bh - 1) / bh);
    }
    f.x = (screenW - f.width) / 2;
    f.y = (screenH - f.height) / 2;
    f.upscale = true;
    return f;
  }
  if (widthBinds) {
    f.width = screenW;
    f.y = static_cast<int>((sh - bh * sw / bw) / 2);
  } else {
    f.height = screenH;
    f.x = static_cast<int>((sw - bw * sh / bh) / 2);
  }
  return f;
}

}  // namespace poster
