#pragma once

#include <cstddef>
#include <cstdint>

namespace voice {

// Acoustic echo cancellation (esp-sr AEC) of the mic against the audio the
// speaker plays. All of its memory is in PSRAM.
//
// The mic and the reference must be fed sample-aligned, with the reference
// leading the echo by less than the filter span; the I2S clock is shared, so
// a fixed offset holds for a whole session. process() collects the AEC's own
// chunk size before it runs and so lags up to one chunk (16 ms).
class EchoCanceller {
 public:
  ~EchoCanceller() { end(); }

  // mode: esp-sr aec_mode_t.
  bool begin(uint32_t sampleRate, int mode);
  void end();
  bool active() const { return handle_ != nullptr; }
  // Samples per AEC run; `out` in process() needs n + chunk() samples.
  size_t chunk() const { return chunk_; }

  // Cleans n mic samples against n reference samples; returns how many
  // cleaned samples went to `out` (0 or more whole chunks).
  size_t process(const int16_t* mic, const int16_t* ref, size_t n, int16_t* out);

 private:
  void measure(const int16_t* mic, const int16_t* ref, const int16_t* out);

  void* handle_ = nullptr;
  size_t chunk_ = 0;
  size_t fill_ = 0;
  int16_t* mic_ = nullptr;
  int16_t* ref_ = nullptr;
  int16_t* out_ = nullptr;

  // Echo statistics for tuning, logged every few seconds of playback: the
  // echo before and after cancellation, and the mic-to-reference lag with
  // the best envelope correlation (the reference must lead, i.e. lag > 0).
  static constexpr size_t kEnvBlocks = 256;  // 4 ms blocks: ~1 s of envelope
  uint16_t* micEnv_ = nullptr;
  uint16_t* refEnv_ = nullptr;
  size_t envPos_ = 0;
  uint64_t inSum_ = 0;
  uint64_t outSum_ = 0;
  uint64_t refSum_ = 0;
  uint32_t loudSamples_ = 0;
};

}  // namespace voice
