#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "SecretaryCore.h"

// A2-2 (S7 Agent) firmware glue for "BoBo asks, you answer" (SecretaryCore.h has the
// rules). Main task only. Per confirmed owner on the SD card:
//   <data dir>/agent/<owner>.replies    the local replies (one atomic file)
//   <data dir>/agent/<owner>/<item>.json the last thread the cloud sent for an item
// Lists and pages read only these and the planner table; the network is used by
// loop() in windows the radio is up for anyway (the oldest pending reply, then a few
// threads of new questions), and by refreshThread() when the user asks for it.
namespace agent::secretary {

struct ThreadMessage {
  uint64_t id = 0;
  bool fromBoBo = false;
  std::string text, time;
  std::vector<std::pair<std::string, std::string>> choices;  // id, label
};
struct Thread {
  std::string itemId, title, turn, summary;
  std::vector<ThreadMessage> messages;  // oldest first
  uint64_t question() const;            // the BoBo question a reply would answer, 0 = none
};

// The signed-in account is confirmed (replies and caches can be used).
bool hasOwner();
// A reply to the question `expected` of `itemId` (text and/or a choice id).
Enqueue reply(const std::string& itemId, uint64_t expected, const std::string& choice, const std::string& text);
// Drops a draft the cloud did not take (Conflict / Refused).
bool dismiss(const std::string& opId);
// The latest local reply of an item (a copy); false when none.
bool localReply(const std::string& itemId, Reply& out);

// 待你回复 from the local planner table (copies).
struct WaitingRow {
  TableRow row;
  bool hasLocal = false;
  Reply local;
};
std::vector<WaitingRow> waiting();

// The cached thread of an item; false when there is none yet.
bool cachedThread(const std::string& itemId, Thread& out);
// The user asked for this item's thread now (may wait for Wi-Fi). False when the
// planner worker is busy (try again) or there is no account.
bool refreshThread(const std::string& itemId);
bool refreshing(const std::string& itemId);
// Bumps whenever the book or a cached thread changes (pages redraw).
uint32_t revision();

// A voice addition to `itemId` went up (voice::capsule::appendUploaded): its thread is fetched a few
// times over the next minutes (the cloud transcribes it first, then BoBo answers), and the table syncs.
// A ref that is no item (a 胶囊仓 capture not yet an item) is dropped at the first 404.
void followUp(const std::string& itemId);
// An addition to `itemId` went up and its thread is still being followed (待 BoBo 回复).
bool followingUp(const std::string& itemId);
// turn = me items that appeared since the last call (table syncs after the first one of an account);
// the main loop turns them into a light notice (activities/ai/CapsuleAskNotice.h).
int takeNewQuestions();

// planner::tableLoop(), every pass: takes answers, sends, prefetches.
void loop();

}  // namespace agent::secretary
