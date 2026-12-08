#include "Secretary.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <ArduinoJson.h>
#include <bobo/storage.h>
#include <bobo/usb.h>
#include <Logging.h>
#include <Memory.h>
#include <SdPaths.h>
#include <esp_random.h>

#include <algorithm>
#include <iterator>
#include <memory>

#include <bobo/net.h>
#include "network/BoBoCloud.h"
#include "planner/Planner.h"
#include "planner/PlannerTable.h"
#include "util/PsramJson.h"
#include <bobo/time.h>
namespace agent::secretary {
namespace {

constexpr uint32_t kRetryMinMs = 30UL * 1000;       // a failed send waits at least this long
constexpr uint32_t kRetryMaxMs = 10UL * 60 * 1000;  // ... and at most this long
constexpr uint32_t kBusyMs = 2000;                  // the planner worker had no room
constexpr int kPrefetchPerSync = 3;                 // threads of new questions fetched per table sync
constexpr size_t kThreadFileMax = 64 * 1024;
// After a voice addition went up: fetch its item's thread this long after, then again (3 looks).
constexpr uint32_t kFollowUpMs[] = {8UL * 1000, 40UL * 1000, 120UL * 1000};
constexpr size_t kMaxFollowUps = 4;
constexpr size_t kMaxKnownAsks = 32;

enum class Kind : uint8_t { None, Send, Fetch };

// Everything kept between passes, on the heap (PSRAM where present:
// CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=16) while a confirmed account is signed in or an
// answer is still in flight, given back after that. Static DRAM keeps the pointer, the
// page revision and the account generation last seen without an owner (3.97: ~200 B
// less than the separate statics).
struct SecretaryState {
  ReplyBook book;
  bool bookLoaded = false;  // `book` holds the file of book.owner()
  uint32_t ownerGen = UINT32_MAX;
  std::string ownerCache;  // the confirmed account at ownerGen, "" for none
  planner::JobPtr job;
  Kind jobKind = Kind::None;
  std::string jobOwner, jobOp, jobItem;
  std::string refreshItem;  // an explicit refresh in flight
  uint32_t nextTry = 0;
  int failures = 0;
  std::vector<std::string> prefetch;
  uint32_t seenSyncs = UINT32_MAX;
  // Voice additions that went up: the item, when to look next, looks done (kFollowUpMs).
  struct FollowUp {
    std::string item;
    uint32_t due;
    uint8_t tries;
  };
  std::vector<FollowUp> followUps;
  // turn = me items already seen (a new one is a notice), seeded silently by the first sync.
  std::vector<std::string> knownAsks;
  uint32_t askSyncs = UINT32_MAX;
  bool asksSeeded = false;
  int newAsks = 0;
};
std::unique_ptr<SecretaryState> st;
uint32_t rev = 1;
uint32_t idleGen = UINT32_MAX;  // without a state: the account generation last found without an owner

void fillRandom(uint8_t* out, const size_t size) { esp_fill_random(out, size); }

std::string dir() { return std::string(sdpaths::kDataDir) + "/agent"; }
std::string bookPath(const std::string& owner, const char* ext) { return dir() + "/" + owner + "." + ext; }
std::string threadDir(const std::string& owner) { return dir() + "/" + owner; }
std::string threadPath(const std::string& owner, const std::string& item) { return threadDir(owner) + "/" + item + ".json"; }

bool cardFree() { return bobo::storage::ready() && bobo::usb::driveState() == bobo::usb::DriveState::Unsupported; }

// The state of the confirmed account (the owner is cached until the account generation
// moves), created on first use; nullptr for a guest, a signed-out or unconfirmed account
// (the state is given back then, once no answer is in flight) or when there is no memory.
SecretaryState* active() {
  const uint32_t gen = bobocloud::accountGeneration();
  if (!st && gen == idleGen) return nullptr;
  if (!st || gen != st->ownerGen) {
    const auto s = bobocloud::status();
    std::string id = s.bound && isUuid(s.ownerId) ? s.ownerId : std::string();
    if (!st && id.empty()) {
      idleGen = gen;
      return nullptr;
    }
    if (!st) {
      st = makeUniqueNoThrow<SecretaryState>();
      if (!st) {
        idleGen = gen;  // tried again when the account generation moves
        LOG_ERR("AGENT", "no memory for the secretary");
        return nullptr;
      }
    }
    st->ownerGen = gen;
    st->ownerCache = std::move(id);
  }
  if (!st->ownerCache.empty()) return st.get();
  if (!st->job) {
    st.reset();
    idleGen = gen;
    ++rev;  // pages showing the last account's rows redraw
  }
  return nullptr;
}

bool writeFile(const std::string& path, const std::string& folder, const char* data, const size_t size) {
  const std::string tmp = path + ".tmp";
  bobo::storage::File file;
  bool ok = bobo::storage::ensureDirectoryExists(folder.c_str()) && bobo::storage::openFileForWrite("AGENT", tmp, file);
  if (ok) {
    ok = file.write(data, size) == size;
    ok = file.close() && ok;
  }
  return ok && bobo::storage::replaceFile(tmp.c_str(), path.c_str());
}

// The book of the signed-in owner in RAM (st->book). False without an owner or a card.
bool ensureBook() {
  SecretaryState* s = active();
  if (!s) return false;
  const std::string& o = s->ownerCache;
  ReplyBook& book = s->book;
  if (s->bookLoaded && o == book.owner()) return true;
  if (!cardFree()) return false;
  book.reset(o.c_str());
  s->bookLoaded = true;
  s->prefetch.clear();
  s->seenSyncs = UINT32_MAX;
  ++rev;
  const std::string path = bookPath(o, "replies");
  if (!bobo::storage::exists(path.c_str())) return true;
  std::string text;
  if (!bobo::storage::readFileToString("AGENT", path, ReplyBook::kMaxFileBytes, text) || !book.decode(text) || o != book.owner()) {
    const std::string bad = bookPath(o, "replies.bad");
    bobo::storage::remove(bad.c_str());
    bobo::storage::rename(path.c_str(), bad.c_str());
    LOG_ERR("AGENT", "reply file unreadable, set aside");
    book.reset(o.c_str());
  }
  return true;
}

bool saveBook() {
  const ReplyBook& book = st->book;
  std::string text;
  if (!book.owner()[0] || !book.encode(text)) return false;
  const bool ok = cardFree() && writeFile(bookPath(book.owner(), "replies"), dir(), text.data(), text.size());
  if (!ok) LOG_ERR("AGENT", "reply file not saved");
  return ok;
}

void cacheThread(const std::string& o, const std::string& item, const JsonDocument& doc) {
  if (!doc["messages"].is<JsonArrayConst>()) return;
  std::string text;
  serializeJson(doc, text);
  if (text.size() > kThreadFileMax || !cardFree()) return;
  if (writeFile(threadPath(o, item), threadDir(o), text.data(), text.size())) ++rev;
}

bool parseThread(JsonVariantConst v, const std::string& itemId, Thread& out) {
  out = Thread{};
  if (!v["messages"].is<JsonArrayConst>()) return false;
  out.itemId = itemId;
  out.title = v["item"]["title"] | "";
  out.turn = v["item"]["turn"] | "";
  out.summary = v["item"]["summary"] | "";
  for (JsonVariantConst m : v["messages"].as<JsonArrayConst>()) {
    ThreadMessage msg;
    msg.id = m["id"] | static_cast<uint64_t>(0);
    msg.fromBoBo = strcmp(m["role"] | "", "ai") == 0;
    msg.text = m["text"] | "";
    msg.time = m["time"] | "";
    for (JsonVariantConst c : m["choices"].as<JsonArrayConst>()) msg.choices.emplace_back(c["id"] | "", c["label"] | "");
    out.messages.push_back(std::move(msg));
  }
  return true;
}

// The caller holds a state with a loaded book (ensureBook).
void sendNext(const uint32_t now) {
  SecretaryState& s = *st;
  const Reply* r = s.book.nextPending();
  if (!r) return;
  JsonDocument body(psramJson());
  body["opId"] = r->opId;
  body["expectedMessageId"] = r->expected;
  if (r->choice[0]) body["choice"] = r->choice;
  if (!r->text.empty()) body["text"] = r->text;
  body["source"] = "device";
  std::string text;
  serializeJson(body, text);
  s.job = planner::start("POST", std::string("items/") + r->itemId + "/thread", text);
  if (!s.job) {
    s.nextTry = now + kBusyMs;
    return;
  }
  s.jobKind = Kind::Send;
  s.jobOwner = s.book.owner();
  s.jobOp = r->opId;
  s.jobItem = r->itemId;
}

// The caller holds a state (ensureBook).
void queuePrefetch() {
  SecretaryState& s = *st;
  s.prefetch.clear();
  const std::string& o = s.ownerCache;
  planner::forEachItem([&](const planner::Item& item) {
    if (item.turn != "me" || item.id.empty() || !isUuid(item.id)) return true;
    Thread cached;
    if (!cachedThread(item.id, cached) || !cached.question()) s.prefetch.push_back(item.id);
    return static_cast<int>(s.prefetch.size()) < kPrefetchPerSync;
  });
  if (!s.prefetch.empty())
    LOG_INF("AGENT", "%u thread(s) to fetch for %s", unsigned(s.prefetch.size()), o.empty() ? "-" : "owner");
}

// The caller holds a state with a finished job.
void finishJob(const uint32_t now) {
  SecretaryState& s = *st;  // kept by active() while the job is in flight
  const int status = s.job->status;
  // Answers for an account that is no longer the signed-in one are dropped: a pending
  // reply stays in that account's file and goes again (same op id) when it is back.
  const SecretaryState* signedIn = active();
  if (!signedIn || s.jobOwner != signedIn->ownerCache) {
    LOG_INF("AGENT", "answer for another account dropped");
  } else if (s.jobKind == Kind::Send && ensureBook()) {
    const Sent sent = classify(status);
    if (sent == Sent::Retry) {
      s.failures = std::min(s.failures + 1, 5);
      s.nextTry = now + std::min(kRetryMaxMs, kRetryMinMs << (s.failures - 1));
      LOG_INF("AGENT", "reply not sent (%d), retry later", status);
    } else {
      s.failures = 0;
      if (s.book.settle(s.jobOp, sent)) {
        saveBook();
        ++rev;
      }
      LOG_INF("AGENT", "reply answered: http %d", status);
      if (sent == Sent::Done) {
        cacheThread(s.jobOwner, s.jobItem, s.job->doc);
        planner::requestSync();  // the table shows BoBo's turn after the next sync
      }
    }
  } else if (s.jobKind == Kind::Fetch && status == 200) {
    cacheThread(s.jobOwner, s.jobItem, s.job->doc);
  } else if (s.jobKind == Kind::Fetch && status == 404) {
    // Not an item (a 胶囊仓 capture the cloud made no item of): nothing to follow.
    s.followUps.erase(std::remove_if(s.followUps.begin(), s.followUps.end(),
                                     [&](const SecretaryState::FollowUp& f) { return f.item == s.jobItem; }),
                      s.followUps.end());
    ++rev;
  }
  if (s.refreshItem == s.jobItem) s.refreshItem.clear();
  s.job.reset();
  s.jobKind = Kind::None;
}

}  // namespace

uint64_t Thread::question() const {
  std::vector<Message> list;
  list.reserve(messages.size());
  for (const auto& m : messages) list.push_back({m.id, m.fromBoBo});
  return openQuestion(list, turn);
}

bool hasOwner() { return active() != nullptr; }

Enqueue reply(const std::string& itemId, const uint64_t expected, const std::string& choice, const std::string& text) {
  if (!ensureBook()) return Enqueue::NoOwner;
  ReplyBook& book = st->book;
  const ReplyBook before = book;
  Reply stored;
  const Enqueue result = book.add(itemId, expected, choice, text, planner::clockNow(), &fillRandom, &stored);
  if (result != Enqueue::Ok) return result;
  if (!saveBook()) {
    book = before;  // not on the card: not "待发送" either
    return Enqueue::Full;
  }
  ++rev;
  st->nextTry = 0;  // a fresh reply may go at the next pass when the radio is up
  LOG_INF("AGENT", "reply queued (%s)", choice.empty() ? "text" : "choice");
  return Enqueue::Ok;
}

bool dismiss(const std::string& opId) {
  if (!ensureBook() || !st->book.dismiss(opId)) return false;
  saveBook();
  ++rev;
  return true;
}

bool localReply(const std::string& itemId, Reply& out) {
  if (!ensureBook()) return false;
  const Reply* r = st->book.forItem(itemId);
  if (!r) return false;
  out = *r;
  return true;
}

std::vector<WaitingRow> waiting() {
  std::vector<WaitingRow> out;
  if (!ensureBook()) return out;
  std::vector<TableRow> table;
  planner::forEachItem([&](const planner::Item& item) {
    if (item.turn == "me") table.push_back({item.id, item.title, item.summary, item.turn});
    return true;
  });
  for (const auto& w : waitingForMe(table, st->book)) {
    WaitingRow row;
    row.row = w.row;
    row.hasLocal = w.local != nullptr;
    if (w.local) row.local = *w.local;
    out.push_back(std::move(row));
  }
  return out;
}

bool cachedThread(const std::string& itemId, Thread& out) {
  const SecretaryState* s = active();
  if (!s || !isUuid(itemId) || !cardFree()) return false;
  const std::string path = threadPath(s->ownerCache, itemId);
  if (!bobo::storage::exists(path.c_str())) return false;
  std::string text;
  if (!bobo::storage::readFileToString("AGENT", path, kThreadFileMax, text)) return false;
  JsonDocument doc(psramJson());
  if (deserializeJson(doc, text)) return false;
  return parseThread(doc.as<JsonVariantConst>(), itemId, out);
}

bool refreshThread(const std::string& itemId) {
  if (!ensureBook() || st->job || !isUuid(itemId)) return false;
  SecretaryState& s = *st;
  s.job = planner::start("GET", "items/" + itemId + "/thread");
  if (!s.job) return false;
  s.jobKind = Kind::Fetch;
  s.jobOwner = s.book.owner();
  s.jobOp.clear();
  s.jobItem = itemId;
  s.refreshItem = itemId;
  return true;
}

bool refreshing(const std::string& itemId) { return st && !st->refreshItem.empty() && st->refreshItem == itemId; }

uint32_t revision() { return rev; }

void followUp(const std::string& itemId) {
  SecretaryState* s = active();
  if (!s || !isUuid(itemId)) return;
  const uint32_t due = bobo::time::millis() + kFollowUpMs[0];
  auto& list = s->followUps;
  auto it = std::find_if(list.begin(), list.end(), [&](const SecretaryState::FollowUp& f) { return f.item == itemId; });
  if (it != list.end()) {
    it->due = due;
    it->tries = 0;
  } else {
    if (list.size() >= kMaxFollowUps) list.erase(list.begin());
    list.push_back({itemId, due, 0});
  }
  planner::requestSync();  // whose turn it is now
  ++rev;
}

bool followingUp(const std::string& itemId) {
  if (!st) return false;
  const auto& list = st->followUps;
  return std::any_of(list.begin(), list.end(), [&](const SecretaryState::FollowUp& f) { return f.item == itemId; });
}

int takeNewQuestions() {
  if (!st) return 0;
  const int n = st->newAsks;
  st->newAsks = 0;
  return n;
}

namespace {
// After a table sync: turn = me items not seen before are new questions (none the first time).
void noteAsks(SecretaryState& s) {
  std::vector<std::string> open;
  planner::forEachItem([&](const planner::Item& item) {
    if (item.turn == "me" && isUuid(item.id)) open.push_back(item.id);
    return open.size() < kMaxKnownAsks;
  });
  if (s.asksSeeded)
    for (const auto& id : open)
      if (std::find(s.knownAsks.begin(), s.knownAsks.end(), id) == s.knownAsks.end()) ++s.newAsks;
  s.knownAsks = std::move(open);
  s.asksSeeded = true;
}

// The follow-up due now, if any (its next look scheduled, or dropped after the last one).
bool takeFollowUp(SecretaryState& s, const uint32_t now, std::string& item) {
  for (auto it = s.followUps.begin(); it != s.followUps.end(); ++it) {
    if (static_cast<int32_t>(now - it->due) < 0) continue;
    item = it->item;
    if (++it->tries >= std::size(kFollowUpMs)) {
      s.followUps.erase(it);
      ++rev;
    } else {
      it->due = now + kFollowUpMs[it->tries];
      if (it->tries == 2) planner::requestSync();  // BoBo may have asked again by now
    }
    return true;
  }
  return false;
}
}  // namespace

void loop() {
  const uint32_t now = bobo::time::millis();
  if (st && st->job) {
    if (st->job->done.load()) finishJob(now);
    return;
  }
  if (!ensureBook()) return;
  SecretaryState& s = *st;
  const uint32_t synced = planner::tableSyncs();
  if (synced != s.askSyncs) {
    s.askSyncs = synced;
    noteAsks(s);
  }
  // Only in windows the radio is up for anyway; a reply never wakes it by itself.
  if (!bobo::net::online() || static_cast<int32_t>(now - s.nextTry) < 0) return;
  if (s.book.nextPending()) {
    sendNext(now);
    return;
  }
  std::string follow;
  if (takeFollowUp(s, now, follow)) {
    s.job = planner::start("GET", "items/" + follow + "/thread");
    if (!s.job) {
      s.nextTry = now + kBusyMs;
      return;
    }
    s.jobKind = Kind::Fetch;
    s.jobOwner = s.book.owner();
    s.jobOp.clear();
    s.jobItem = follow;
    return;
  }
  const uint32_t syncs = planner::tableSyncs();
  if (syncs != s.seenSyncs) {
    s.seenSyncs = syncs;
    queuePrefetch();
  }
  if (s.prefetch.empty()) return;
  const std::string item = s.prefetch.back();
  s.prefetch.pop_back();
  s.job = planner::start("GET", "items/" + item + "/thread");
  if (!s.job) {
    s.prefetch.push_back(item);
    s.nextTry = now + kBusyMs;
    return;
  }
  s.jobKind = Kind::Fetch;
  s.jobOwner = s.book.owner();
  s.jobOp.clear();
  s.jobItem = item;
}

}  // namespace agent::secretary

// CapsuleQueue: an addition recorded on a capsule's page went up. Declared in ai/CapsuleQueue.h (not included
// here: the glue stays free of the card paths for its host test).
namespace voice::capsule {
void appendUploaded(const char* ref);
void appendUploaded(const char* ref) { agent::secretary::followUp(ref ? ref : ""); }
}  // namespace voice::capsule
