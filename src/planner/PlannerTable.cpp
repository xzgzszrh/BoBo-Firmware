#include "PlannerTable.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <Logging.h>
#include <bobo/net_wifi.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <ctime>
#include <mutex>

#include "Calendar.h"
#include "activities/RenderLock.h"
#include "ai/VoiceAssistant.h"
#include <bobo/net.h>
#include "agent/Secretary.h"
#include "util/TimeUtils.h"
#include <bobo/time.h>
namespace planner {
namespace {

constexpr const char* kTableCache = "table";
constexpr const char* kOutboxCache = "outbox";
constexpr size_t kBatch = 64;                // operations the cloud takes in one request
constexpr uint32_t kQuietMs = 8000;          // after the last tap: a run of taps is one request
constexpr uint32_t kRetryOnlineMs = 60000;   // after a failed attempt, while Wi-Fi is up
constexpr uint32_t kRetryMs = 15 * 60000UL;  // ... and when Wi-Fi has to be brought up for it

struct Op {
  uint32_t seq = 0;
  std::string id, op;
  int index = -1;
  uint32_t at = 0;
};

// The render task reads the table while a page draws; the main loop changes it only while it
// holds the (recursive) render lock.
JsonDocument doc{psramJson()};  // the cloud's sync response, the device's own changes applied
std::atomic<bool> loaded{false};
bool loading = false;  // the SD copy is being read (a call made during it returns at once)
std::vector<Op> outbox;
uint32_t nextSeq = 1;
uint32_t revision = 0, syncs = 0;
JobPtr job;
size_t sent = 0;          // operations in the running request
bool wanted = false;      // a page asked for the cloud's table
bool unsent = false;      // changes (taps, pushed rows) the cloud's table has not answered yet
uint32_t changedAt = 0;   // millis() of the last such change
uint32_t attemptAt = 0;   // millis() of the last failed attempt, 0 = none
uint32_t takenAt = 0;     // millis() when the table's clock was read
bool fresh = false;       // the table arrived this boot
std::string notice;
std::mutex deltaMutex;
std::vector<std::string> deltas;

JsonObject rowOf(const char* id) {
  for (JsonObject r : doc["rows"].as<JsonArray>())
    if (strcmp(r["id"] | "", id) == 0) return r;
  return JsonObject();
}

// "today" on a row: one of today's tasks. The cloud lists them in `order`.
void markToday() {
  for (JsonVariantConst id : doc["order"].as<JsonArrayConst>()) {
    JsonObject r = rowOf(id | "");
    if (!r.isNull()) r["today"] = true;
  }
}

void readItem(JsonVariantConst v, Item& out) {
  parseRow(v, out);
  out.due = v["due"] | 0u;
  out.start = v["start"] | 0u;
  out.doneAt = v["doneAt"] | 0u;
  out.fromAt = v["fromAt"] | 0u;
  out.planned = v["planned"] | "";
  out.firstStep = v["firstStep"] | "";
  out.from = v["from"] | "";
  out.estimate = static_cast<uint16_t>(std::clamp<int>(v["estimate"] | 0, 0, 65535));
  out.postponed = static_cast<uint8_t>(std::clamp<int>(v["postponed"] | 0, 0, 255));
  out.dueAllDay = v["dueAllDay"] | false;
  out.today = v["today"] | false;
}

// What the cloud does with an operation (bobo-cloud src/lib/planner/item-ops.ts), done here first.
void applyOp(Item& item, const Op& op) {
  const bool closed = item.status == "someday" || item.status == "dropped" || item.status == "done";
  if (op.op == "done") {
    item.status = "done";
    item.doneAt = op.at;
    item.needsReview = false;
  } else if (op.op == "reopen") {
    item.status = "todo";
    item.doneAt = 0;
  } else if (op.op == "doing") {
    item.status = "doing";
    item.startedAt = op.at;
  } else if (op.op == "putDown") {
    if (item.status == "doing") item.status = "todo";
  } else if (op.op == "today" || op.op == "tomorrow") {
    item.today = op.op == "today";
    item.planned = dayKeyAt(op.at, item.today ? 0 : 1);
    if (closed) item.status = "todo";
  } else if (op.op == "someday") {
    item.status = "someday";
    item.planned.clear();
    item.today = false;
  } else if (op.op == "drop") {
    item.status = "dropped";
    item.today = false;
  } else if (op.op == "accept") {
    if (item.needsReview && item.origin == Origin::Ai) item.origin = Origin::Mixed;
    item.needsReview = false;
  } else if (op.op == "dismiss") {
    if (!item.needsReview) return;
    item.needsReview = false;
    item.status = "dropped";
    item.today = false;
  }
  // "step" ticks one step of the item; the row only has the counts, the next table brings them.
}

void applyToTable(const Op& op) {
  JsonObject r = rowOf(op.id.c_str());
  if (r.isNull()) return;
  Item item;
  readItem(r, item);
  applyOp(item, op);
  r["status"] = item.status;
  r["doneAt"] = item.doneAt;
  r["startedAt"] = item.startedAt;
  r["needsReview"] = item.needsReview;
  r["origin"] = item.origin == Origin::Ai ? "ai" : item.origin == Origin::Mixed ? "mixed" : "human";
  r["planned"] = item.planned;
  r["today"] = item.today;
}

void writeOps(JsonArray out, const size_t count) {
  for (size_t i = 0; i < count; ++i) {
    const Op& op = outbox[i];
    JsonObject o = out.add<JsonObject>();
    o["seq"] = op.seq;
    o["id"] = op.id;
    o["op"] = op.op;
    if (op.index >= 0) o["index"] = op.index;
    o["at"] = op.at;
  }
}

void saveOutbox() {
  JsonDocument box(psramJson());
  box["seq"] = nextSeq;
  writeOps(box["ops"].to<JsonArray>(), outbox.size());
  saveCache(kOutboxCache, box);
}

void ensureLoaded() {
  if (loaded.load(std::memory_order_acquire)) return;
  RenderLock lock;
  if (loaded.load(std::memory_order_relaxed) || loading) return;
  loading = true;
  if (!loadCache(kTableCache, doc)) doc.clear();
  markToday();
  JsonDocument box(psramJson());
  if (loadCache(kOutboxCache, box)) {
    nextSeq = std::max<uint32_t>(1, box["seq"] | 1u);
    for (JsonVariantConst o : box["ops"].as<JsonArrayConst>())
      outbox.push_back({o["seq"] | 0u, o["id"] | "", o["op"] | "", o["index"] | -1, o["at"] | 0u});
  }
  for (const Op& op : outbox) applyToTable(op);
  // What a restart left unsent goes out with the next request.
  unsent = !outbox.empty();
  changedAt = bobo::time::millis();
  loading = false;
  loaded.store(true, std::memory_order_release);
}

// Rows a voice chat changed: replace or add them. The next table from the cloud puts them in order.
void upsert(const std::string& text) {
  JsonDocument pushed(psramJson());
  if (deserializeJson(pushed, text)) return;
  if (!doc["rows"].is<JsonArray>()) doc["rows"].to<JsonArray>();
  const char* day = doc["day"] | "";
  for (JsonObjectConst row : pushed.as<JsonArrayConst>()) {
    const char* id = row["id"] | "";
    if (!id[0]) continue;
    JsonObject r = rowOf(id);
    const bool wasToday = !r.isNull() && (r["today"] | false);
    if (r.isNull()) r = doc["rows"].as<JsonArray>().add<JsonObject>();
    r.set(row);
    const char* kind = row["kind"] | "";
    r["today"] = wasToday || (strcmp(kind, "task") == 0 && day[0] && strcmp(row["planned"] | "", day) == 0);
  }
}

void startSync() {
  sent = std::min(outbox.size(), kBatch);
  JsonDocument body(psramJson());
  writeOps(body["ops"].to<JsonArray>(), sent);
  std::string text;
  serializeJson(body, text);
  job = start("POST", "sync", std::move(text), kTableCache);
  // Admission can be busy for a moment; the next pass asks again.
  if (job) wanted = false;
}

void finishSync() {
  const JobPtr done = std::move(job);
  const size_t count = std::min(sent, outbox.size());
  sent = 0;
  if (!done->ok()) {
    attemptAt = std::max<uint32_t>(1, bobo::time::millis());
    if (done->status == 400 && count) {
      // The cloud cannot read these operations; sending them again changes nothing.
      LOG_ERR("PLAN", "sync refused %u operations", static_cast<unsigned>(count));
      outbox.erase(outbox.begin(), outbox.begin() + count);
      saveOutbox();
    }
    return;
  }
  attemptAt = 0;
  for (JsonVariantConst r : done->doc["results"].as<JsonArrayConst>()) {
    const char* message = r["message"] | "";
    if (!(r["ok"] | true) && message[0]) notice = message;
  }
  if (count) {
    outbox.erase(outbox.begin(), outbox.begin() + count);
    saveOutbox();
  }
  if (!doc.set(done->doc.as<JsonVariantConst>())) {
    LOG_ERR("PLAN", "OOM: table copy");
    doc.clear();
  }
  doc.remove("results");
  takenAt = bobo::time::millis();
  fresh = true;
  markToday();
  // Taps made while the request ran are newer than this table.
  for (const Op& op : outbox) applyToTable(op);
  unsent = !outbox.empty();
  changedAt = bobo::time::millis();
  ++revision;
  ++syncs;
}

}  // namespace

bool tableValid() {
  ensureLoaded();
  return doc["rows"].is<JsonArrayConst>();
}

std::string tableDay() {
  ensureLoaded();
  return doc["day"] | "";
}

void forEachItem(const std::function<bool(const Item&)>& visit) {
  ensureLoaded();
  Item item;
  for (JsonVariantConst r : doc["rows"].as<JsonArrayConst>()) {
    readItem(r, item);
    if (!visit(item)) return;
  }
}

bool findItem(const std::string& id, Item& out) {
  ensureLoaded();
  const JsonObject r = rowOf(id.c_str());
  if (r.isNull()) return false;
  readItem(r, out);
  return true;
}

uint32_t tableRevision() { return revision; }
uint32_t tableSyncs() { return syncs; }

void act(const std::string& id, const char* op, const int index) {
  if (id.empty() || !op) return;
  RenderLock lock;
  ensureLoaded();
  outbox.push_back({nextSeq++, id, op, index, clockNow()});
  saveOutbox();
  applyToTable(outbox.back());
  unsent = true;
  changedAt = bobo::time::millis();
  ++revision;
}

size_t pendingOps() {
  ensureLoaded();
  return outbox.size();
}

bool overlay(Row& row, std::string* planned) {
  ensureLoaded();
  bool touched = false;
  Item item;
  for (const Op& op : outbox) {
    if (op.id != row.id) continue;
    if (!touched) static_cast<Row&>(item) = row;
    applyOp(item, op);
    touched = true;
  }
  if (!touched) return false;
  if (planned) *planned = item.planned;
  row.status = item.status;
  row.needsReview = item.needsReview;
  row.startedAt = item.startedAt;
  row.origin = item.origin;
  return true;
}

bool stepToggled(const std::string& id, const int index) {
  ensureLoaded();
  bool toggled = false;
  for (const Op& op : outbox)
    if (op.index == index && op.op == "step" && op.id == id) toggled = !toggled;
  return toggled;
}

std::string takeNotice() {
  std::string out;
  out.swap(notice);
  return out;
}

void pushDelta(const JsonArrayConst upsert) {
  std::string text;
  serializeJson(upsert, text);
  if (text.size() < 3) return;
  std::lock_guard<std::mutex> lock(deltaMutex);
  deltas.push_back(std::move(text));
}

void requestSync() {
  wanted = true;
  attemptAt = 0;
}

uint32_t tableAge() { return fresh ? (bobo::time::millis() - takenAt) / 1000 : UINT32_MAX; }

void tableLoop() {
  // A2-2: BoBo's questions and the device's replies ride the same windows (agent/Secretary.h).
  agent::secretary::loop();
  // A page is drawing from the table: its changes wait for a pass between frames.
  RenderLock lock(RenderLock::Mode::Try);
  if (!lock.ownsLock()) return;
  std::vector<std::string> pushed;
  {
    std::lock_guard<std::mutex> lock(deltaMutex);
    pushed.swap(deltas);
  }
  if (!pushed.empty()) {
    ensureLoaded();
    for (const auto& text : pushed) upsert(text);
    unsent = true;
    changedAt = bobo::time::millis();
    ++revision;
  }
  if (job) {
    if (job->done.load()) finishSync();
    return;
  }
  if (!loaded.load(std::memory_order_relaxed) || !(wanted || unsent) || !accountBound()) return;
  const uint32_t now = bobo::time::millis();
  if (!wanted && now - changedAt < kQuietMs) return;
  if (attemptAt && now - attemptAt < (bobo::net::online() ? kRetryOnlineMs : kRetryMs)) return;
  // A voice chat holds its own TLS session; the table waits until it has ended.
  if (voice::assistant().running()) return;
  startSync();
}

uint32_t clockNow() {
  if (const uint32_t now = TimeUtils::getCurrentValidTimestamp()) return now;
  ensureLoaded();
  const uint32_t base = doc["now"] | 0u;
  return base ? base + (bobo::time::millis() - takenAt) / 1000 : 0;
}

std::string dayKeyAt(const uint32_t at, const int days) {
  ensureLoaded();
  const uint32_t startHour = static_cast<uint32_t>(std::clamp<int>(doc["dayStart"] | 4, 0, 23));
  std::tm t{};
  if (TimeUtils::isClockValid(at) && TimeUtils::getLocalDateTime(at - startHour * 3600, t))
    return formatDate(addDays(Date{t.tm_year + 1900, t.tm_mon + 1, t.tm_mday}, days));
  Date day;
  return parseDate(doc["day"] | "", day) ? formatDate(addDays(day, days)) : std::string();
}

std::string dayKey(const int days) { return dayKeyAt(clockNow(), days); }

}  // namespace planner
