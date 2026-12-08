#include "AgentContext.h"

#include <ArduinoJson.h>
#include <bobo/storage.h>
#include <bobo/usb.h>
#include <Logging.h>
#include <Memory.h>
#include <SdPaths.h>
#include <esp_random.h>

#include <cstring>
#include <memory>

#include "CrossPointSettings.h"
#include "network/BoBoCloud.h"
#include "reading/ReadingStats.h"
#include "util/PsramJson.h"

namespace agent {
namespace {

constexpr const char* kDirName = "/agent";
constexpr uint8_t kRouteBoBo = 2;  // CrossPointSettings::aiVoiceRoute: the BoBo official service

// The signed-in account's book, on the heap (PSRAM where present:
// CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=16) from its first use until the account
// signs out; static DRAM keeps one pointer (3.97: ~150 B less than a static book).
struct Held {
  ConsentBook book;
  bool loaded = false;  // `book` holds the file of book.owner()
};
std::unique_ptr<Held> held;

void fillRandom(uint8_t* out, const size_t size) { esp_fill_random(out, size); }

std::string dir() { return std::string(sdpaths::kDataDir) + kDirName; }
std::string pathFor(const char* owner, const char* ext) { return dir() + "/" + owner + "." + ext; }

// The confirmed account, or "" (guest, signed out, or an id this firmware does not trust).
std::string currentOwner() {
  const auto s = bobocloud::status();  // cached, no network
  return s.bound && isUuid(s.ownerId) ? s.ownerId : std::string();
}

bool cardFree() { return bobo::storage::ready() && bobo::usb::driveState() == bobo::usb::DriveState::Unsupported; }

// The book of `owner` in RAM (read from the card on first use). False without an owner
// (the memory goes back then) or when there is no memory for it (everything reads off).
bool loadFor(const std::string& owner) {
  if (owner.empty()) {
    held.reset();
    return false;
  }
  if (!held) {
    held = makeUniqueNoThrow<Held>();
    if (!held) {
      LOG_ERR("AGENT", "no memory for the consent book: all off");
      return false;
    }
  }
  ConsentBook& book = held->book;
  if (held->loaded && owner == book.owner()) return true;
  book.reset(owner.c_str());
  held->loaded = false;
  if (!cardFree()) return true;  // all off until the card is back; nothing is saved meanwhile
  held->loaded = true;
  const std::string path = pathFor(owner.c_str(), "txt");
  if (!bobo::storage::exists(path.c_str())) return true;
  std::string text;
  if (!bobo::storage::readFileToString("AGENT", path, ConsentBook::kMaxFileBytes, text) ||
      !book.decode(text.data(), text.size()) || owner != book.owner()) {
    // Damaged or not this account's: kept aside, never silently trusted. Everything is off.
    const std::string bad = pathFor(owner.c_str(), "bad");
    bobo::storage::remove(bad.c_str());
    bobo::storage::rename(path.c_str(), bad.c_str());
    LOG_ERR("AGENT", "consent file unreadable, set aside: all off");
    book.reset(owner.c_str());
  }
  return true;
}

bool save() {
  if (!held || !held->loaded || !held->book.owner()[0] || !cardFree()) return false;
  const ConsentBook& book = held->book;
  char text[ConsentBook::kMaxFileBytes];
  const size_t len = book.encode(text, sizeof(text));
  if (!len) return false;
  const std::string path = pathFor(book.owner(), "txt");
  const std::string tmp = pathFor(book.owner(), "tmp");
  bobo::storage::File file;
  bool ok = bobo::storage::ensureDirectoryExists(dir().c_str()) && bobo::storage::openFileForWrite("AGENT", tmp, file);
  if (ok) {
    ok = file.write(text, len) == len;
    ok = file.close() && ok;
  }
  ok = ok && bobo::storage::replaceFile(tmp.c_str(), path.c_str());
  if (!ok) LOG_ERR("AGENT", "consent file not saved");
  return ok;
}

// Changes the book and saves it; the RAM copy is restored when the card refuses.
template <typename Change>
bool commit(Change change) {
  const std::string owner = currentOwner();
  if (!loadFor(owner) || !held->loaded) return false;
  const ConsentBook before = held->book;
  if (!change(held->book)) return true;  // nothing to change
  if (save()) return true;
  held->book = before;
  return false;
}

HabitInputs inputsFor(const std::string& owner) {
  HabitInputs in;
  readingstats::HabitWindow w;
  readingstats::habitWindow(w);
  in.ownerTrusted = !owner.empty() && w.account == "id:" + owner;
  in.statsReadable = w.readable;
  in.clockValid = w.clockValid;
  in.asOfDay = w.today;
  in.todaySeconds = w.todaySeconds;
  in.weekSeconds = w.weekSeconds;
  in.streakDays = w.streak;
  in.oldestDay = w.oldestDay;
  in.activeDays = w.activeDays;
  memcpy(in.hours, w.hours, sizeof(in.hours));
  return in;
}

}  // namespace

ConsentView consent(const Purpose purpose) {
  ConsentView v;
  const std::string owner = currentOwner();
  if (!loadFor(owner)) return v;
  const ConsentEntry& e = held->book.entry(purpose);
  v.owner = true;
  v.granted = e.effective();
  v.pending = e.op.used();
  v.asked = e.asked;
  return v;
}

bool setConsent(const Purpose purpose, const bool granted) {
  const bool ok = commit([&](ConsentBook& b) { return b.set(purpose, granted, &fillRandom); });
  if (ok) LOG_INF("AGENT", "consent %s -> %d (pending)", purposeToken(purpose), granted ? 1 : 0);
  return ok;
}

bool clearConsent() {
  const bool ok = commit([](ConsentBook& b) { return b.clear(&fillRandom); });
  if (ok) LOG_INF("AGENT", "consent cleared (pending)");
  return ok;
}

bool shouldAskHabits() {
  if (SETTINGS.aiVoiceRoute != kRouteBoBo) return false;
  const ConsentView v = consent(Purpose::ReadingHabits);
  return v.owner && !v.asked && !v.granted;
}

void answerHabits(const bool allow) {
  commit([&](ConsentBook& b) {
    b.markAsked(Purpose::ReadingHabits);
    b.set(Purpose::ReadingHabits, allow, &fillRandom);
    return true;
  });
  LOG_INF("AGENT", "habit question answered: %d", allow ? 1 : 0);
}

Omit previewHabit(Habit& out) {
  return projectHabit(inputsFor(currentOwner()), readingstats::today(), out);
}

void sessionContext(SessionContext& out) {
  out = SessionContext{};
  const std::string owner = currentOwner();
  if (!loadFor(owner)) return;  // a guest or an unconfirmed account sends nothing
  const ConsentBook& book = held->book;
  JsonDocument doc(psramJson());
  doc["v"] = 1;
  doc["owner"] = owner;
  JsonArray ops = doc["ops"].to<JsonArray>();
  for (int i = 0; i < kPurposes; ++i) {
    const ConsentEntry& e = book.entry(static_cast<Purpose>(i));
    if (!e.op.used()) continue;
    JsonObject op = ops.add<JsonObject>();
    op["id"] = e.op.id;
    op["recipient"] = kRecipient;
    op["purpose"] = purposeToken(static_cast<Purpose>(i));
    op["granted"] = e.op.granted;
    op["base"] = e.op.base;
  }
  if (book.entry(Purpose::ReadingHabits).effective()) {
    Habit habit;
    const Omit why = projectHabit(inputsFor(owner), readingstats::today(), habit);
    char json[kHabitMaxBytes + 1];
    if (why == Omit::None && encodeHabit(habit, json, sizeof(json))) {
      doc["reading"] = serialized(std::string(json));  // copied: json leaves scope before serializeJson
      out.reading = true;
    } else {
      LOG_INF("AGENT", "reading habits omitted (%d)", static_cast<int>(why));
    }
  }
  serializeJson(doc, out.json);
  out.owner = owner;
}

void applyAck(const Ack& ack) {
  const std::string owner = currentOwner();
  if (owner.empty() || owner != ack.owner) return;  // another account by now: dropped
  commit([&](ConsentBook& b) { return b.apply(ack.states, ack.stateCount, ack.results, ack.resultCount); });
}

}  // namespace agent
