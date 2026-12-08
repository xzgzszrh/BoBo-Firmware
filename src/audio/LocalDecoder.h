#pragma once

#include <cstddef>
#include <string_view>

#include "../../app-sdk/apps/music/src/third_party/minimp3/minimp3.h"
#include "services/ServiceTypes.h"

namespace bobo::audio::playback {
using svc::Result;

enum class Format { Unsupported, Wave, Mp3 };
Format formatOf(std::string_view path);
struct Reader {
  virtual bool readAt(uint64_t offset, void* dst, size_t size) = 0;  // exact or fail
  virtual ~Reader() = default;
};
// MP3 VBR byte/sample coordinates from the actual decode, never guessed from file size or bitrate.
struct Anchor {
  uint64_t byte = 0, frame = 0;
};

// Single use per open; allocate the object AND the calling MP3 task stack in PSRAM.
class LocalDecoder {
 public:
  Result open(Reader& input, uint64_t size, Format fmt, uint32_t ms, Anchor hint = {});
  Result read(int16_t* mono, size_t capacity, size_t& frames);  // Ok + zero = clean EOF
  uint32_t rate() const { return rate_; }
  uint32_t durationMs() const { return duration_; }
  Anchor anchorAt(uint32_t audibleMs) const;

 private:
  Result waveOpen(uint32_t ms);
  Result mp3Open(uint32_t ms, Anchor hint);
  Result mp3Block();
  Reader* file_ = nullptr;
  Format fmt_ = Format::Unsupported;
  uint64_t pos_ = 0, end_ = 0, nextFrame_ = 0;
  uint32_t rate_ = 0, duration_ = 0;
  unsigned channels_ = 0, width_ = 0;
  uint8_t bytes_[8192];
  size_t used_ = 0, at_ = 0;
  mp3dec_t mp3_{};
  int16_t pcm_[MINIMP3_MAX_SAMPLES_PER_FRAME];
  size_t pcmAt_ = 0, pcmCount_ = 0;
  Anchor history_[16]{};  // one entry per ~0.25 s; exceeds sink + DMA + reservoir lead
  unsigned slot_ = 0;
  uint64_t nextAnchor_ = 0;
};
}  // namespace bobo::audio::playback
