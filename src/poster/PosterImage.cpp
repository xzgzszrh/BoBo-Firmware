#include "PosterImage.h"

#include <Bitmap.h>
#include <GfxRenderer.h>
#include <bobo/storage.h>
#include <Logging.h>

#include <algorithm>
#include <cstring>

namespace poster {
namespace {

constexpr uint8_t kLum[4] = {0, 85, 170, 255};
constexpr uint8_t kBayer4[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};

bool black(const uint32_t avg, const int x, const int y) {
  return avg < static_cast<uint32_t>(kBayer4[((y & 3) << 2) | (x & 3)] * 16 + 8);
}

}  // namespace

bool makeThumb(const char* path, const int maxW, const int maxH, const bool upright, Thumb& out) {
  out.w = out.h = 0;
  out.bits.reset();
  if (!path || !path[0] || maxW <= 0 || maxH <= 0) return false;
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("POSTER", path, file)) return false;
  Bitmap bmp(file);
  if (bmp.parseHeaders() != BmpReaderError::Ok) {
    LOG_ERR("POSTER", "not a readable BMP: %s", path);
    return false;
  }
  const int sw = bmp.getWidth();
  const int sh = bmp.getHeight();
  if (sw <= 0 || sh <= 0) return false;
  // The size as shown: an upright landscape poster is the file turned back.
  const int lw = upright ? sh : sw;
  const int lh = upright ? sw : sh;
  const float scale = std::min(1.0f, std::min(static_cast<float>(maxW) / lw, static_cast<float>(maxH) / lh));
  const int dw = std::max(1, static_cast<int>(lw * scale));
  const int dh = std::max(1, static_cast<int>(lh * scale));
  const size_t stride = (static_cast<size_t>(dw) + 7) / 8;
  auto bits = HalMemory::allocatePsram(stride * dh);
  // One output line of sums: a row (portrait) or a column (upright landscape).
  const int lineLen = upright ? dh : dw;
  auto sumBuf = HalMemory::allocatePsram(static_cast<size_t>(lineLen) * (sizeof(uint32_t) + sizeof(uint16_t)));
  const size_t decoded = (static_cast<size_t>(sw) + 3) / 4;
  auto rows = HalMemory::allocatePsram(decoded + static_cast<size_t>(bmp.getRowBytes()));
  if (!bits || !sumBuf || !rows) {
    LOG_ERR("POSTER", "OOM: thumbnail %dx%d", dw, dh);
    return false;
  }
  memset(bits.get(), 0, stride * dh);
  auto* sums = reinterpret_cast<uint32_t*>(sumBuf.get());
  auto* counts = reinterpret_cast<uint16_t*>(sumBuf.get() + static_cast<size_t>(lineLen) * sizeof(uint32_t));
  uint8_t* decodedRow = rows.get();
  uint8_t* rawRow = rows.get() + decoded;

  auto flush = [&](const int line) {
    for (int k = 0; k < lineLen; ++k) {
      if (!counts[k]) continue;
      const uint32_t avg = sums[k] / counts[k];
      const int x = upright ? line : k;
      const int y = upright ? k : line;
      if (x < 0 || x >= dw || y < 0 || y >= dh) continue;
      if (black(avg, x, y)) bits[static_cast<size_t>(y) * stride + x / 8] |= static_cast<uint8_t>(0x80 >> (x & 7));
    }
    memset(sums, 0, static_cast<size_t>(lineLen) * sizeof(uint32_t));
    memset(counts, 0, static_cast<size_t>(lineLen) * sizeof(uint16_t));
  };
  memset(sums, 0, static_cast<size_t>(lineLen) * sizeof(uint32_t));
  memset(counts, 0, static_cast<size_t>(lineLen) * sizeof(uint16_t));

  int current = -1;
  for (int i = 0; i < sh; ++i) {
    if (bmp.readNextRow(decodedRow, rawRow) != BmpReaderError::Ok) {
      LOG_ERR("POSTER", "short BMP: %s (row %d)", path, i);
      break;
    }
    const int sy = bmp.isTopDown() ? i : sh - 1 - i;
    // Upright: source row sy is column lx = sy of the landscape picture.
    const int line = upright ? static_cast<int>(static_cast<int64_t>(sy) * dw / lw)
                             : static_cast<int>(static_cast<int64_t>(sy) * dh / lh);
    if (line != current) {
      if (current >= 0) flush(current);
      current = line;
    }
    for (int sx = 0; sx < sw; ++sx) {
      const uint8_t v = (decodedRow[sx / 4] >> (6 - (sx % 4) * 2)) & 3;
      // Upright: source column sx is row ly = sw - 1 - sx of the landscape picture.
      const int k = upright ? static_cast<int>(static_cast<int64_t>(sw - 1 - sx) * dh / lh)
                            : static_cast<int>(static_cast<int64_t>(sx) * dw / lw);
      if (k < 0 || k >= lineLen || counts[k] == UINT16_MAX) continue;
      sums[k] += kLum[v];
      ++counts[k];
    }
  }
  if (current >= 0) flush(current);
  out.w = static_cast<uint16_t>(dw);
  out.h = static_cast<uint16_t>(dh);
  out.bits = std::move(bits);
  return true;
}

void drawThumb(const GfxRenderer& renderer, const Thumb& thumb, const int x, const int y) {
  if (!thumb.valid()) return;
  const size_t stride = (static_cast<size_t>(thumb.w) + 7) / 8;
  for (int j = 0; j < thumb.h; ++j) {
    const uint8_t* row = thumb.bits.get() + static_cast<size_t>(j) * stride;
    for (size_t b = 0; b < stride; ++b) {
      const uint8_t byte = row[b];
      if (!byte) continue;
      for (int k = 0; k < 8; ++k) {
        if (!(byte & (0x80 >> k))) continue;
        const int px = static_cast<int>(b * 8) + k;
        if (px < thumb.w) renderer.drawPixel(x + px, y + j, true);
      }
    }
  }
}

}  // namespace poster
