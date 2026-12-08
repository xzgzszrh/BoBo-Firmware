#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

#include "VoiceAudio.h"

namespace voice {

// Local barge-in detection for boards without echo cancellation.
//
// Measured on the Metalio E-Ink 4 at volume 70: while the reply plays the mic
// hears the speaker about 3x louder than the played signal itself (mean
// |sample| ~6000-8700 out, ~18000-25000 in, close to clipping), and drops
// back to its noise floor (~160) between sentences. So a voice can't be told
// from the echo during loud playback, but it stands out clearly in the
// pauses. The detector models the expected echo as (speaker level x learned
// coupling), using the loudest speaker level of the last few frames to cover
// the playback latency, and fires once the mic stays well above that model
// for a moment: in practice, when the user talks into a pause.
class BargeInDetector {
 public:
  void reset() {
    noiseFloor_ = 0;
    couplingX16_ = 0;
    aboveMs_ = 0;
    seenMs_ = 0;
    loudMs_ = 0;
    for (auto& s : speakerHistory_) s = 0;
    last_ = expected_ = 0;
  }

  // Feeds one mic chunk captured while the reply plays, with the speaker's
  // current output level; true when the user is talking over the reply.
  bool feed(const int16_t* pcm, size_t n, uint32_t speakerLevel) {
    if (n == 0) return false;
    uint64_t sum = 0;
    for (size_t i = 0; i < n; ++i) sum += static_cast<uint32_t>(std::abs(static_cast<int>(pcm[i])));
    const uint32_t level = static_cast<uint32_t>(sum / n);  // mean |sample|
    const uint32_t ms = static_cast<uint32_t>(n * 1000 / VoiceAudio::kSampleRate);
    last_ = level;
    seenMs_ += ms;

    // The echo lags the speaker: compare against its loudest recent level.
    for (size_t i = kHistory - 1; i > 0; --i) speakerHistory_[i] = speakerHistory_[i - 1];
    speakerHistory_[0] = speakerLevel;
    uint32_t speaker = 0;
    for (const auto s : speakerHistory_) speaker = std::max(speaker, s);

    const bool quiet = speaker < kQuietSpeaker;
    expected_ = quiet ? noiseFloor_ : std::max(noiseFloor_, speaker * couplingX16_ / 16);
    if (!quiet) loudMs_ += ms;
    // Until the coupling has been seen over some loud audio, loud frames only teach.
    const bool learning = seenMs_ <= kWarmupMs || (!quiet && loudMs_ <= kLearnLoudMs);
    const uint32_t threshold = std::max(kMinLevel, expected_ * (quiet ? kQuietRatio : kLoudRatio));

    if (!learning && level > threshold && level < kClipLevel) {
      aboveMs_ += ms;
      return aboveMs_ >= kHoldMs;
    }
    aboveMs_ = 0;
    // Not speech: learn the noise floor and the speaker-to-mic coupling.
    if (quiet) {
      noiseFloor_ = noiseFloor_ ? (noiseFloor_ * 7 + level) / 8 : level;
    } else if (speaker >= kLearnSpeaker) {
      const uint32_t c = level * 16 / speaker;
      couplingX16_ = couplingX16_ ? std::max(c, (couplingX16_ * 7 + c) / 8) : c;  // biased high: no false fires
    }
    return false;
  }

  uint32_t last() const { return last_; }
  uint32_t expected() const { return expected_; }

 private:
  static constexpr size_t kHistory = 4;           // frames of speaker history (~160-240 ms)
  static constexpr uint32_t kQuietSpeaker = 300;  // below this the speaker is in a pause
  static constexpr uint32_t kLearnSpeaker = 1500;
  static constexpr uint32_t kMinLevel = 900;      // quieter is never speech at the mic
  static constexpr uint32_t kQuietRatio = 4;      // ~12 dB over the noise floor in pauses
  static constexpr uint32_t kLoudRatio = 2;       // ~6 dB over the modelled echo
  static constexpr uint32_t kClipLevel = 24000;   // saturated mic: can't tell
  static constexpr uint32_t kHoldMs = 240;        // sustained, so clicks and taps don't count
  static constexpr uint32_t kWarmupMs = 300;
  static constexpr uint32_t kLearnLoudMs = 400;

  uint32_t noiseFloor_ = 0;
  uint32_t couplingX16_ = 0;
  uint32_t aboveMs_ = 0;
  uint32_t seenMs_ = 0;
  uint32_t loudMs_ = 0;
  uint32_t speakerHistory_[kHistory] = {};
  uint32_t last_ = 0;
  uint32_t expected_ = 0;
};

}  // namespace voice
