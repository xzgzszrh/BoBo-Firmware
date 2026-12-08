#pragma once

#include <cstddef>
#include <cstdint>

struct OpusEncoder;
struct OpusDecoder;

namespace voice {

// Mono libopus encoder (lib/opus, fixed point). State lives in PSRAM; the
// codec's scratch memory is a PSRAM pseudo-stack, so only one task may run
// Opus at a time (the assistant task or the capsule recorder, never both).
class OpusEnc {
 public:
  ~OpusEnc() { end(); }
  bool begin(uint32_t sampleRate);
  void end();
  // Encodes one frame (2.5-60 ms of samples); returns packet bytes, <0 on error.
  int encode(const int16_t* pcm, size_t samples, uint8_t* out, size_t cap);
  // Target bitrate in bits per second (OPUS_SET_BITRATE); after begin().
  bool setBitrate(int bitsPerSecond);

 private:
  OpusEncoder* st_ = nullptr;
  bool scratch_ = false;  // holds the BoBoLite pseudo-stack (OpusCodec.cpp)
};

class OpusDec {
 public:
  ~OpusDec() { end(); }
  bool begin(uint32_t sampleRate);
  void end();
  // Returns decoded samples, <0 on error.
  int decode(const uint8_t* packet, size_t len, int16_t* out, size_t maxSamples);

 private:
  OpusDecoder* st_ = nullptr;
  bool scratch_ = false;  // holds the BoBoLite pseudo-stack (OpusCodec.cpp)
};

}  // namespace voice
