#pragma once

#include "services/PlaybackService.h"

// Firmware only. Not an app ABI, URL opener, route selector, or second audio driver.
namespace media::radio {
using bobo::svc::MediaRef;
using bobo::svc::PlaybackMedia;
using bobo::svc::Result;
enum class Codec { Mp3, Adts };

// Implement on the system side only. Bind a never-reused run to a live owner, exact stream grant
// (including codec/URL), separate trusted host policy and exclusive output lease. Permit is also
// checked after blocking DNS/TLS, before GET. Revocation and enqueue must be serialized at the
// sink: a stale run must NEVER enqueue into, flush or release a replacement run's output.
class SystemOutput {
 public:
  virtual Result permit(uint32_t run, MediaRef ref) = 0;
  // Final admission immediately before GET; a system adapter can recheck the full account scope here.
  virtual Result permitRequest(uint32_t run, MediaRef ref) { return permit(run, ref); }
  // Synchronous copy, mono signed 16-bit at the source rate. Engine owns resampling/actual route.
  // Ok + short/zero write = backpressure. Must not retain the pointer or block on hardware.
  virtual Result pcm(uint32_t run, unsigned hz, const int16_t* data, size_t frames, size_t& accepted) = 0;
  // Optional whole ADTS-frame consumer, NOT a claim of an installed AAC decoder. Busy = retry
  // same frame, Ok = copied the whole frame. Reset any decoder state on a new connection epoch.
  virtual bool acceptsAdts() const { return false; }
  // A foreground-controlled live grant can require a fresh click instead of a new connection epoch.
  virtual bool allowReconnect() const { return true; }
  virtual Result adts(uint32_t, unsigned /* epoch */, const uint8_t*, size_t) { return Result::Unsupported; }

 protected:
  ~SystemOutput() = default;
};

// One instance on the system's radio worker; serialize start/pump/stop/destruction there. Use a
// >=32 KiB PSRAM task stack for minimp3. Never run DNS/handshake on the UI or under the output
// lock. To preempt: invalidate the lease and silence on the engine executor immediately; post
// stop(run) and wait for worker acknowledgement BEFORE freeing SystemOutput. No automatic resume.
class Stream {
 public:
  Stream() = default;
  ~Stream();
  Stream(const Stream&) = delete;
  Stream& operator=(const Stream&) = delete;
  // Explicit play only. Copies validated inputs; no connection before pump. Ok is NOT Playing.
  Result start(uint32_t run, const PlaybackMedia& grant, Codec codec, SystemOutput& output);
  // One network read and bounded decoder work. Call regularly (e.g. every 2-5 ms). Ok includes
  // buffering, short writes and bounded backoff. A terminal failure closes this worker run;
  // notify the engine with its ticket to unbind/flush only the matching output. A stale call is inert.
  Result pump(uint32_t run);
  void stop(uint32_t run);

 private:
  struct Run;
  Run* active_ = nullptr;
};
}  // namespace media::radio
