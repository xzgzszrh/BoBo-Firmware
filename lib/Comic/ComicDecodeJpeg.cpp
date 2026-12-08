// JPEG pages: JPEGDEC (8-bit gray, scaled in the DCT) into the area resampler.
#include "ComicDecodeDetail.h"
// After the shared header: JPEGDEC defines byte-order macros of its own.
#include <JPEGDEC.h>
#include <Memory.h>
#include <bobo/time.h>
namespace comic::detail {
namespace {

// Decode-time bound: JPEGDEC scales in the DCT (1/2..1/8) but still reads every coefficient.
constexpr int64_t kMaxJpegPixels = 40LL * 1000 * 1000;
// A JPEGDEC block is at most one MCU (16 rows) tall.
constexpr int kBandRows = 16;

struct JpegSink {
  const std::atomic<bool>* cancel;
  Resampler* resampler;
  uint8_t* band;  // width x kBandRows, one MCU row of the scaled image
  int width;
  int height;
  int bandY;
  int bandRows;
  uint32_t lastYield;
};

void flushBand(JpegSink& sink) {
  if (sink.bandY < 0) return;
  for (int r = 0; r < sink.bandRows && sink.bandY + r < sink.height; ++r)
    sink.resampler->push(sink.band + static_cast<size_t>(r) * sink.width);
  sink.bandY = -1;
}

// JPEGDEC hands over one block (a few MCUs) at a time, left to right along an
// MCU row; the row goes to the resampler once its right edge has arrived.
int jpegDraw(JPEGDRAW* draw) {
  auto& sink = *static_cast<JpegSink*>(draw->pUser);
  if (sink.cancel && sink.cancel->load()) return 0;
  maybeYield(sink.lastYield);
  if (draw->y != sink.bandY) {
    flushBand(sink);
    sink.bandY = draw->y;
    sink.bandRows = std::min(draw->iHeight, kBandRows);
    memset(sink.band, 0xFF, static_cast<size_t>(sink.width) * kBandRows);
  }
  const int x = draw->x;
  if (x < 0 || x >= sink.width) return 1;
  const int width = std::min(draw->iWidthUsed, sink.width - x);
  const auto* pixels = reinterpret_cast<const uint8_t*>(draw->pPixels);
  for (int r = 0; r < sink.bandRows; ++r)
    memcpy(sink.band + static_cast<size_t>(r) * sink.width + x, pixels + static_cast<size_t>(r) * draw->iWidth,
           width);
  if (x + draw->iWidthUsed >= sink.width) flushBand(sink);
  return 1;
}

// A streamed page; JPEGDEC also wants its iPos kept in step.
void rangeClose(void*) {}  // the RangeFile belongs to decodeJpeg

int32_t rangeRead(JPEGFILE* f, uint8_t* buffer, const int32_t length) {
  auto* range = static_cast<RangeFile*>(f->fHandle);
  const int32_t got = range->read(buffer, length);
  f->iPos = static_cast<int32_t>(range->pos);
  return got;
}

int32_t rangeSeek(JPEGFILE* f, const int32_t position) {
  auto* range = static_cast<RangeFile*>(f->fHandle);
  const int32_t at = range->seek(position);
  if (at >= 0) f->iPos = at;
  return at;
}

}  // namespace

bool decodeJpeg(const PageBytes& page, const int boxW, const int boxH, const Fit fit, GrayPlane& gray,
                const std::atomic<bool>* cancel, DecodeStats& stats, int& outW, int& outH) {
  auto jpeg = makeUniqueNoThrow<JPEGDEC>();
  if (!jpeg) {
    LOG_ERR("COMIC", "OOM: JPEG decoder");
    return false;
  }
  RangeFile range;
  if (!page.data && !range.open(page)) {
    LOG_ERR("COMIC", "Cannot open %s", page.filePath.c_str());
    return false;
  }
  const int opened =
      page.data ? jpeg->openRAM(page.data.get(), static_cast<int>(page.size), jpegDraw)
                : jpeg->open(&range, static_cast<int>(page.size), rangeClose, rangeRead, rangeSeek, jpegDraw);
  if (opened != 1) {
    LOG_ERR("COMIC", "JPEG open failed (%d)", jpeg->getLastError());
    return false;
  }
  const ScopedCleanup closeDecoder{[&jpeg]() { jpeg->close(); }};
  const int srcW = jpeg->getWidth(), srcH = jpeg->getHeight();
  stats.sourceWidth = static_cast<uint16_t>(std::min(srcW, 65535));
  stats.sourceHeight = static_cast<uint16_t>(std::min(srcH, 65535));
  if (srcW <= 0 || srcH <= 0 || srcW > kMaxSide || srcH > kMaxSide ||
      static_cast<int64_t>(srcW) * srcH > kMaxJpegPixels) {
    LOG_ERR("COMIC", "JPEG %dx%d out of range", srcW, srcH);
    return false;
  }
  const Placement target = place(srcW, srcH, boxW, boxH, fit);
  // The coarsest DCT scale that still leaves at least the output size (so the
  // resampler only ever shrinks, or holds); progressive files decode at 1/8
  // (JPEGDEC reads only their DC pass).
  stats.progressive = jpeg->getJPEGType() == JPEG_MODE_PROGRESSIVE;
  int denom = 1, option = 0;
  if (stats.progressive) {
    denom = 8;
    option = JPEG_SCALE_EIGHTH;
  } else {
    static constexpr int kDenoms[] = {8, 4, 2};
    static constexpr int kOptions[] = {JPEG_SCALE_EIGHTH, JPEG_SCALE_QUARTER, JPEG_SCALE_HALF};
    for (size_t i = 0; i < 3; ++i) {
      if (target.visW / kDenoms[i] >= target.dstW && target.visH / kDenoms[i] >= target.dstH) {
        denom = kDenoms[i];
        option = kOptions[i];
        break;
      }
    }
  }
  const int scaledW = (srcW + denom - 1) / denom;
  const int scaledH = (srcH + denom - 1) / denom;
  const int cropX = target.cropX / denom, cropY = target.cropY / denom;
  const int visW = std::max(1, std::min(target.visW / denom, scaledW - cropX));
  const int visH = std::max(1, std::min(target.visH / denom, scaledH - cropY));

  Resampler resampler;
  auto band = HalMemory::allocatePsram(static_cast<size_t>(scaledW) * kBandRows);
  if (!band || !resampler.begin(scaledW, cropX, cropY, visW, visH, target.dstW, target.dstH, &gray)) {
    LOG_ERR("COMIC", "OOM: JPEG band (%d px wide)", scaledW);
    return false;
  }
  JpegSink sink{cancel, &resampler, band.get(), scaledW, scaledH, -1, 0, bobo::time::millis()};
  jpeg->setPixelType(EIGHT_BIT_GRAYSCALE);
  jpeg->setUserPointer(&sink);
  if (jpeg->decode(0, 0, option) != 1) {
    LOG_ERR("COMIC", "JPEG decode failed (%d)", jpeg->getLastError());
    return false;
  }
  flushBand(sink);
  outW = target.dstW;
  outH = target.dstH;
  return resampler.finish();
}

}  // namespace comic::detail
