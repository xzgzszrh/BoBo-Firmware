#pragma once

#include <cstdint>

namespace voice {
// The device's selected BoBo service. Catalogs, balances and voice lists are
// account snapshots owned by the requesting settings page, not process state.
constexpr uint8_t kCapVoices = 1 << 0;
constexpr uint8_t kCapWebSearch = 1 << 1;
constexpr uint8_t kCapTools = 1 << 2;
constexpr uint8_t kCapsDefault = kCapVoices | kCapWebSearch | kCapTools;
const char* selectedService();
bool selectedServiceHas(uint8_t cap);
}  // namespace voice
