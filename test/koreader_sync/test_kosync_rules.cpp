// KOReader sync rules (src/reading/KOReaderSyncRules.h) on top of the shared
// progress decision. Everything is constexpr, so the checks are compile-time:
//   g++ -std=c++20 -I. test/koreader_sync/test_kosync_rules.cpp -o /tmp/kosync_rules && /tmp/kosync_rules
#include <iostream>

#include "src/reading/KOReaderSyncRules.h"

using kosync::Conflict;
using kosync::Place;
using reading::SyncAction;
using reading::SyncFacts;

constexpr SyncFacts facts(bool same, bool localMoved, uint32_t localAt, bool cloudMoved, uint32_t cloudAt) {
  SyncFacts f;
  f.samePosition = same;
  f.localMoved = localMoved;
  f.localMovedAt = localAt;
  f.cloudMoved = cloudMoved;
  f.cloudUpdatedAt = cloudAt;
  return f;
}

constexpr const char* kXPath = "/body/DocFragment[3]/body/p[2]/text().5";

// A record hashes the same after the upload round trip (percentages go up
// rounded to 1/10000), differs with either field, and is never "unset".
static_assert(kosync::recordHash(kXPath, 0.42f) == kosync::recordHash(kXPath, kosync::uploadPercentage(0.42f)));
static_assert(kosync::recordHash(kXPath, 0.123456f) == kosync::recordHash(kXPath, kosync::uploadPercentage(0.123456f)));
static_assert(kosync::recordHash(kXPath, 0.5f) != kosync::recordHash("/body/DocFragment[3]/body", 0.5f));
static_assert(kosync::recordHash(kXPath, 0.50f) != kosync::recordHash(kXPath, 0.51f));
static_assert(kosync::recordHash("", 0.0f) != 0);
static_assert(kosync::uploadPercentage(0.42f) == 0.42f);
static_assert(kosync::uploadPercentage(1.5f) == 1.0f && kosync::uploadPercentage(-0.5f) == 0.0f);

// The cloud moved: never reconciled; a new upload (timestamp) with other
// content. Not moved: the upload last seen, or the same content again (our
// own upload on a server that answers PUT without a timestamp).
static_assert(kosync::cloudMoved(0, 0, 100, 5));
static_assert(!kosync::cloudMoved(100, 7, 100, 9));
static_assert(!kosync::cloudMoved(0, 7, 200, 7));
static_assert(kosync::cloudMoved(100, 7, 200, 9));
static_assert(!kosync::cloudMoved(100, 7, 200, 7));

// Same place: same item within half a page; without offsets, within 0.2 %.
static_assert(kosync::samePlace(Place{2, true, 1000, 0.30f}, Place{2, true, 1100, 0.31f}));
static_assert(!kosync::samePlace(Place{2, true, 1000, 0.30f}, Place{2, true, 1300, 0.30f}));
static_assert(!kosync::samePlace(Place{2, true, 1000, 0.30f}, Place{3, true, 1000, 0.30f}));
static_assert(kosync::samePlace(Place{2, false, 0, 0.300f}, Place{2, true, 999, 0.301f}));
static_assert(!kosync::samePlace(Place{-1, false, 0, 0.30f}, Place{2, false, 0, 0.30f}));

// Nothing at the very start of a book is worth offering.
static_assert(!kosync::offerable(0.0f, false));
static_assert(kosync::offerable(0.0f, true));
static_assert(kosync::offerable(0.2f, false));

// 询问: the shared rules as they are.
// Only the cloud moved (read in KOReader): jump before a page turn, ask after.
static_assert(kosync::decideOpen(facts(false, false, 0, true, 100), false, false, Conflict::Ask) == SyncAction::Jump);
static_assert(kosync::decideOpen(facts(false, false, 0, true, 100), true, true, Conflict::Ask) == SyncAction::Ask);
// Only this device moved: upload. Same place: nothing to do.
static_assert(kosync::decideOpen(facts(false, true, 50, false, 0), false, false, Conflict::Ask) == SyncAction::Upload);
static_assert(kosync::decideOpen(facts(true, true, 50, true, 100), true, true, Conflict::Ask) == SyncAction::None);
// Both moved, the cloud later: jump before a page turn.
static_assert(kosync::decideOpen(facts(false, true, 100, true, 200), false, false, Conflict::Ask) == SyncAction::Jump);
// First sync of a book read here (moved at an unknown time): forward silently
// before a page turn, otherwise ask; never a silent jump back.
static_assert(kosync::decideOpen(facts(false, true, 0, true, 100), false, true, Conflict::Ask) == SyncAction::Jump);
static_assert(kosync::decideOpen(facts(false, true, 0, true, 100), false, false, Conflict::Ask) == SyncAction::Ask);
static_assert(kosync::decideOpen(facts(false, true, 0, true, 100), true, true, Conflict::Ask) == SyncAction::Ask);

// 总是用云端: a question or both sides moved -> the cloud.
static_assert(kosync::decideOpen(facts(false, false, 0, true, 100), true, true, Conflict::Cloud) == SyncAction::Jump);
static_assert(kosync::decideOpen(facts(false, true, 300, true, 200), false, false, Conflict::Cloud) ==
              SyncAction::Jump);
// Not a conflict (only this device moved): still an upload.
static_assert(kosync::decideOpen(facts(false, true, 50, false, 0), true, false, Conflict::Cloud) == SyncAction::Upload);

// 总是用本机: a question or both sides moved -> keep this device, upload it.
static_assert(kosync::decideOpen(facts(false, false, 0, true, 100), true, true, Conflict::Local) == SyncAction::Upload);
static_assert(kosync::decideOpen(facts(false, true, 100, true, 200), false, true, Conflict::Local) ==
              SyncAction::Upload);
// Not a conflict (only the cloud moved, nothing turned yet): the jump stays.
static_assert(kosync::decideOpen(facts(false, false, 0, true, 100), false, false, Conflict::Local) == SyncAction::Jump);
// Same place under any policy: nothing.
static_assert(kosync::decideOpen(facts(true, true, 1, true, 2), true, true, Conflict::Cloud) == SyncAction::None);
static_assert(kosync::decideOpen(facts(true, true, 1, true, 2), true, true, Conflict::Local) == SyncAction::None);

// An automatic upload never goes over a cloud position that moved.
static_assert(kosync::uploadSafe(false, true, false));
static_assert(kosync::uploadSafe(true, false, false));
static_assert(!kosync::uploadSafe(true, true, false));
static_assert(kosync::uploadSafe(true, true, true));

int main() {
  std::cout << "KOReader sync rules passed\n";
  return 0;
}
