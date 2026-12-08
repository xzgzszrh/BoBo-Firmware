#pragma once

#include <cstdint>
#include <string_view>

#include "ProgressDecision.h"

// KOReader sync on top of the shared rules (ProgressDecision.h). Pure and
// constexpr: host-tested in test/koreader_sync.
namespace kosync {

// 冲突时 (KOReaderConflictPolicy has the same values).
enum class Conflict : uint8_t { Ask = 0, Cloud = 1, Local = 2 };

// What a kosync record says, as a hash: the XPointer and the percentage in
// 1/10000 (uploads are rounded to that, so a round trip hashes the same).
// Never 0, which means "nothing reconciled yet".
constexpr uint32_t recordHash(const std::string_view progress, const float percentage) {
  uint32_t h = 2166136261u;
  for (const char c : progress) h = (h ^ static_cast<uint8_t>(c)) * 16777619u;
  const float scaled = (percentage < 0.0f ? 0.0f : percentage > 1.0f ? 1.0f : percentage) * 10000.0f + 0.5f;
  const uint32_t q = static_cast<uint32_t>(scaled);
  for (int i = 0; i < 4; ++i) h = (h ^ ((q >> (8 * i)) & 0xFF)) * 16777619u;
  return h ? h : 1;
}

// The percentage as uploaded: rounded to 1/10000.
constexpr float uploadPercentage(const float percentage) {
  const float p = percentage < 0.0f ? 0.0f : percentage > 1.0f ? 1.0f : percentage;
  return static_cast<float>(static_cast<uint32_t>(p * 10000.0f + 0.5f)) / 10000.0f;
}

// The cloud moved since this device last reconciled with it (pulled and
// settled, or pushed). seen*: the record as last reconciled, both 0 when it
// never was. The server's timestamp identifies an upload; servers without
// one are compared by content.
constexpr bool cloudMoved(const uint32_t seenTimestamp, const uint32_t seenHash, const uint32_t remoteTimestamp,
                          const uint32_t remoteHash) {
  if (seenTimestamp == 0 && seenHash == 0) return true;
  if (seenTimestamp != 0 && remoteTimestamp == seenTimestamp) return false;
  return remoteHash != seenHash;
}

// A remote record worth moving to: anything past the very start.
constexpr bool offerable(const float remotePercentage, const bool remoteHasXPath) {
  return remotePercentage > 0.0005f || remoteHasXPath;
}

// A position for comparison: spine item, visible offset when known, book share.
struct Place {
  int spine = -1;
  bool hasOffset = false;
  uint32_t offset = 0;
  float percent = 0.0f;  // 0..1
};

// Same page as far as anyone can tell: same item and offsets within half a
// page, or, without offsets, book shares within 0.2 %.
constexpr bool samePlace(const Place& a, const Place& b) {
  if (a.spine < 0 || b.spine < 0) return false;
  if (a.hasOffset && b.hasOffset)
    return a.spine == b.spine && reading::nearOffset(a.offset, b.offset, reading::kSameVisibleOffset);
  const float d = a.percent - b.percent;
  return (d < 0 ? -d : d) <= 0.002f;
}

// 冲突时 applied to the shared rules' action. A conflict is a question the
// reader would ask (a page turned since the book opened) or both sides having
// moved: 总是用云端 jumps there, 总是用本机 keeps this device and uploads it.
// Everything else (only one side moved, nothing turned yet) is not a conflict
// and follows the rules as they are.
constexpr reading::SyncAction resolveConflict(const reading::SyncAction action, const reading::SyncFacts& f,
                                              const Conflict policy) {
  if (action == reading::SyncAction::None || action == reading::SyncAction::Hold || policy == Conflict::Ask)
    return action;
  const bool conflict = action == reading::SyncAction::Ask || (f.localMoved && f.cloudMoved && !f.samePosition);
  if (!conflict) return action;
  return policy == Conflict::Cloud ? reading::SyncAction::Jump : reading::SyncAction::Upload;
}

// The open book against a fetched record.
constexpr reading::SyncAction decideOpen(const reading::SyncFacts& f, const bool movedSinceOpen, const bool cloudFurther,
                                         const Conflict policy) {
  return resolveConflict(reading::syncAction(reading::decideSync(f), true, movedSinceOpen, cloudFurther), f, policy);
}

// Before an automatic upload: never over a cloud position that moved since it
// was reconciled here (the open book gets an offer instead, a closed one keeps
// its unsent move for the next open). Same place counts as safe.
constexpr bool uploadSafe(const bool remoteExists, const bool remoteMoved, const bool samePosition) {
  return !remoteExists || !remoteMoved || samePosition;
}

}  // namespace kosync
