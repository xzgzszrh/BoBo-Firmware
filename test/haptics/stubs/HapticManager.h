#pragma once
#include <cstddef>
#include <cstdint>
class HapticManager {
 public:
  struct Step {
    uint32_t durationMs;
    uint8_t intensity;
  };
  static HapticManager& getInstance() {
    static HapticManager m;
    return m;
  }
  bool begin() { return beginOk; }
  struct Diagnostics {
    uint32_t cutoffs = 0, maxCutoffLateUs = 0, lateCallbacks = 0, maxCallbackLateUs = 0;
    uint32_t outputFailures = 0, busyDrops = 0;
    bool offPending = false;
  };
  bool diagnostics(Diagnostics&) { return false; }
  void setEnabled(bool) {}
  void setIntensity(uint8_t gain) { master = gain; }
  bool pulse(uint32_t ms, uint8_t intensity) {
    if (!playOk) return false;
    ++pulses;
    count = 1;
    steps[0] = {ms, intensity};
    return true;
  }
  bool play(const Step* pattern, size_t n) {
    if (!playOk) return false;
    ++patterns;
    count = n;
    for (size_t i = 0; i < n; ++i) steps[i] = pattern[i];
    return true;
  }
  bool beginOk = true, playOk = true;
  unsigned pulses = 0, patterns = 0;
  uint8_t master = 0;
  size_t count = 0;
  Step steps[32]{};
};
