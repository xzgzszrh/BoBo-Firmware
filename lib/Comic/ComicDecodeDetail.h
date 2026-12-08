#pragma once

// Internal to lib/Comic: the pieces the JPEG and PNG decoders share. JPEGDEC
// and PNGdec (with zlib's macros) live in separate translation units
// (ComicDecodeJpeg.cpp, ComicDecodePng.cpp), as the EPUB converters do.

#include <Arduino.h>
#include <HalMemory.h>
#include <bobo/storage.h>
#include <Logging.h>
#include <bobo/os.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>

#include "ComicPageDecoder.h"
#include <bobo/time.h>
namespace comic::detail {

constexpr int kMaxSide = 16384;

// Long decodes give the idle task a tick now and then (task watchdog).
inline void maybeYield(uint32_t& last) {
  const uint32_t now = bobo::time::millis();
  if (now - last < 100) return;
  bobo::os::sleep_ticks(1);
  last = bobo::time::millis();
}

// Area ("pixel mixing") resampler, separable: an output pixel is the
// coverage-weighted mean of the source pixels under it. Downscaling that is a
// box filter (no dropped rows of screentone or thin lines); upscaling, nearest
// with blended edges. Weights in 1/256 pixel. Source rows arrive top to bottom
// (JPEG bands, PNG scanlines); rows outside the crop window are skipped.
class Resampler {
 public:
  bool begin(const int srcWidth, const int cropX, const int cropY, const int visibleWidth, const int visibleHeight,
             const int dstWidth, const int dstHeight, GrayPlane* out) {
    cropX_ = cropX;
    cropY_ = cropY;
    visW_ = visibleWidth;
    visH_ = visibleHeight;
    dstW_ = dstWidth;
    dstH_ = dstHeight;
    out_ = out;
    // Every output pixel must cover some source (weights are 1/256 pixel).
    if (srcWidth <= 0 || dstW_ <= 0 || dstH_ <= 0 || static_cast<int64_t>(visW_) * 256 < dstW_ ||
        static_cast<int64_t>(visH_) * 256 < dstH_ || cropX_ + visW_ > srcWidth)
      return false;
    if (!out_ || !out_->layout(dstW_, dstH_)) return false;
    const size_t bytes = sizeof(Tap) * dstW_ + sizeof(uint32_t) * dstW_ + dstW_;
    mem_ = HalMemory::allocatePsram(bytes);
    if (!mem_) return false;
    taps_ = reinterpret_cast<Tap*>(mem_.get());
    acc_ = reinterpret_cast<uint32_t*>(mem_.get() + sizeof(Tap) * dstW_);
    row_ = mem_.get() + (sizeof(Tap) + sizeof(uint32_t)) * dstW_;
    memset(acc_, 0, sizeof(uint32_t) * dstW_);
    for (int dx = 0; dx < dstW_; ++dx) {
      const uint32_t a = static_cast<uint32_t>(static_cast<int64_t>(dx) * visW_ * 256 / dstW_);
      const uint32_t b = static_cast<uint32_t>(static_cast<int64_t>(dx + 1) * visW_ * 256 / dstW_);
      Tap& tap = taps_[dx];
      tap.first = static_cast<uint16_t>(a >> 8);
      tap.last = static_cast<uint16_t>((b - 1) >> 8);
      tap.total = b - a;
      if (tap.first == tap.last) {
        tap.wFirst = static_cast<uint16_t>(b - a);
        tap.wLast = 0;
      } else {
        tap.wFirst = static_cast<uint16_t>(((tap.first + 1u) << 8) - a);
        tap.wLast = static_cast<uint16_t>(b - (static_cast<uint32_t>(tap.last) << 8));
      }
    }
    return true;
  }

  // The next source row (the full source width).
  void push(const uint8_t* src) {
    const int r = srcRow_++;
    if (r < cropY_ || r >= cropY_ + visH_ || dy_ >= dstH_) return;
    src += cropX_;
    for (int dx = 0; dx < dstW_; ++dx) {
      const Tap& tap = taps_[dx];
      uint32_t sum = src[tap.first] * static_cast<uint32_t>(tap.wFirst);
      if (tap.last != tap.first) {
        for (int i = tap.first + 1; i < tap.last; ++i) sum += static_cast<uint32_t>(src[i]) << 8;
        sum += src[tap.last] * static_cast<uint32_t>(tap.wLast);
      }
      row_[dx] = static_cast<uint8_t>((sum + tap.total / 2) / tap.total);
    }
    int64_t pos = static_cast<int64_t>(r - cropY_) * 256;
    const int64_t end = pos + 256;
    while (pos < end && dy_ < dstH_) {
      const int64_t rowEnd = static_cast<int64_t>(dy_ + 1) * visH_ * 256 / dstH_;
      const int64_t segment = std::min(end, rowEnd);
      const uint32_t weight = static_cast<uint32_t>(segment - pos);
      if (weight > 0) {
        for (int dx = 0; dx < dstW_; ++dx) acc_[dx] += row_[dx] * weight;
        accWeight_ += weight;
      }
      pos = segment;
      if (segment == rowEnd) emit();
    }
  }

