#include "RadioPcmPipe.h"

#include <algorithm>
#include <cstring>

#include "RadioWire.h"

namespace media::radio {
namespace {
constexpr size_t frames = 2048;  // 4 KiB PSRAM only while bound, decouples the two workers
}
PcmPipe::~PcmPipe() { detail::deallocate(data_); }
Result PcmPipe::bind(uint32_t run, MediaRef ref) {
  std::lock_guard lock(gate_);
  if (live_) return Result::Busy;
  if (!run || !ref || run <= newest_) return Result::Denied;
  data_ = static_cast<int16_t*>(detail::allocate(frames * sizeof(*data_)));
  if (!data_) return Result::NoSpace;
  newest_ = live_ = run;
  ref_ = ref;
  return Result::Ok;
}
void PcmPipe::unbind(uint32_t run) {
  std::lock_guard lock(gate_);
  if (!live_ || live_ != run) return;
  live_ = ref_ = hz_ = 0;
  head_ = used_ = 0;
  detail::deallocate(data_);
  data_ = nullptr;
}
Result PcmPipe::permit(uint32_t run, MediaRef ref) {
  std::lock_guard lock(gate_);
  return live_ && live_ == run && ref == ref_ ? Result::Ok : Result::Denied;
}
Result PcmPipe::pcm(uint32_t run, unsigned hz, const int16_t* src, size_t n, size_t& accepted) {
  std::lock_guard lock(gate_);
  accepted = 0;
  if (!live_ || live_ != run) return Result::Denied;
  if (!src || hz < 8000 || hz > 48000) return Result::Invalid;
  if (used_ && hz_ != hz) return Result::Ok;  // drain previous sample rate before switching
  hz_ = hz;
  const size_t at = (head_ + used_) % frames;
  accepted = std::min(n, frames - used_);
  const size_t first = std::min(accepted, frames - at);
  memcpy(data_ + at, src, first * sizeof(*src));
  memcpy(data_, src + first, (accepted - first) * sizeof(*src));
  used_ += accepted;
  return Result::Ok;
}
Result PcmPipe::pull(uint32_t run, int16_t* dst, size_t capacity, size_t& n, unsigned& hz) {
  std::lock_guard lock(gate_);
  n = hz = 0;
  if (!live_ || live_ != run) return Result::Denied;
  if (!dst || !capacity) return Result::Invalid;
  n = std::min(capacity, used_);
  hz = hz_;
  const size_t first = std::min(n, frames - head_);
  memcpy(dst, data_ + head_, first * sizeof(*dst));
  memcpy(dst + first, data_, (n - first) * sizeof(*dst));
  head_ = (head_ + n) % frames;
  used_ -= n;
  return Result::Ok;
}
}  // namespace media::radio
