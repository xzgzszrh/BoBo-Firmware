#pragma once

#include <atomic>

#include "services/PlaybackService.h"

namespace bobo::audio::playback {
using namespace bobo::svc;
// Local grants are capped at INT32_MAX. This sentinel is resolvable only inside the single
// synchronous system play call; knowing either constant is not a grant. Radio is always detached.
constexpr MediaRef stationRef = UINT32_MAX;
constexpr OwnerId stationOwner = UINT32_MAX;
class StationInput {
 public:
  virtual PlaybackMedia media() const = 0;
  virtual const char* title() const = 0;
  virtual bool sameAccount() const = 0;
  virtual Result startWorker(uint32_t ticket) = 0;
  virtual bool reapWorker() = 0;  // executor only: free a parked worker after its RAII teardown
  virtual Result health() const = 0;
  virtual Result pull(int16_t* dst, size_t cap, size_t& n, unsigned& hz) = 0;
  virtual void silence() = 0;  // revoke the pipe before hardware teardown, never wait for DNS
  virtual void retain() = 0;
  virtual void drop() = 0;

 protected:
  ~StationInput() = default;
};
// Only for the trusted radio adapter. No network operations under the system executor gate.
Result reserveStation(uint32_t& ticket, const std::atomic<bool>& cancelled);
Result bufferStation(uint32_t ticket, StationInput& input, const std::atomic<bool>& cancelled);
Result activateStation(uint32_t ticket, StationInput& input, const std::atomic<bool>& cancelled);
void abandonStation(uint32_t ticket);
}  // namespace bobo::audio::playback
