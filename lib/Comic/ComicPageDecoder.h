#pragma once

#include <HalMemory.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

#include "ComicBook.h"

// Comic pages for e-ink: decode (the firmware's JPEGDEC and PNGdec), fit to the
// screen with an area resampler, stretch the levels (scans with grey paper or
// washed-out ink), then error-diffuse to the panel's tones. Adapted from the
// EPUB image converters (lib/Epub/Epub/converters) and upstream's JPEG viewer
// (crosspoint #3918): those draw into the framebuffer, this writes a page
// buffer, so a page can be decoded off the render task (prefetch) and drawn
// again for every grayscale plane without decoding twice.
namespace comic {

// Four gray levels shown with the gray waveform after a B/W base, or black and
// white only (one fast refresh).
enum class Tone : uint8_t { Gray, Mono };

// A decoded page: 2 bits a pixel, 4 pixels a byte with the first in the top
// bits, 0 = black ... 3 = white (DirectPixelWriter's levels). Mono pages use 0
// and 3 only. The pixels belong to whoever passed the buffer in.
struct PageRaster {
  uint8_t* pixels = nullptr;
  uint16_t width = 0;
  uint16_t height = 0;
  Tone tone = Tone::Gray;
  size_t bytesPerRow() const { return (width + 3u) / 4u; }
  static size_t bytesFor(int width, int height) {
    return static_cast<size_t>((width + 3) / 4) * static_cast<size_t>(height);
  }
};

struct DecodeStats {
  uint32_t decodeMs = 0;  // decode + resample
  uint32_t ditherMs = 0;  // levels + dither
  uint16_t sourceWidth = 0;
  uint16_t sourceHeight = 0;
  bool progressive = false;
};

enum class Fit : uint8_t { Contain, Cover };

// The decoder's 8-bit work page: rows of the decoded width. One PSRAM block when there is one; else up to kParts row
// bands (2.5.5, SiFli: after some hours a fragmented PSRAM heap rarely holds the 831,744 B of a 684 x 1216 page in one
// piece - v1945 had 2.4 MB free, the largest block 715,744 B - and every comic failed with "OOM: page cache").
class GrayPlane {
 public:
  static constexpr int kParts = 4;
  static int testMinParts;  // test hook (SiFli console bobo_comic bands <n>): start at n bands; 1 = normal
  // `bytes` of rows up to `maxRow` bytes wide: whole, else 2 or 4 bands (each one row larger, so whole rows fit).
  bool allocate(size_t bytes, int maxRow);
  void reset();
  bool ok() const { return parts_ > 0; }
  size_t bytes() const { return bytes_; }
  int parts() const { return parts_; }
  // Lays out rows of `width` bytes over the bands; false when `height` such rows do not fit.
  bool layout(int width, int height);
  uint8_t* row(const int y) const {
    int i = 0;
    while (i + 1 < parts_ && y >= first_[i + 1]) ++i;
    return part_[i].get() + static_cast<size_t>(y - first_[i]) * static_cast<size_t>(width_);
  }

 private:
  HalMemory::PsramBuffer part_[kParts];
  size_t partBytes_[kParts] = {};
  int first_[kParts + 1] = {};
  int parts_ = 0;
  int width_ = 0;
  size_t bytes_ = 0;
};

class PageDecoder {
 public:
  PageDecoder() = default;
  PageDecoder(const PageDecoder&) = delete;
  PageDecoder& operator=(const PageDecoder&) = delete;

  // The 8-bit work page (PSRAM), sized for the largest box decoded.
  bool begin(int maxWidth, int maxHeight);
  void end();
  // A decode stops (and fails) soon after *cancel turns true.
  void setCancel(const std::atomic<bool>* cancel) { cancel_ = cancel; }
  // Cover thumbnails: levels that never clip a large dark area (see buildLevels).
  void setCoverLevels(bool on) { coverLevels_ = on; }

  // Fits `page` into boxWidth x boxHeight (Contain: aspect kept, up or down;
  // Cover: fills the box, centre cropped), then dithers to `tone` into
  // `pixels` (at least PageRaster::bytesFor(boxWidth, boxHeight) bytes).
  bool decode(const PageBytes& page, int boxWidth, int boxHeight, Fit fit, Tone tone, uint8_t* pixels,
              size_t pixelBytes, PageRaster& out, DecodeStats* stats = nullptr);

 private:
  GrayPlane gray_;
  const std::atomic<bool>* cancel_ = nullptr;
  bool coverLevels_ = false;
};

// A 1-bit cover thumbnail (the library's cover format, like EPUB thumbs: the
// first page cropped to fill width x height) of `book`'s first page, written
// to `destPath` through a temporary file.
bool writeCoverThumb(const ComicBook& book, const std::string& destPath, int width, int height,
                     const std::atomic<bool>* cancel = nullptr);
// Same bounded, streaming decoder for an already extracted JPEG/PNG.
bool writeImageThumb(const std::string& source, const std::string& destPath, int width, int height,
                     const std::atomic<bool>* cancel = nullptr);

}  // namespace comic