  // Flushes a partial last row; a short image (truncated file) repeats its last row.
  bool finish() {
    if (dy_ < dstH_ && accWeight_ > 0) emit();
    if (dy_ == 0) return false;
    if (dy_ < dstH_) {
      LOG_ERR("COMIC", "Image ended at row %d of %d", dy_, dstH_);
      for (int y = dy_; y < dstH_; ++y)
        memcpy(out_->row(y), out_->row(dy_ - 1), dstW_);
    }
    return true;
  }

 private:
  struct Tap {
    uint16_t first;
    uint16_t last;
    uint16_t wFirst;
    uint16_t wLast;
    uint32_t total;
  };

  void emit() {
    uint8_t* out = out_->row(dy_);
    const uint32_t half = accWeight_ / 2;
    for (int dx = 0; dx < dstW_; ++dx) out[dx] = static_cast<uint8_t>((acc_[dx] + half) / accWeight_);
    memset(acc_, 0, sizeof(uint32_t) * dstW_);
    accWeight_ = 0;
    ++dy_;
  }

  HalMemory::PsramBuffer mem_;
  Tap* taps_ = nullptr;
  uint32_t* acc_ = nullptr;
  uint8_t* row_ = nullptr;
  GrayPlane* out_ = nullptr;
  int cropX_ = 0, cropY_ = 0, visW_ = 0, visH_ = 0, dstW_ = 0, dstH_ = 0;
  int srcRow_ = 0;
  int dy_ = 0;
  uint32_t accWeight_ = 0;
};

// Output size and crop window for a source in a box.
struct Placement {
  int cropX = 0, cropY = 0, visW = 0, visH = 0, dstW = 0, dstH = 0;
};

inline Placement place(const int srcW, const int srcH, const int boxW, const int boxH, const Fit fit) {
  Placement p;
  p.visW = srcW;
  p.visH = srcH;
  if (fit == Fit::Cover) {
    // Fill the box; trim the source's excess equally from both sides.
    p.dstW = boxW;
    p.dstH = boxH;
    if (static_cast<int64_t>(srcW) * boxH > static_cast<int64_t>(srcH) * boxW) {
      p.visW = std::max(1, static_cast<int>(static_cast<int64_t>(srcH) * boxW / boxH));
      p.cropX = (srcW - p.visW) / 2;
    } else {
      p.visH = std::max(1, static_cast<int>(static_cast<int64_t>(srcW) * boxH / boxW));
      p.cropY = (srcH - p.visH) / 2;
    }
    return p;
  }
  if (static_cast<int64_t>(srcW) * boxH > static_cast<int64_t>(srcH) * boxW) {
    p.dstW = boxW;
    p.dstH = std::max(1, static_cast<int>(static_cast<int64_t>(srcH) * boxW / srcW));
  } else {
    p.dstH = boxH;
    p.dstW = std::max(1, static_cast<int>(static_cast<int64_t>(srcW) * boxH / srcH));
  }
  return p;
}

// An image read from [base, base + size) of a file as the decoder asks for it
// (a page too big to hold in PSRAM).
struct RangeFile {
  bobo::storage::File file;
  uint32_t base = 0;
  uint32_t size = 0;
  uint32_t pos = 0;

  bool open(const PageBytes& page) {
    base = page.fileOffset;
    size = static_cast<uint32_t>(page.size);
    pos = 0;
    return bobo::storage::openFileForRead("COMIC", page.filePath, file) && file.seek(base);
  }
  int32_t read(uint8_t* buffer, const int32_t length) {
    const uint32_t want = std::min<uint32_t>(static_cast<uint32_t>(std::max<int32_t>(length, 0)), size - pos);
    if (want == 0) return 0;
    const int got = file.read(buffer, want);
    if (got <= 0) return 0;
    pos += static_cast<uint32_t>(got);
    return got;
  }
  int32_t seek(const int32_t position) {
    if (position < 0 || static_cast<uint32_t>(position) > size || !file.seek(base + position)) return -1;
    pos = static_cast<uint32_t>(position);
    return position;
  }
};

// Each fits `page` into the box as 8-bit gray rows of outW bytes in `gray`.
bool decodeJpeg(const PageBytes& page, int boxW, int boxH, Fit fit, GrayPlane& gray, const std::atomic<bool>* cancel,
                DecodeStats& stats, int& outW, int& outH);
bool decodePng(const PageBytes& page, int boxW, int boxH, Fit fit, GrayPlane& gray, const std::atomic<bool>* cancel,
               DecodeStats& stats, int& outW, int& outH);

}  // namespace comic::detail
