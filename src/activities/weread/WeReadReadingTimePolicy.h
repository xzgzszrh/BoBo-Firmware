#pragma once
#include <cstdint>

namespace WeReadReadingTimePolicy {
// User consent cannot enable an unavailable reading-time transport.
constexpr bool transportAvailable() { return false; }

// Position-only reports remain independent of reading-time upload support.
constexpr bool allowsReport(uint32_t seconds) { return seconds == 0 || transportAvailable(); }
}  // namespace WeReadReadingTimePolicy
