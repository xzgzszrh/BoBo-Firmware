// bobo-hal host backend for <bobo/power.h>: a Constraint counts itself (bobo::power::host::activeConstraints(),
// weak default in bobo_hal_host.cpp keeps the count) so a test can check that a code path holds one.
#pragma once

namespace bobo::power {

namespace host {
int& activeConstraints();  // number of Constraint objects alive now
// The rest of the power interface on the PC: state a test sets and reads (what the device would do is recorded).
struct State {
  uint8_t cpuLevel = 3;
  Tier tier = Tier::T0_Active;
  int tierEntries = 0;
  bool refuseTier = false;
  uint32_t rtcWakeSeconds = 0;
  ResetReason reset = ResetReason::PowerOn;
  Battery battery{4000, 80, false, false};
};
inline State& state() {
  static State s;
  return s;
}
}  // namespace host

class Constraint {
 public:
  explicit Constraint(const char* why, Tier deepestAllowed = Tier::T0_Active) : why_(why), tier_(deepestAllowed) {
    ++host::activeConstraints();
  }
  ~Constraint() { --host::activeConstraints(); }
  Constraint(const Constraint&) = delete;
  Constraint& operator=(const Constraint&) = delete;
  Constraint(Constraint&&) = delete;
  Constraint& operator=(Constraint&&) = delete;
  const char* why() const { return why_; }
  Tier deepestAllowed() const { return tier_; }

 private:
  const char* why_;
  Tier tier_;
};

inline uint8_t setCpuLevel(uint8_t level) { return host::state().cpuLevel = level > 3 ? 3 : level; }
inline bool enterTier(Tier t) {
  if (host::state().refuseTier) return false;
  host::state().tier = t;
  ++host::state().tierEntries;
  return true;
}
inline bool armRtcWake(uint32_t seconds) {
  host::state().rtcWakeSeconds = seconds;
  return true;
}
inline ResetReason resetReason() { return host::state().reset; }
inline Battery battery() { return host::state().battery; }

}  // namespace bobo::power
