#pragma once

#include <mutex>

#include "RadioStream.h"

namespace media::radio {
// Concrete MP3 handoff for the system mixer. Exactly one serialized engine consumer; never holds
// the mutex over DNS, TLS, decode, hardware calls or callbacks. No second I2S owner. Not for apps.
class PcmPipe final : public SystemOutput {
 public:
  ~PcmPipe();  // only after both executors joined
  // Engine only, AFTER checking live owner/grant/host policy and reserving exclusive output.
  Result bind(uint32_t run, MediaRef ref);
  // Engine only: pull PCM on the executor which owns the route, then resample/queue to the device.
  // Ok + zero = buffering. Not proof of Playing; wait for actual route + successful DMA delivery.
  Result pull(uint32_t run, int16_t* dst, size_t capacity, size_t& n, unsigned& hz);
  // Invalidate FIRST on that same executor, then discard its resampler/DMA queue and release device.
  // Does not wait for socket teardown, and stale operations cannot affect the new run.
  void unbind(uint32_t run);
  Result permit(uint32_t run, MediaRef ref) override;
  Result pcm(uint32_t run, unsigned hz, const int16_t* src, size_t n, size_t& accepted) override;

 private:
  std::mutex gate_;
  uint32_t newest_ = 0, live_ = 0;
  MediaRef ref_ = 0;
  unsigned hz_ = 0;
  int16_t* data_ = nullptr;
  size_t head_ = 0, used_ = 0;
};
}  // namespace media::radio
