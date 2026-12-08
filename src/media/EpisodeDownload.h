#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <string>

#include "services/ServiceTypes.h"

#include <bobo/storage_fwd.h>

namespace media::podcast {
// System workers only (internal-RAM task stack for flash/NVS); never an app ABI.
// Only episode.<64 lowercase hex> from the selected row. Explicit download, no sync. The system
// must exclude other live writers to the cache directory (SdFat does not lock out external edits).
// Host/card edits between sessions are untrusted. Never auto-evict a collision or resurrect a temp.
bobo::svc::Result downloadEpisode(const std::string& id, uint32_t generation, const std::atomic<bool>& cancelled);

struct VerifiedEpisode {
  char path[64]{};  // diagnostic/system locator only; NOT a playback grant
  std::array<uint8_t, 32> sha256{};
  uint32_t bytes = 0;
};
// Local only. confirmedAccount is the system-confirmed "id:..." account key, not a display name,
// scope path, or app assertion. Both calls recheck it against the device and rehash all file bytes.
bobo::svc::Result verifyCachedEpisode(const std::string& confirmedAccount, const std::string& id, uint32_t generation,
                                      const std::atomic<bool>& cancelled, VerifiedEpisode& out);
// Pass a default/closed HalFile. On success consume this SAME open, rewound handle; do not reopen
// out.path. Caller covers call + handle lifetime with its own revocable card/owner lease, checks
// generation at use, prevents concurrent external writes and drains the decoder before handoff.
bobo::svc::Result openVerifiedEpisode(const std::string& confirmedAccount, const std::string& id, uint32_t generation,
                                      const std::atomic<bool>& cancelled, bobo::storage::File& file, VerifiedEpisode& out);

// Call before sleep/USB, then poll episodeCardIdle() BEFORE unmount. One-way until reboot. No lock,
// DNS wait, or file I/O in either hook. Other card clients (including decoder and resolver) need
// their own fence. A cancelled worker may still be unwinding off-card: retain its arguments until done.
void revokeEpisodeIO();
bool episodeCardIdle();
}  // namespace media::podcast
