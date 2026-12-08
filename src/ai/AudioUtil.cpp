#include "AudioUtil.h"

#include <mbedtls/base64.h>

namespace voice {

Resampler::Resampler(uint32_t inRate, uint32_t outRate)
    : step_(static_cast<uint32_t>((uint64_t(inRate) << 16) / outRate)), lowPass_(outRate < inRate) {}

void Resampler::reset() {
  pos_ = 0;
  prev_ = 0;
  hist_[0] = hist_[1] = 0;
}

size_t Resampler::process(const int16_t* in, size_t n, int16_t* out, size_t capacity) {
  size_t produced = 0;
  // x[0] = prev_, x[k] = filtered in[k - 1]; pos_ is a 16.16 index into x.
  int16_t x0 = prev_;
  size_t k = 0;  // samples of `in` consumed into x
  int16_t xk = prev_;
  auto sample = [&](size_t i) -> int16_t {
    const int16_t raw = in[i];
    if (!lowPass_) return raw;
    const int16_t y = static_cast<int16_t>((int32_t(hist_[0]) + 2 * int32_t(hist_[1]) + raw) / 4);
    hist_[0] = hist_[1];
    hist_[1] = raw;
    return y;
  };
  while (produced < capacity) {
    const size_t idx = pos_ >> 16;
    if (idx >= n) break;  // need x[idx + 1] = in[idx]
    while (k <= idx) {    // advance x0/xk so that x0 = x[idx], xk = x[idx + 1]
      x0 = xk;
      xk = sample(k++);
    }
    const int32_t frac = static_cast<int32_t>(pos_ & 0xffff);
    out[produced++] = static_cast<int16_t>(x0 + ((int64_t(xk - x0) * frac) >> 16));
    pos_ += step_;
  }
  while (k < n) {  // filter any inputs not yet consumed so history stays continuous
    x0 = xk;
    xk = sample(k++);
  }
  prev_ = n ? xk : prev_;
  const uint32_t consumed = static_cast<uint32_t>(n) << 16;
  pos_ = pos_ >= consumed ? pos_ - consumed : 0;
  return produced;
}

size_t base64Encode(const uint8_t* in, size_t n, char* out, size_t capacity) {
  size_t written = 0;
  if (mbedtls_base64_encode(reinterpret_cast<unsigned char*>(out), capacity, &written, in, n) != 0) return 0;
  return written;
}

size_t base64Decode(const char* in, size_t n, uint8_t* out, size_t capacity) {
  size_t written = 0;
  if (mbedtls_base64_decode(out, capacity, &written, reinterpret_cast<const unsigned char*>(in), n) != 0) {
    return 0;
  }
  return written;
}

}  // namespace voice
