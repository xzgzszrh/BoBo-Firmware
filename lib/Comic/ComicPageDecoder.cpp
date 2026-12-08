#include "ComicPageDecoder.h"

#include <Bitmap.h>
#include <BitmapHelpers.h>
#include <Memory.h>

#include "ComicDecodeDetail.h"
#include <bobo/time.h>
namespace comic {
namespace {

// The page's first image read for a cover, at most (larger ones stream).
constexpr size_t kMaxCoverSourceBytes = 4u * 1024 * 1024;

// Stretches the page between its darkest and lightest 0.5%: grey scan paper
// turns white and faded ink black. Bounded, so a light sketch is not forced
// to full black and a dark page is not blown out.
//
// A cover (cover = true) is never stretched at its dark end: only paper is
// whitened. Atkinson already turns an even tone under ~40 solid black (it
// diffuses 6/8 of the error), so any dark stretch on top of it crushes a dark
// frame, scanned margin or night-sky band to solid black (the S6 covers came
// out ~95% black; test/comic_cover holds a 50-grey frame to its texture).
bool buildLevels(const GrayPlane& gray, const int width, const int height, uint8_t lut[256], const bool cover) {
  auto counts = makeUniqueNoThrow<uint32_t[]>(256);
  if (!counts) return false;
  uint32_t* histogram = counts.get();
  const size_t count = static_cast<size_t>(width) * height;
  for (int y = 0; y < height; ++y) {
    const uint8_t* row = gray.row(y);
    for (int x = 0; x < width; ++x) ++histogram[row[x]];
  }
  const uint32_t clip = static_cast<uint32_t>(count / 200);
  int lo = 0;
  for (uint32_t seen = histogram[0]; lo < 255 && seen <= clip; seen += histogram[++lo]) {
  }
  int hi = 255;
  for (uint32_t seen = histogram[255]; hi > 0 && seen <= clip; seen += histogram[--hi]) {
  }
  lo = cover ? 0 : std::min(lo, 64);
  hi = std::max(hi, 192);
  for (int v = 0; v < 256; ++v) lut[v] = static_cast<uint8_t>(std::clamp((v - lo) * 255 / (hi - lo), 0, 255));
  return true;
}

// Error diffusion (Atkinson, the cover converters' ditherers): four levels for
// the gray waveform, or black and white.
bool dither(const GrayPlane& gray, const int width, const int height, const Tone tone, uint8_t* pixels,
            const bool cover) {
  uint8_t lut[256];
  if (!buildLevels(gray, width, height, lut, cover)) return false;
  const size_t rowBytes = (width + 3u) / 4u;
  if (tone == Tone::Mono) {
    Atkinson1BitDitherer ditherer(width);
    if (!ditherer.isValid()) return false;
    for (int y = 0; y < height; ++y) {
      const uint8_t* src = gray.row(y);
      uint8_t* dst = pixels + y * rowBytes;
      memset(dst, 0, rowBytes);
      for (int x = 0; x < width; ++x)
        if (ditherer.processPixel(lut[src[x]], x)) dst[x >> 2] |= 3u << (6 - ((x & 3) << 1));
      ditherer.nextRow();
    }
    return true;
  }
  AtkinsonDitherer ditherer(width, /*originalThresholds=*/true);
  if (!ditherer.isValid()) return false;
  for (int y = 0; y < height; ++y) {
    const uint8_t* src = gray.row(y);
    uint8_t* dst = pixels + y * rowBytes;
    memset(dst, 0, rowBytes);
    for (int x = 0; x < width; ++x) dst[x >> 2] |= ditherer.processPixel(lut[src[x]], x) << (6 - ((x & 3) << 1));
    ditherer.nextRow();
  }
  return true;
}

}  // namespace

int GrayPlane::testMinParts = 1;

bool GrayPlane::allocate(const size_t bytes, const int maxRow) {
  reset();
  for (int n = std::max(1, testMinParts); n <= kParts; n *= 2) {
    const size_t each = n == 1 ? bytes : (bytes + n - 1) / n + static_cast<size_t>(maxRow);
    int got = 0;
    for (; got < n; ++got) {
      part_[got] = HalMemory::allocatePsram(each);
      if (!part_[got]) break;
      partBytes_[got] = each;
    }
    if (got == n) {
      parts_ = n;
      bytes_ = bytes;
      return true;
    }
    reset();
  }
  return false;
}

void GrayPlane::reset() {
  for (int i = 0; i < kParts; ++i) {
    part_[i].reset();
    partBytes_[i] = 0;
  }
  parts_ = 0;
  width_ = 0;
  bytes_ = 0;
}

bool GrayPlane::layout(const int width, const int height) {
  if (parts_ == 0 || width <= 0 || height <= 0) return false;
  width_ = width;
  first_[0] = 0;
  for (int i = 0; i < parts_; ++i)
    first_[i + 1] = first_[i] + static_cast<int>(partBytes_[i] / static_cast<size_t>(width));
  return first_[parts_] >= height;
}

bool PageDecoder::begin(const int maxWidth, const int maxHeight) {
  const size_t bytes = static_cast<size_t>(maxWidth) * maxHeight;
  if (gray_.ok() && gray_.bytes() >= bytes) return true;
  if (!gray_.allocate(bytes, std::max(maxWidth, maxHeight))) {
    LOG_ERR("COMIC", "OOM: work page (%u bytes, also in %d bands)", static_cast<unsigned>(bytes), GrayPlane::kParts);
    return false;
  }
  if (gray_.parts() > 1)
    LOG_INF("COMIC", "work page %u bytes in %d bands (no single block)", static_cast<unsigned>(bytes), gray_.parts());
  return true;
}

void PageDecoder::end() { gray_.reset(); }

bool PageDecoder::decode(const PageBytes& page, const int boxWidth, const int boxHeight, const Fit fit,
                         const Tone tone, uint8_t* pixels, const size_t pixelBytes, PageRaster& out,
                         DecodeStats* stats) {
  out = PageRaster{};
  if (!gray_.ok() || (!page.data && page.filePath.empty()) || boxWidth <= 0 || boxHeight <= 0 ||
      static_cast<size_t>(boxWidth) * boxHeight > gray_.bytes() ||
      PageRaster::bytesFor(boxWidth, boxHeight) > pixelBytes) {
    LOG_ERR("COMIC", "Bad decode request %dx%d", boxWidth, boxHeight);
    return false;
  }
  DecodeStats ownStats;
  DecodeStats& s = stats ? *stats : ownStats;
  s = DecodeStats{};
  const uint32_t t0 = bobo::time::millis();
  int width = 0, height = 0;
  bool ok = false;
  if (page.type == ImageType::Jpeg)
    ok = detail::decodeJpeg(page, boxWidth, boxHeight, fit, gray_, cancel_, s, width, height);
  else if (page.type == ImageType::Png)
    ok = detail::decodePng(page, boxWidth, boxHeight, fit, gray_, cancel_, s, width, height);
  const uint32_t t1 = bobo::time::millis();
  s.decodeMs = t1 - t0;
  if (!ok) return false;
  if (!dither(gray_, width, height, tone, pixels, coverLevels_)) {
    LOG_ERR("COMIC", "OOM: ditherer");
    return false;
  }
  s.ditherMs = bobo::time::millis() - t1;
  out.pixels = pixels;
  out.width = static_cast<uint16_t>(width);
  out.height = static_cast<uint16_t>(height);
  out.tone = tone;
  return true;
}

namespace {
bool renderThumb(PageBytes& bytes, const std::string& destPath, int width, int height, const std::atomic<bool>* cancel) {
  if (width <= 0 || height <= 0 || width > 512 || height > 512 || (cancel && cancel->load())) return false;
  PageDecoder decoder;
  decoder.setCancel(cancel);
  decoder.setCoverLevels(true);
  const size_t pixelBytes = PageRaster::bytesFor(width, height);
  auto pixels = HalMemory::allocatePsram(pixelBytes);
  PageRaster raster;
  if (!pixels || !decoder.begin(width, height) ||
      !decoder.decode(bytes, width, height, Fit::Cover, Tone::Mono, pixels.get(), pixelBytes, raster)) {
    LOG_ERR("COMIC", "Cover decode failed: %s", destPath.c_str());
    return false;
  }
  bytes = PageBytes{};
  decoder.end();

  const std::string staging = destPath + ".tmp";
  {
    bobo::storage::File out;
    if (!bobo::storage::openFileForWrite("COMIC", staging, out)) return false;
    BmpHeader header;
    createBmpHeader(&header, raster.width, raster.height, BmpRowOrder::TopDown);
    const size_t bmpRow = (raster.width + 31u) / 32u * 4u;
    auto row = makeUniqueNoThrow<uint8_t[]>(bmpRow);
    bool ok = row && out.write(&header, sizeof(header)) == sizeof(header);
    for (int y = 0; ok && y < raster.height; ++y) {
      memset(row.get(), 0, bmpRow);
      const uint8_t* src = raster.pixels + y * raster.bytesPerRow();
      for (int x = 0; x < raster.width; ++x)
        if (((src[x >> 2] >> (6 - ((x & 3) << 1))) & 3) == 3) row[x >> 3] |= 0x80 >> (x & 7);
      ok = out.write(row.get(), bmpRow) == bmpRow;
    }
    if (!ok || !out.close()) {
      out.close();
      bobo::storage::remove(staging.c_str());
      LOG_ERR("COMIC", "Cannot write cover %s", destPath.c_str());
      return false;
    }
  }
  if ((cancel && cancel->load()) || !bobo::storage::replaceFile(staging.c_str(), destPath.c_str())) {
    bobo::storage::remove(staging.c_str());
    return false;
  }
  return true;
}

}  // namespace

bool writeCoverThumb(const ComicBook& book, const std::string& dest, int w, int h, const std::atomic<bool>* cancel) {
  PageBytes bytes;
  return book.readPage(0, bytes, kMaxCoverSourceBytes, /*preferStream=*/true) && renderThumb(bytes, dest, w, h, cancel);
}

bool writeImageThumb(const std::string& source, const std::string& dest, int w, int h, const std::atomic<bool>* cancel) {
  PageBytes bytes;
  bobo::storage::File file;
  uint8_t head[8];
  if (!bobo::storage::openFileForRead("COVER", source, file) || file.fileSize64() > 32u * 1024 * 1024 ||
      file.read(head, sizeof(head)) != sizeof(head)) return false;
  bytes.type = sniff(head, sizeof(head));
  bytes.filePath = source;
  bytes.size = file.fileSize();
  file.close();
  return bytes.type != ImageType::Unknown && renderThumb(bytes, dest, w, h, cancel);
}

}  // namespace comic
