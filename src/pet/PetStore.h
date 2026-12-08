#pragma once

#include <cstdint>

namespace pet {

enum class Result { Ok, Already, ClockUnavailable, StorageError };
struct Snapshot {
  uint32_t affection = 0;
  // The level the cloud confirmed (shown and drawn). Lv.0 until the first decision.
  uint8_t level = 0;  // L0..L6
  // rules::levelFor(affection), what the local points qualify for. The pet waits
  // for the cloud ("待联网升级") while eligibleLevel > level.
  uint8_t eligibleLevel = 0;
  bool pendingLevelUp = false;
  // The cloud-assigned form, an index into pet::evolution::kForms (0 = dango).
  uint8_t form = 0;
};

// Synchronous, local only; call on UI/main, not from render/voice callbacks.
// refresh returns Ok for an ordinary read (including an already-claimed reading
// reward). care/aiInteraction return Already if today's member already exists.
// ClockUnavailable still returns the saved snapshot. On StorageError do not
// announce a reward: out is the last verified value for this call, or {} if
// the owner/store could not be verified. Never retain another owner's UI.
Result refresh(Snapshot& out);
Result care(Snapshot& out);
// Completed rounds only. Pass bobocloud::ownerEpoch() captured at session
// start, NOT at dispatch (the owner epoch, which an ordinary check-in does
// not move; network/OwnerEpoch.h). Stale epoch (even A -> B -> A):
// StorageError, out = {}, no reward. No unfenced overload.
Result aiInteraction(uint32_t expectedAccountGeneration, Snapshot& out);

// Apply the cloud's evolution decision (network/PetCloud.h) for account `owner`:
// only when it is still the signed-in owner of this owner epoch and the form is a
// valid one for the level (pet/PetEvolution.h). Persisted next to the ledger
// (form.bin), settling the level-up request in flight; StorageError when refused or
// not saved. Main task.
Result applyEvolution(uint32_t ownerEpoch, const char* owner, uint8_t level, const char* form, Snapshot& out);
// The server refused or conflicted with request `opId` without a decision: forget
// that opId (never resend it); a new one is made while the pet is still pending.
Result settleLevelUp(uint32_t ownerEpoch, const char* owner, const char* opId);

// Incremented after every committed ledger write (care, reading, AI turn),
// whoever made it; a visible pet page re-reads once when it moves.
uint32_t ledgerRevision();
// Diagnostics (dev serial PET_STATE): ledger files read since boot.
uint32_t ledgerLoads();
// The last verified snapshot for this owner epoch, without touching the card
// (the voice sheet's pet). False when none is known for that epoch.
bool lastSnapshot(uint32_t ownerEpoch, Snapshot& out);

}  // namespace pet
