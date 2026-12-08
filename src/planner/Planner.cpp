#include "Planner.h"

#include <bobo/storage.h>
#include <I18n.h>
#include <Logging.h>
#include <SdPaths.h>
#include <bobo/mem.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <new>
#include <utility>

#include "CrossPointSettings.h"
#include <bobo/net.h>
#include "network/BoBoCloud.h"
#include <bobo/os.h>
#include <bobo/time.h>
namespace planner {
namespace {

constexpr const char* kCacheDir = sdpaths::kPlannerDir;
constexpr size_t kCacheCap = 96 * 1024;
constexpr uint32_t kWorkerStack = 12 * 1024;  // TLS, like the cloud app worker
constexpr uint32_t kWifiWaitMs = 15000;

enum class SlotState : uint8_t { Free, Queued, Running, Finished };
enum class WorkerPhase : uint8_t { Idle, Wifi, Request, Cache };
struct Slot {
  Job job;
  size_t consumers = 0;
  uint64_t epoch = 0;
  SlotState state = SlotState::Free;
};
// Fixed job metadata avoids fallible control blocks and bounds admission before
// any task allocation. JSON response pools remain in psramJson().
Slot slots[kJobCapacity];
Slot* queue[kJobCapacity] = {};
size_t queued = 0;
uint64_t mutationEpoch = 0;
std::mutex jobsMutex;
bobo::os::TaskHandle worker = nullptr;
std::atomic<WorkerPhase> workerPhase{WorkerPhase::Idle};
static_assert(sizeof(slots) + sizeof(queue) < 4096);

void diagnose(const char* reason) {
  constexpr uint32_t caps = bobo::mem::Internal | bobo::mem::Byte;
  size_t used = 0;
  for (const auto& slot : slots) used += slot.state != SlotState::Free;
  LOG_ERR("PLAN", "%s: internal8=%u largest=%u min=%u slots=%u queued=%u worker=%d phase=%u tasks=%u", reason,
          static_cast<unsigned>(bobo::mem::free_size(caps)),
          static_cast<unsigned>(bobo::mem::largest_free_block(caps)),
          static_cast<unsigned>(bobo::mem::min_free_size(caps)), static_cast<unsigned>(used),
          static_cast<unsigned>(queued), worker != nullptr, static_cast<unsigned>(workerPhase.load()),
          static_cast<unsigned>(uxTaskGetNumberOfTasks()));
}

bool isGet(const Job& job) { return strcmp(job.method, "GET") == 0; }

Slot& slotFor(const Job* job) {
  // Only JobPtr instances created by start() can reach this function.
  for (auto& slot : slots)
    if (&slot.job == job) return slot;
  return slots[0];
}

void clearSlot(Slot& slot) {
  slot.job.doc.clear();
  std::string().swap(slot.job.path);
  std::string().swap(slot.job.body);
  slot.job.kind = Job::Kind::Request;
  slot.job.file[0] = 0;
  slot.job.captureId[0] = 0;
  slot.job.startedAtMs = 0;
  slot.job.durationMs = 0;
  slot.job.done.store(false);
  slot.job.cancelled.store(false);
  slot.job.offline = false;
  slot.job.status = 0;
  slot.consumers = 0;
  slot.state = SlotState::Free;
}

void removeQueued(Slot* slot) {
  for (size_t i = 0; i < queued; ++i) {
    if (queue[i] != slot) continue;
    for (size_t j = i + 1; j < queued; ++j) queue[j - 1] = queue[j];
    --queued;
    return;
  }
}

void retain(Job* job) {
  if (!job) return;
  std::lock_guard<std::mutex> lock(jobsMutex);
  ++slotFor(job).consumers;
}

void release(Job* job) {
  if (!job) return;
  std::lock_guard<std::mutex> lock(jobsMutex);
  Slot& slot = slotFor(job);
  if (--slot.consumers) return;
  if (slot.state == SlotState::Finished) {
    clearSlot(slot);
  } else if (isGet(*job)) {
    if (slot.state == SlotState::Queued) {
      removeQueued(&slot);
      clearSlot(slot);
    } else {
      job->cancelled.store(true);
    }
  }
}

void runJob(Job& job, bobo::net::Lease& wifi) {
  workerPhase.store(WorkerPhase::Wifi);
  const bool online = wifi.wait(kWifiWaitMs, &job.cancelled);
  if (job.cancelled.load()) return;
  if (!online) {
    job.offline = true;
    return;
  }
  workerPhase.store(WorkerPhase::Request);
  if (job.kind == Job::Kind::Upload) {
    job.status =
        bobocloud::plannerUpload(job.file, job.captureId, job.startedAtMs, job.durationMs, job.doc, &job.cancelled);
    return;
  }
  job.status = bobocloud::plannerRequest(job.method, job.path, job.body, job.doc, &job.cancelled);
  if (job.status == 200 && job.cacheName[0] && !job.cancelled.load()) {
    workerPhase.store(WorkerPhase::Cache);
    saveCache(job.cacheName, job.doc);
  }
}

void run(void*) {
  // One lease spans the entire batch, not the lifetime of any UI page. The task ends with
  // its queue (its 12 KB stack is internal RAM); start() makes a new one.
  bobo::net::Lease wifi;
  for (;;) {
    Slot* slot;
    {
      std::lock_guard<std::mutex> lock(jobsMutex);
      if (!queued) {
        worker = nullptr;
        break;
      }
      slot = queue[0];
      removeQueued(slot);
      slot->state = SlotState::Running;
    }
    runJob(slot->job, wifi);
    {
      std::lock_guard<std::mutex> lock(jobsMutex);
      if (slot->consumers) {
        slot->state = SlotState::Finished;
        slot->job.done.store(true);
      } else {
        clearSlot(*slot);
      }
    }
    workerPhase.store(WorkerPhase::Idle);
  }
  wifi.release();  // vTaskDelete() never returns to run the destructor
  bobo::os::task_exit();
}

void busyLocked() {
  static uint32_t lastBusyLog = 0;
  if (!lastBusyLog || bobo::time::millis() - lastBusyLog >= 5000) {
    diagnose("admission busy");
    lastBusyLog = bobo::time::millis();
  }
}

// A worker that cannot start (its stack is internal RAM: on SiFli 28 KB free in pieces of at most 5.8 KB was seen)
// is not tried again for 2, 4, 8 s, then 30 s - before, a caller polling every second (the capsule queue) retried
// and logged on every pass for as long as the memory stayed split.
uint32_t workerRetryAt = 0;
uint32_t workerFailures = 0;

bool workerLocked() {
  if (worker) return true;
  const uint32_t now = bobo::time::millis();
  if (workerFailures && static_cast<int32_t>(now - workerRetryAt) < 0) return false;
  if (bobo::os::spawn({"planner", kWorkerStack, 1, bobo::os::Core::Background}, run, nullptr, &worker)) {
    workerFailures = 0;
    return true;
  }
  worker = nullptr;
  ++workerFailures;
  workerRetryAt = now + (workerFailures < 4 ? 1000u << workerFailures : 30000u);
  if (workerFailures <= 3 || workerFailures % 20 == 0) diagnose("worker allocation failed (stack/TCB)");
  return false;
}

void publishLocked(Slot& slot) {
  slot.consumers = 1;
  slot.state = SlotState::Queued;
  queue[queued++] = &slot;
}

std::string text(JsonVariantConst v) { return v | ""; }

Origin origin(const char* value) {
  if (strcmp(value, "ai") == 0) return Origin::Ai;
  if (strcmp(value, "mixed") == 0) return Origin::Mixed;
  return Origin::Human;
}

// `levels` are slots of `slotMinutes` (60 when absent: the original 24 hour
// cells) from the day's start; a slot length that does not divide the hour, an
// overlong day or a `now` outside the slots leaves the heat invalid.
void parseHeat(JsonVariantConst v, Heat& out) {
  if (!v.is<JsonObjectConst>()) return;
  const int slotMinutes = v["slotMinutes"] | 60;
  if (slotMinutes <= 0 || slotMinutes > 60 || 60 % slotMinutes != 0) return;
  const JsonArrayConst levels = v["levels"].as<JsonArrayConst>();
  const int count = static_cast<int>(levels.size());
  if (count == 0 || count > kHeatMaxSlots || count * slotMinutes > 24 * 60) return;
  const int now = v["now"] | 0;
  if (now < 0 || now >= count) return;
  int i = 0;
  for (JsonVariantConst level : levels) out.slots[i++] = static_cast<uint8_t>(std::clamp<int>(level | 0, 0, 2));
  const int perHour = 60 / slotMinutes;
  for (i = 0; i < count; ++i) out.levels[i / perHour] = std::max(out.levels[i / perHour], out.slots[i]);
  const int startHour = v["startHour"] | 0;
  out.startHour = startHour >= 0 && startHour < 24 ? startHour : 0;
  out.slotMinutes = slotMinutes;
  out.slotCount = count;
  out.nowSlot = now;
  out.now = now / perHour;
  out.valid = true;
}

void parseBrief(JsonVariantConst v, Brief& out) {
  if (!v.is<JsonObjectConst>()) return;
  const char* kind = v["kind"] | "";
  out.kind = strcmp(kind, "morning") == 0   ? Brief::Kind::Morning
             : strcmp(kind, "evening") == 0 ? Brief::Kind::Evening
                                            : Brief::Kind::Day;
  out.text = text(v["text"]);
  out.day = text(v["day"]);
  out.generatedAt = text(v["generatedAt"]);
  const JsonArrayConst items = v["items"].as<JsonArrayConst>();
  out.items.reserve(std::min(items.size(), kBriefItems));
  for (JsonVariantConst item : items) {
    if (out.items.size() == kBriefItems) break;
    const char* title = item["title"] | "";
    if (title[0]) out.items.push_back({text(item["id"]), title});
  }
  out.valid = !out.text.empty() || !out.items.empty();
}

void parseNextEvent(JsonVariantConst v, NextEvent& out) {
  if (!v.is<JsonObjectConst>()) return;
  out.id = text(v["id"]);
  out.title = text(v["title"]);
  out.time = text(v["time"]);
  out.where = text(v["where"]);
  out.minutes = std::max(-1, v["minutes"].is<int>() ? v["minutes"].as<int>() : -1);
  out.valid = !out.title.empty();
}

}  // namespace

void parseRow(JsonVariantConst v, Row& out) {
  out.id = text(v["id"]);
  out.title = text(v["title"]);
  out.when = text(v["when"]);
  out.step = text(v["step"]);
  out.time = text(v["time"]);
  out.status = text(v["status"]);
  out.meta = text(v["meta"]);
  out.star = static_cast<uint8_t>(std::clamp<int>(v["star"] | 1, 1, 5));
  const char* kind = v["kind"] | "";
  out.event = strcmp(kind, "event") == 0 || (v["event"] | false);
  out.job = strcmp(kind, "job") == 0;
  out.text = out.job ? text(v["text"]) : std::string();
  out.important = (v["important"] | false) || out.star >= 4;
  out.stepsDone = static_cast<uint8_t>(v["steps"][0] | 0);
  out.stepsTotal = static_cast<uint8_t>(v["steps"][1] | 0);
  out.startedAt = v["startedAt"] | 0u;
  out.origin = origin(v["origin"] | "");
  out.needsReview = v["needsReview"] | false;
  out.turn = text(v["turn"]);  // A2-2
  out.summary = text(v["summary"]);
}

bool parseToday(JsonVariantConst v, Today& out) {
  // Reset in place: `out = Today{}` would put a whole Today temporary on the
  // caller's (main loop) stack.
  out.~Today();
  new (&out) Today();
  if (!v["day"].is<const char*>()) return false;
  out.day = text(v["day"]);
  out.label = text(v["label"]);
  out.greeting = text(v["greeting"]);
  out.clock = text(v["clock"]);
  out.ts = v["ts"] | 0u;
  out.tasks = v["counts"]["tasks"] | 0;
  out.events = v["counts"]["events"] | 0;
  out.done = v["counts"]["done"] | 0;
  out.inbox = v["counts"]["inbox"] | 0;
  parseHeat(v["heat"], out.heat);
  parseBrief(v["brief"], out.brief);
  parseNextEvent(v["nextEvent"], out.nextEvent);
  if (v["focusStats"].is<JsonObjectConst>()) {
    out.focusStats.minutes = std::max(0, v["focusStats"]["minutes"] | 0);
    out.focusStats.done = std::max(0, v["focusStats"]["done"] | 0);
    out.focusStats.valid = true;
  }
  if (v["capsules"]["today"].is<int>()) out.capsulesToday = std::max(0, v["capsules"]["today"].as<int>());
  if (v["focus"].is<JsonObjectConst>()) {
    out.hasFocus = true;
    parseRow(v["focus"], out.focus);
  }
  for (JsonVariantConst r : v["events"].as<JsonArrayConst>()) parseRow(r, out.eventRows.emplace_back());
  for (JsonVariantConst r : v["tasks"].as<JsonArrayConst>()) parseRow(r, out.taskRows.emplace_back());
  // BoBo's own jobs come in their own array (older clouds put none anywhere).
  for (JsonVariantConst r : v["jobRows"].as<JsonArrayConst>()) {
    Row& job = out.jobRows.emplace_back();
    parseRow(r, job);
    job.job = true;
    job.event = false;
    job.needsReview = false;
    job.origin = Origin::Ai;
    job.text = text(r["text"]);
  }
  for (JsonVariantConst c : v["cards"].as<JsonArrayConst>()) {
    Card& card = out.cards.emplace_back();
    card.id = text(c["id"]);
    card.title = text(c["title"]);
    card.when = text(c["when"]);
    card.step = text(c["step"]);
    card.note = text(c["note"]);
    card.star = static_cast<uint8_t>(std::clamp<int>(c["star"] | 1, 1, 5));
    for (JsonVariantConst o : c["options"].as<JsonArrayConst>())
      card.options.push_back({text(o["key"]), text(o["label"])});
  }
  // A2-2: BoBo's questions; one without an item id cannot be opened.
  const JsonArrayConst asks = v["asks"].as<JsonArrayConst>();
  out.asks.reserve(std::min(asks.size(), kMaxAsks));
  for (JsonVariantConst a : asks) {
    if (out.asks.size() == kMaxAsks) break;
    if (!(a["id"] | "")[0]) continue;
    Ask& ask = out.asks.emplace_back();
    ask.id = text(a["id"]);
    ask.title = text(a["title"]);
    ask.question = text(a["question"]);
    ask.time = text(a["time"]);
    ask.at = text(a["at"]);
    const JsonVariantConst message = a["messageId"];
    ask.messageId = message.is<const char*>() ? strtoull(message.as<const char*>(), nullptr, 10)
                                              : message | static_cast<uint64_t>(0);
    const JsonArrayConst choices = a["choices"].as<JsonArrayConst>();
    ask.choices.reserve(std::min(choices.size(), kMaxAskChoices));
    for (JsonVariantConst c : choices) {
      if (ask.choices.size() == kMaxAskChoices) break;
      ask.choices.push_back({text(c["id"]), text(c["label"])});
    }
  }
  out.askCount = std::max<int>(v["counts"]["asks"] | 0, static_cast<int>(out.asks.size()));
  for (JsonVariantConst u : v["upcoming"].as<JsonArrayConst>())
    out.upcoming.push_back({text(u["day"]), text(u["title"]), u["more"] | 0});
  out.diaryDay = text(v["diary"]["day"]);
  out.diaryText = text(v["diary"]["text"]);
  out.valid = true;
  return true;
}

std::string cachePath(const char* name) { return std::string(kCacheDir) + "/" + name + ".json"; }

bool loadCache(const char* name, JsonDocument& out) {
  std::string data;
  if (!bobo::storage::exists(cachePath(name).c_str()) || !bobo::storage::readFileToString("PLAN", cachePath(name), kCacheCap, data))
    return false;
  out.clear();
  if (deserializeJson(out, data, DeserializationOption::NestingLimit(16))) {
    LOG_ERR("PLAN", "%s cache is not valid JSON", name);
    return false;
  }
  return true;
}

void saveCache(const std::string& name, const JsonDocument& doc) {
  if (!bobo::storage::ensureDirectoryExists(kCacheDir)) return;
  const std::string path = cachePath(name.c_str());
  const std::string staging = path + ".tmp";
  {
    bobo::storage::File file;
    if (!bobo::storage::openFileForWrite("PLAN", staging, file)) return;
    serializeJson(doc, file);
  }
  if (!bobo::storage::replaceFile(staging.c_str(), path.c_str())) bobo::storage::remove(staging.c_str());
}

bool loadToday(Today& out) {
  JsonDocument doc(psramJson());
  return loadCache(kTodayCache, doc) && parseToday(doc.as<JsonVariantConst>(), out);
}

std::string Job::errorText() const {
  if (offline) return tr(STR_PLANNER_OFFLINE);
  if (status == 403) return tr(STR_PLANNER_NOT_BOUND);
  const char* message = doc["message"] | "";
  // 400 invalid and 409 conflict ("这件事已经不用了。") carry a line to show as is.
  if ((status == 400 || status == 409) && message[0]) return message;
  if (status == 429) return tr(STR_PLANNER_BUSY);
  return tr(STR_PLANNER_FAILED);
}

JobPtr::JobPtr(const JobPtr& other) : job_(other.job_) { retain(job_); }
JobPtr::JobPtr(JobPtr&& other) noexcept : job_(std::exchange(other.job_, nullptr)) {}
JobPtr& JobPtr::operator=(const JobPtr& other) {
  if (this != &other) {
    retain(other.job_);
    reset();
    job_ = other.job_;
  }
  return *this;
}
JobPtr& JobPtr::operator=(JobPtr&& other) noexcept {
  if (this != &other) {
    reset();
    job_ = std::exchange(other.job_, nullptr);
  }
  return *this;
}
JobPtr::~JobPtr() { reset(); }
void JobPtr::reset() { release(std::exchange(job_, nullptr)); }

JobPtr start(const char* method, std::string path, std::string body, const char* cacheName) {
  // Changes come from a tap (done, start, put down): they may resume a paused Wi-Fi search.
  if (strcmp(method, "GET") != 0) bobo::net::noteUserRequest();
  std::lock_guard<std::mutex> lock(jobsMutex);
  if (!method || strlen(method) >= sizeof(Job::method) || (cacheName && strlen(cacheName) >= sizeof(Job::cacheName))) {
    diagnose("invalid request metadata");
    return {};
  }
  const bool get = strcmp(method, "GET") == 0;
  const char* cache = cacheName ? cacheName : "";
  Slot* free = nullptr;
  for (auto& slot : slots) {
    if (slot.state == SlotState::Free) {
      if (!free) free = &slot;
    } else if (get && (slot.state == SlotState::Queued || slot.state == SlotState::Running) &&
               slot.epoch == mutationEpoch && isGet(slot.job) && !slot.job.cancelled.load() && slot.job.path == path &&
               slot.job.body == body && strcmp(slot.job.cacheName, cache) == 0) {
      ++slot.consumers;
      return JobPtr(&slot.job);
    }
  }
  if (!free) {
    busyLocked();
    return {};
  }
  if (!workerLocked()) return {};  // No slot, request or Wi-Fi ownership was published.
  if (!get) ++mutationEpoch;
  free->epoch = mutationEpoch;
  free->job.path = std::move(path);
  free->job.body = std::move(body);
  strcpy(free->job.method, method);
  strcpy(free->job.cacheName, cache);
  publishLocked(*free);
  return JobPtr(&free->job);
}

JobPtr startUpload(const char* file, const char* captureId, const uint64_t startedAtMs, const uint32_t durationMs) {
  std::lock_guard<std::mutex> lock(jobsMutex);
  if (!file || !captureId || strlen(file) >= sizeof(Job::file) || strlen(captureId) >= sizeof(Job::captureId)) {
    diagnose("invalid upload metadata");
    return {};
  }
  Slot* free = nullptr;
  for (auto& slot : slots) {
    if (slot.state == SlotState::Free) {
      free = &slot;
      break;
    }
  }
  if (!free) {
    busyLocked();
    return {};
  }
  if (!workerLocked()) return {};
  free->epoch = ++mutationEpoch;
  Job& job = free->job;
  job.kind = Job::Kind::Upload;
  strcpy(job.method, "POST");
  job.cacheName[0] = 0;
  strcpy(job.file, file);
  strcpy(job.captureId, captureId);
  job.startedAtMs = startedAtMs;
  job.durationMs = durationMs;
  publishLocked(*free);
  return JobPtr(&free->job);
}

void cancelUpload(const JobPtr& job) {
  if (!job) return;
  std::lock_guard<std::mutex> lock(jobsMutex);
  Slot& slot = slotFor(job.operator->());
  if (slot.job.kind != Job::Kind::Upload || slot.state == SlotState::Finished) return;
  slot.job.cancelled.store(true);
  if (slot.state != SlotState::Queued) return;
  removeQueued(&slot);
  slot.job.status = -1;
  slot.state = SlotState::Finished;
  slot.job.done.store(true);
}

bool idle() {
  std::lock_guard<std::mutex> lock(jobsMutex);
  if (queued) return false;
  for (const auto& slot : slots)
    if (slot.state == SlotState::Running) return false;
  return true;
}

bool accountBound() { return bobocloud::status().bound; }

}  // namespace planner
