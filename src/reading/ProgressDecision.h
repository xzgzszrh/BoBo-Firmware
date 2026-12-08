#pragma once

#include <cstdint>

// Which reading position wins between this device and a cloud source. Pure
// rules, shared by the open reader and background sync (and host-testable).
//
// "Changed" is tracked per side without comparing clocks: the cloud changed
// when its updateTime differs from the one last reconciled here; this device
// changed when its position moved (a page turn or a jump, never an open) since
// then. Clocks are compared only when both changed, and only when the local
// move was timed on the server's clock; otherwise the result is Unclear.
namespace reading {

enum class SyncVerdict : uint8_t {
  InSync,       // same place, or nothing moved on either side
  UploadLocal,  // only this device moved, or it moved last
  CloudNewer,   // only the cloud moved, or it moved last
  Unclear,      // both moved and the local move has no trusted time
};

struct SyncFacts {
  bool samePosition = false;    // same chapter, offsets within the tolerance
  bool localMoved = false;      // a local move not yet reconciled
  uint32_t localMovedAt = 0;    // server-clock time of that move; 0 = unknown
  bool cloudMoved = false;      // the cloud moved since it was last reconciled here
  uint32_t cloudUpdatedAt = 0;  // 0 = unknown
};

constexpr SyncVerdict decideSync(const SyncFacts& f) {
  if (f.samePosition) return SyncVerdict::InSync;
  if (!f.cloudMoved) return f.localMoved ? SyncVerdict::UploadLocal : SyncVerdict::InSync;
  if (!f.localMoved) return SyncVerdict::CloudNewer;
  if (f.localMovedAt != 0 && f.cloudUpdatedAt != 0)
    return f.cloudUpdatedAt > f.localMovedAt ? SyncVerdict::CloudNewer : SyncVerdict::UploadLocal;
  return SyncVerdict::Unclear;
}

enum class SyncAction : uint8_t {
  None,
  Upload,
  Jump,  // move the open reader there now
  Ask,   // offer the cloud position; staying counts as a local move
  Hold,  // keep the cloud position for the next open, upload nothing
};

// readerOpen: the book is on screen. movedSinceOpen: the reader turned a page
// (or jumped) since it opened. cloudFurther: the cloud position is further on.
constexpr SyncAction syncAction(const SyncVerdict verdict, const bool readerOpen, const bool movedSinceOpen,
                                const bool cloudFurther) {
  switch (verdict) {
    case SyncVerdict::InSync:
      return SyncAction::None;
    case SyncVerdict::UploadLocal:
      return SyncAction::Upload;
    case SyncVerdict::CloudNewer:
      return !readerOpen ? SyncAction::Hold : movedSinceOpen ? SyncAction::Ask : SyncAction::Jump;
    case SyncVerdict::Unclear:
      return !readerOpen ? SyncAction::Hold : (!movedSinceOpen && cloudFurther) ? SyncAction::Jump : SyncAction::Ask;
  }
  return SyncAction::None;
}

// Offsets closer than this (native chapter units) are the same place: phone
// and device pages never start on the same character.
inline constexpr uint32_t kSameNativeOffset = 300;
// The same in visible characters (about half a page on the 3.97" screen).
inline constexpr uint32_t kSameVisibleOffset = 150;

constexpr bool nearOffset(const uint32_t a, const uint32_t b, const uint32_t tolerance) {
  return (a > b ? a - b : b - a) <= tolerance;
}

}  // namespace reading
