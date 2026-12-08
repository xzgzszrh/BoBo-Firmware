#pragma once

#include <cstdint>
#include <string>

// 2.6: who owns the device, as far as account-scoped local data
// is concerned (the pet ledger, AI catalogue/balance pages, voice-turn rewards).
//
// bobocloud::accountGeneration() moves on EVERY successful check-in (nickname,
// avatar, channel and update offer may have changed). Treating that as an
// account switch made the pet page re-read the SD card and repaint every
// heartbeat and dropped the day's AI-chat reward whenever a check-in landed
// between the end of a voice turn and its delivery. ownerEpoch() moves only when
// this identity really changes: bind, unbind, switching accounts, or the account
// id first becoming known. A -> B -> A still yields three different epochs, so
// late replies across a real switch stay fenced.
//
// Plain C++ on purpose (host-tested, no Arduino/ESP-IDF types).
namespace bobocloud {

struct OwnerIdentity {
  bool bound = false;
  std::string id;        // account UUID ("" while the cloud has not sent one)
  std::string username;  // the cloud's username for the same account
};

inline bool sameOwner(const OwnerIdentity& a, const OwnerIdentity& b) {
  if (a.bound != b.bound) return false;
  if (!a.bound) return true;  // two unbound states are the same (guest) owner
  return a.id == b.id && a.username == b.username;
}

// Advances `epoch` (never to 0) when `before` and `after` name different owners.
inline bool advanceOwnerEpoch(uint32_t& epoch, const OwnerIdentity& before, const OwnerIdentity& after) {
  if (sameOwner(before, after)) return false;
  if (++epoch == 0) epoch = 1;
  return true;
}

}  // namespace bobocloud
