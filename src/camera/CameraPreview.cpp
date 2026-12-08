// The live view's frames on the panel (CameraUi.h drawJpeg): luma only, levels
// stretched, scaled to fit, ordered-dithered to black and white.
#include <JPEGDEC.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <cstring>
#include <new>
#include <vector>

#include "CameraUi.h"

namespace camera::ui {
namespace {

// The decoded luma, row by row (JPEGDEC hands it over in strips one MCU high).
struct Gray {
  uint8_t* pixels = nullptr;
  int w = 0;
  int h = 0;
};

int onStrip(JPEGDRAW* draw) {
  auto* g = static_cast<Gray*>(draw->pUser);
  const auto* src = reinterpret_cast<const uint8_t*>(draw->pPixels);
  const int n = std::min(draw->iWidthUsed, g->w - draw->x);
  for (int y = 0; y < draw->iHeight && n > 0; ++y) {
    const int row = draw->y + y;
    if (row >= g->h) break;
    memcpy(g->pixels + static_cast<size_t>(row) * g->w + draw->x, src + static_cast<size_t>(y) * draw->iWidth, n);
  }
  return 1;
}

// A 4x4 ordered dither: the same scene gives the same dots frame after frame, so a
// fast refresh flips few pixels (error diffusion would shimmer).
constexpr uint8_t kBayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

void drawGray(const GfxRenderer& r, const Gray& g, const Rect& area) {
  // Levels from every 4th pixel, 1% clipped at each end: a webcam's picture is
  // flat on the panel without it.
  uint32_t hist[256] = {};
  const size_t count = static_cast<size_t>(g.w) * g.h;
  uint32_t samples = 0;
  for (size_t i = 0; i < count; i += 4, ++samples) ++hist[g.pixels[i]];
  const uint32_t clip = samples / 100;
  int lo = 0;
  for (uint32_t acc = hist[0]; lo < 255 && acc <= clip;) acc += hist[++lo];
  int hi = 255;
  for (uint32_t acc = hist[255]; hi > 0 && acc <= clip;) acc += hist[--hi];
  if (hi - lo < 48) {  // a flat scene (or a covered lens): no wild stretch
    const int mid = (lo + hi) / 2;
    lo = std::max(0, mid - 24);
    hi = std::min(255, mid + 24);
  }
  uint8_t lut[256];
  for (int v = 0; v < 256; ++v) lut[v] = static_cast<uint8_t>(std::clamp((v - lo) * 255 / (hi - lo), 0, 255));

  // Fit, keeping the aspect, centred in the area.
  const int dw = std::min(area.width, area.height * g.w / g.h);
  const int dh = std::min(area.height, dw * g.h / g.w);
  if (dw <= 0 || dh <= 0) return;
  const int ox = area.x + (area.width - dw) / 2;
  const int oy = area.y + (area.height - dh) / 2;
  std::vector<uint16_t> cols(dw);
  for (int x = 0; x < dw; ++x) cols[x] = static_cast<uint16_t>(x * g.w / dw);
  for (int y = 0; y < dh; ++y) {
    const uint8_t* row = g.pixels + static_cast<size_t>(y * g.h / dh) * g.w;
    const int py = oy + y;
    const uint8_t* bayer = kBayer[py & 3];
    for (int x = 0; x < dw; ++x) {
      const int px = ox + x;
      if (lut[row[cols[x]]] < bayer[px & 3] * 16 + 8) r.drawPixel(px, py, true);
    }
  }
}

}  // namespace

bool drawJpeg(const GfxRenderer& r, const uint8_t* jpeg, const size_t len, const Rect& area) {
  if (!jpeg || len < 4 || area.width <= 0 || area.height <= 0) return false;
  // The decoder (~17 KB) in internal RAM when there is room: it decodes faster there.
  void* memory = heap_caps_malloc(sizeof(JPEGDEC), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!memory) memory = heap_caps_malloc(sizeof(JPEGDEC), MALLOC_CAP_SPIRAM);
  if (!memory) return false;
  auto* decoder = new (memory) JPEGDEC();
  Gray g;
  bool ok = decoder->openRAM(const_cast<uint8_t*>(jpeg), static_cast<int>(len), onStrip) == 1;
  if (ok) {
    g.w = decoder->getWidth();
    g.h = decoder->getHeight();
    ok = g.w > 0 && g.h > 0 && g.w <= 2048 && g.h <= 2048;
  }
  if (ok) {
    g.pixels = static_cast<uint8_t*>(heap_caps_malloc(static_cast<size_t>(g.w) * g.h, MALLOC_CAP_SPIRAM));
    ok = g.pixels != nullptr;
  }
  if (ok) {
    memset(g.pixels, 0x80, static_cast<size_t>(g.w) * g.h);  // a strip that never comes stays gray
    decoder->setPixelType(EIGHT_BIT_GRAYSCALE);
    decoder->setUserPointer(&g);
    ok = decoder->decode(0, 0, JPEG_LUMA_ONLY) == 1;
  }
  decoder->close();
  decoder->~JPEGDEC();
  heap_caps_free(memory);
  if (ok) drawGray(r, g, area);
  heap_caps_free(g.pixels);
  return ok;
}

}  // namespace camera::ui
