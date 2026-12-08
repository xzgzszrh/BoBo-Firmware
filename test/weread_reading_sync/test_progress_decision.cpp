#include <cassert>
#include <cstring>
#include <iostream>

#include "src/activities/weread/WeReadReadingLedger.h"
#include "src/reading/ProgressDecision.h"

using reading::decideSync;
using reading::SyncAction;
using reading::syncAction;
using reading::SyncFacts;
using reading::SyncVerdict;

constexpr SyncFacts facts(bool same, bool localMoved, uint32_t localAt, bool cloudMoved, uint32_t cloudAt) {
  SyncFacts f;
  f.samePosition = same;
  f.localMoved = localMoved;
  f.localMovedAt = localAt;
  f.cloudMoved = cloudMoved;
  f.cloudUpdatedAt = cloudAt;
  return f;
}

// Same place wins over everything.
static_assert(decideSync(facts(true, true, 10, true, 20)) == SyncVerdict::InSync);
// Only this device moved: upload. Nothing moved: nothing to do.
static_assert(decideSync(facts(false, true, 0, false, 0)) == SyncVerdict::UploadLocal);
static_assert(decideSync(facts(false, false, 0, false, 0)) == SyncVerdict::InSync);
// Only the cloud moved (read on the phone): the cloud, whatever the clocks say.
static_assert(decideSync(facts(false, false, 0, true, 0)) == SyncVerdict::CloudNewer);
// Both moved with trusted times: the later one.
static_assert(decideSync(facts(false, true, 100, true, 200)) == SyncVerdict::CloudNewer);
static_assert(decideSync(facts(false, true, 300, true, 200)) == SyncVerdict::UploadLocal);
// Both moved, local time unknown (clock not synced): unclear, never a silent upload.
static_assert(decideSync(facts(false, true, 0, true, 200)) == SyncVerdict::Unclear);

// Open reader, no page turned: jump. Turned a page: ask. Background: hold.
static_assert(syncAction(SyncVerdict::CloudNewer, true, false, false) == SyncAction::Jump);
static_assert(syncAction(SyncVerdict::CloudNewer, true, true, true) == SyncAction::Ask);
static_assert(syncAction(SyncVerdict::CloudNewer, false, false, true) == SyncAction::Hold);
// Unclear: jump only forward and only before a page turn.
static_assert(syncAction(SyncVerdict::Unclear, true, false, true) == SyncAction::Jump);
static_assert(syncAction(SyncVerdict::Unclear, true, false, false) == SyncAction::Ask);
static_assert(syncAction(SyncVerdict::Unclear, false, false, true) == SyncAction::Hold);
static_assert(syncAction(SyncVerdict::UploadLocal, true, true, false) == SyncAction::Upload);
static_assert(reading::nearOffset(1000, 1200, reading::kSameNativeOffset));
static_assert(!reading::nearOffset(1000, 1400, reading::kSameNativeOffset));

int main() {
  using namespace WeReadReadingSync;
  // A v1 record upgrades with every field kept and nothing reconciled yet.
  LedgerV1 old{};
  old.magic = kLedgerMagicV1;
  strcpy(old.owner, "1234");
  strcpy(old.book, "5678");
  old.positionSequence = 7;
  old.acknowledgedPosition = 5;
  old.lastReadAt = 99;
  old.position = {3, 120, 40};
  old.checksum = recordCrc(old);
  Ledger upgraded;
  assert(upgrade(old, upgraded));
  assert(upgraded.magic == kLedgerMagic && valid(upgraded));
  assert(upgraded.positionSequence == 7 && upgraded.position.visibleOffset == 120 && upgraded.lastReadAt == 99);
  assert(!hasMark(upgraded.seen) && !hasMark(upgraded.held) && upgraded.localChangedAt == 0);
  old.checksum ^= 1;
  assert(!upgrade(old, upgraded));
  // A held cloud position blocks the position upload until it is resolved.
  Ledger record;
  record.positionSequence = 2;
  record.acknowledgedPosition = 1;
  assert(uploadable(record, false));
  record.held = {11, 2, 300, 40, 1700000000};
  assert(!uploadable(record, false) && pendingPosition(record));
  std::cout << "Progress decision rules and ledger upgrade passed\n";
}
