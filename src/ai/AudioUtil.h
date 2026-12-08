#pragma once

#include <cstddef>
#include <cstdint>

namespace voice {

// Streaming linear-interpolation resampler for 16-bit mono speech. Downsampling
// first runs a [1 2 1]/4 low-pass, enough to keep 24 kHz -> 16 kHz speech from
// aliasing audibly. State carries across calls, so chunk sizes are arbitrary.
class Resampler {
 public:
  Resampler(uint32_t inRate, uint32_t outRate);
  void reset();
  // Output samples for `n` inputs is at most n * outRate / inRate + 2.
  size_t process(const int16_t* in, size_t n, int16_t* out, size_t capacity);

 private:
  uint32_t step_;     // input samples per output sample, 16.16 fixed point
  uint32_t pos_ = 0;  // next output position, relative to prev_
  int16_t prev_ = 0;  // last (filtered) input sample of the previous call
  int16_t hist_[2] = {};
  bool lowPass_;
};

// Standard base64 (RFC 4648). Return the number of bytes written, 0 on overflow.
size_t base64Encode(const uint8_t* in, size_t n, char* out, size_t capacity);
size_t base64Decode(const char* in, size_t n, uint8_t* out, size_t capacity);

}  // namespace voice
