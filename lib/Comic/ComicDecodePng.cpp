// PNG pages: PNGdec scanlines to 8-bit gray (alpha over white) into the area resampler.
#include "ComicDecodeDetail.h"
#include <bobo/time.h>
#include <Memory.h>
#include <PNGdec.h>
#undef local

namespace comic::detail {
namespace {

// Decode-time bound: PNG inflates every pixel.
constexpr int64_t kMaxPngPixels = 16LL * 1000 * 1000;

int bytesPerPixel(const int pixelType) {
  switch (pixelType) {
    case PNG_PIXEL_TRUECOLOR:
      return 3;
    case PNG_PIXEL_GRAY_ALPHA:
      return 2;
    case PNG_PIXEL_TRUECOLOR_ALPHA:
      return 4;
    default:
      return 1;
  }
}

// PNGdec keeps the current and previous scanline (+ filter byte each) in its
// fixed ucPixels buffer; a wider image would overrun it.
bool fitsPngBuffer(const int width, const int pixelType, const int bpp) {
  int pitch = width * bytesPerPixel(pixelType);
  if ((pixelType == PNG_PIXEL_GRAYSCALE || pixelType == PNG_PIXEL_INDEXED) && bpp < 8) pitch = (width * bpp + 7) / 8;
  return (pitch + 1) * 2 + 32 <= PNG_MAX_BUFFERED_PIXELS;
}

bool supportedPngDepth(const int pixelType, const int bpp) {
  if (bpp == 8) return true;
  if (bpp != 1 && bpp != 2 && bpp != 4) return false;
  return pixelType == PNG_PIXEL_GRAYSCALE || pixelType == PNG_PIXEL_INDEXED;
}

uint8_t packedSample(const uint8_t* pixels, const int x, const int bpp) {
  if (bpp == 8) return pixels[x];
  const int bit = x * bpp;
  return (pixels[bit >> 3] >> (8 - bpp - (bit & 7))) & ((1u << bpp) - 1);
}

uint8_t expand(const uint8_t sample, const int bpp) {
  return bpp == 8 ? sample : static_cast<uint8_t>(sample * 255u / ((1u << bpp) - 1));
}

uint8_t luma(const uint8_t* rgb) { return static_cast<uint8_t>((rgb[0] * 77 + rgb[1] * 150 + rgb[2] * 29) >> 8); }

// Transparent pixels show the page: composited over white.
uint8_t overWhite(const uint8_t gray, const uint8_t alpha) {
  return static_cast<uint8_t>((gray * alpha + 255u * (255u - alpha)) / 255u);
}

// One scanline to 8-bit gray (the EPUB PNG converter's conversion).
void lineToGray(const uint8_t* pixels, uint8_t* out, const int width, const int pixelType, const int bpp,
                const uint8_t* palette, const bool hasAlpha, const uint32_t transparent) {
  switch (pixelType) {
    case PNG_PIXEL_GRAYSCALE:
      for (int x = 0; x < width; ++x) {
        const uint8_t sample = packedSample(pixels, x, bpp);
        out[x] = hasAlpha && sample == static_cast<uint8_t>(transparent) ? 255 : expand(sample, bpp);
      }
      break;
    case PNG_PIXEL_TRUECOLOR:
      for (int x = 0; x < width; ++x) {
        const uint8_t* p = pixels + x * 3;
        const uint32_t color = (static_cast<uint32_t>(p[0]) << 16) | (static_cast<uint32_t>(p[1]) << 8) | p[2];
        out[x] = hasAlpha && color == transparent ? 255 : luma(p);
      }
      break;
    case PNG_PIXEL_INDEXED:
      for (int x = 0; x < width; ++x) {
        const uint8_t index = packedSample(pixels, x, bpp);
        if (!palette) {
          out[x] = expand(index, bpp);
          continue;
        }
        const uint8_t gray = luma(palette + index * 3);
        out[x] = hasAlpha ? overWhite(gray, palette[768 + index]) : gray;
      }
      break;
    case PNG_PIXEL_GRAY_ALPHA:
      for (int x = 0; x < width; ++x) out[x] = overWhite(pixels[x * 2], pixels[x * 2 + 1]);
      break;
    case PNG_PIXEL_TRUECOLOR_ALPHA:
      for (int x = 0; x < width; ++x) out[x] = overWhite(luma(pixels + x * 4), pixels[x * 4 + 3]);
      break;
    default:
      memset(out, 255, width);
      break;
  }
}

struct PngSink {
  const std::atomic<bool>* cancel;
  Resampler* resampler;
  PNG* png;
  uint8_t* line;
  int width;
  uint32_t lastYield;
};

int pngDraw(PNGDRAW* draw) {
  auto& sink = *static_cast<PngSink*>(draw->pUser);
  if (sink.cancel && sink.cancel->load()) return 0;
  maybeYield(sink.lastYield);
  lineToGray(draw->pPixels, sink.line, sink.width, draw->iPixelType, draw->iBpp, draw->pPalette,
             draw->iHasAlpha != 0, sink.png->getTransparentColor());
  sink.resampler->push(sink.line);
  return 1;
}

// A streamed page. PNGdec opens by name: the "name" is the RangeFile.
void* rangeOpen(const char* name, int32_t* size) {
  auto* range = reinterpret_cast<RangeFile*>(const_cast<char*>(name));
  *size = static_cast<int32_t>(range->size);
  return range;
}

void rangeClose(void*) {}  // the RangeFile belongs to decodePng

int32_t rangeRead(PNGFILE* f, uint8_t* buffer, const int32_t length) {
  return static_cast<RangeFile*>(f->fHandle)->read(buffer, length);
}

int32_t rangeSeek(PNGFILE* f, const int32_t position) { return static_cast<RangeFile*>(f->fHandle)->seek(position); }

}  // namespace

bool decodePng(const PageBytes& page, const int boxW, const int boxH, const Fit fit, GrayPlane& gray,
               const std::atomic<bool>* cancel, DecodeStats& stats, int& outW, int& outH) {
  // PNGdec keeps ~44 KB of zlib and line state; heap-allocated per page.
  auto png = makeUniqueNoThrow<PNG>();
  if (!png) {
    LOG_ERR("COMIC", "OOM: PNG decoder");
    return false;
  }
  RangeFile range;
  if (!page.data && !range.open(page)) {
    LOG_ERR("COMIC", "Cannot open %s", page.filePath.c_str());
    return false;
  }
  const int opened = page.data ? png->openRAM(page.data.get(), static_cast<int>(page.size), pngDraw)
                               : png->open(reinterpret_cast<const char*>(&range), rangeOpen, rangeClose, rangeRead,
                                           rangeSeek, pngDraw);
  if (opened != PNG_SUCCESS) {
    LOG_ERR("COMIC", "PNG open failed (%d)", png->getLastError());
    return false;
  }
  const ScopedCleanup closeDecoder{[&png]() { png->close(); }};
  const int srcW = png->getWidth(), srcH = png->getHeight();
  stats.sourceWidth = static_cast<uint16_t>(std::min(srcW, 65535));
  stats.sourceHeight = static_cast<uint16_t>(std::min(srcH, 65535));
  const int pixelType = png->getPixelType(), bpp = png->getBpp();
  if (srcW <= 0 || srcH <= 0 || srcW > kMaxSide || srcH > kMaxSide ||
      static_cast<int64_t>(srcW) * srcH > kMaxPngPixels || !supportedPngDepth(pixelType, bpp) ||
      !fitsPngBuffer(srcW, pixelType, bpp)) {
    LOG_ERR("COMIC", "PNG %dx%d type %d depth %d not supported", srcW, srcH, pixelType, bpp);
    return false;
  }
  const Placement target = place(srcW, srcH, boxW, boxH, fit);
  Resampler resampler;
  auto line = HalMemory::allocatePsram(srcW);
  if (!line ||
      !resampler.begin(srcW, target.cropX, target.cropY, target.visW, target.visH, target.dstW, target.dstH, &gray)) {
    LOG_ERR("COMIC", "OOM: PNG line (%d px)", srcW);
    return false;
  }
  PngSink sink{cancel, &resampler, png.get(), line.get(), srcW, bobo::time::millis()};
  if (png->decode(&sink, 0) != PNG_SUCCESS) {
    LOG_ERR("COMIC", "PNG decode failed (%d)", png->getLastError());
    return false;
  }
  outW = target.dstW;
  outH = target.dstH;
  return resampler.finish();
}

}  // namespace comic::detail
