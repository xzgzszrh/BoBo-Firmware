#pragma once

#include <ArduinoJson.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "util/PsramJson.h"

class GfxRenderer;

// BoBo 规划 on the device: 事项, reminder cards, 手账, 记忆 and 胶囊仓 live in
// BoBo Cloud (/api/device/v1/planner/*, bobo-cloud docs/API.md "设备端规划").
// Requests share one bounded worker; responses the
// screens show first (the Today overview, the task lists) are also kept on the
// SD card so the home page and the sleep screen draw without a network.
namespace planner {

// Who wrote an item: the user, BoBo, or both ("human" | "ai" | "mixed").
enum class Origin : uint8_t { Human, Ai, Mixed };

// One task or event as the cloud formats it (all texts ready to draw).
// `meta` is the cloud's second line (when · where · steps); `job` rows are
// what BoBo does by itself (早报 / 晚报 in the day view: id "brief:…", not an
// item, `text` is the delivered brief).
struct Row {
  std::string id, title, when, step, time, status, meta, text;
  uint8_t star = 1;
  bool event = false;
  bool job = false;
  // The indicator lamp: flagged important, or star >= 4.
  bool important = false;
  uint8_t stepsDone = 0, stepsTotal = 0;
  // Epoch seconds the item entered "doing" (the focus row), 0 when unknown.
  uint32_t startedAt = 0;
  Origin origin = Origin::Human;
  // A BoBo proposal waiting for the user's yes (等你确认).
  bool needsReview = false;
  // A2-2: a conversation with BoBo on this item: "me" (BoBo asked, 待你回复), "ai"
  // (BoBo is on it) or empty; `summary` is BoBo's latest line. Older clouds send neither.
  std::string turn, summary;
  bool done() const { return status == "done"; }
};
void parseRow(JsonVariantConst v, Row& out);

struct Option {
  std::string key, label;
};

// A due reminder card and the choices the device can act on.
struct Card {
  std::string id, title, when, step, note;
  uint8_t star = 1;
  std::vector<Option> options;
};

struct Upcoming {
  std::string day, title;
  int more = 0;
};

// A2-2: BoBo asks the user about a capsule (today's `asks`, newest first, at most
// kMaxAsks). Today's time list shows it as an event (BoBo 胶囊请求您的回答 + the
// question) that opens the item's conversation (SecretaryThreadActivity), where
// a choice answers message `messageId`. `time` is "HH:MM" or a short date, `at`
// ISO time. Older clouds send none.
constexpr size_t kMaxAsks = 3;
constexpr size_t kMaxAskChoices = 4;
struct Ask {
  std::string id, title, question, time, at;
  uint64_t messageId = 0;
  std::vector<Option> choices;  // key: the choice id ("1".."4")
};

// The Today overview drawn under the books on the 最近阅读 page.
// The day's progress cells from the cloud (levels: 0 nothing, 1 did something,
// 2 deep focus), counted from the planner day's start hour.
constexpr int kHeatMaxSlots = 96;
struct Heat {
  bool valid = false;
  // Hourly view: 24 cells, each the highest level of the slots in that hour;
  // `now` is the current hour's cell.
  int now = 0;
  uint8_t levels[24] = {};
  // The cloud's own resolution: slotCount cells of slotMinutes (60 when the
  // cloud does not say) from startHour (0 when absent); nowSlot is the current one.
  int startHour = 0;
  int slotMinutes = 60;
  int slotCount = 0;
  int nowSlot = 0;
  uint8_t slots[kHeatMaxSlots] = {};
};

// BoBo's short note for the day and the few tasks it picked (at most kBriefItems).
constexpr size_t kBriefItems = 3;
struct BriefItem {
  std::string id, title;
};
struct Brief {
  enum class Kind : uint8_t { Morning, Day, Evening };
  bool valid = false;
  Kind kind = Kind::Day;
  std::string text, day, generatedAt;
  std::vector<BriefItem> items;
};

// The next event later today. minutes: the wait at the snapshot's ts, -1 unknown.
struct NextEvent {
  bool valid = false;
  std::string id, title, time, where;
  int minutes = -1;
};

// Focus time and items completed today.
struct FocusStats {
  bool valid = false;
  int minutes = 0, done = 0;
};

// Only `day` is required; absent fields keep their defaults (valid = false,
// capsulesToday = -1), so older responses still parse.
struct Today {
  bool valid = false;
  std::string day, label, greeting, clock;
  uint32_t ts = 0;  // server time of the snapshot, epoch seconds
  int tasks = 0, events = 0, done = 0, inbox = 0;
  bool hasFocus = false;
  Row focus;
  std::vector<Row> eventRows, taskRows;
  // What BoBo does by itself today (早报 / 午间 / 晚报, the cloud's `jobRows`):
  // job rows (origin ai), not items, never in the counts.
  std::vector<Row> jobRows;
  std::vector<Card> cards;
  // BoBo's open questions (A2-2) and how many there are in all (`counts.asks`).
  std::vector<Ask> asks;
  int askCount = 0;
  std::vector<Upcoming> upcoming;
  std::string diaryDay, diaryText;
  Heat heat;
  Brief brief;
  NextEvent nextEvent;
  FocusStats focusStats;
  int capsulesToday = -1;  // captures made in the planner day
};
bool parseToday(JsonVariantConst v, Today& out);

// SD cache: /.bobo/planner/<name>.json, the last successful response.
std::string cachePath(const char* name);
bool loadCache(const char* name, JsonDocument& out);
// Writes the file through a staging copy, so a reader never sees half of it.
void saveCache(const std::string& name, const JsonDocument& doc);
bool loadToday(Today& out);
constexpr const char* kTodayCache = "today";

// A response is immutable after done. Multiple consumers may share a GET.
struct Job {
  enum class Kind : uint8_t { Request, Upload };
  std::string path, body;
  char method[8] = {};
  char cacheName[48] = {};
  // Upload jobs (startUpload): the SD file sent as the body and its capture headers. A recording
  // that adds to a capsule carries the capsule's id in its name (ai/CapsuleRecorder.h): 86 bytes.
  Kind kind = Kind::Request;
  char file[96] = {};
  char captureId[65] = {};
  uint64_t startedAtMs = 0;
  uint32_t durationMs = 0;
  std::atomic<bool> done{false};
  std::atomic<bool> cancelled{false};
  bool offline = false;
  int status = 0;
  JsonDocument doc{psramJson()};
  bool ok() const { return done.load() && status == 200; }
  std::string errorText() const;
};

// Intrusive references to a fixed pool: no fallible shared_ptr control block.
// Last consumer release drops queued GETs and cooperatively cancels running
// GET waits. Accepted POSTs always finish, even when the page has gone away.
class JobPtr {
 public:
  JobPtr() = default;
  JobPtr(const JobPtr& other);
  JobPtr(JobPtr&& other) noexcept;
  JobPtr& operator=(const JobPtr& other);
  JobPtr& operator=(JobPtr&& other) noexcept;
  ~JobPtr();
  void reset();
  explicit operator bool() const { return job_ != nullptr; }
  const Job* operator->() const { return job_; }

 private:
  explicit JobPtr(Job* job) : job_(job) {}
  Job* job_ = nullptr;
  friend JobPtr start(const char*, std::string, std::string, const char*);
  friend JobPtr startUpload(const char*, const char*, uint64_t, uint32_t);
};

constexpr size_t kJobCapacity = 6;  // running + queued + unconsumed results
// FIFO on one lazy, reusable 12 KB internal-stack worker. Identical GETs may
// share work, but never across an admitted mutation. Empty means admission is
// busy/unavailable; GET consumers should retry later, not spin or spawn tasks.
JobPtr start(const char* method, std::string path, std::string body = {}, const char* cacheName = nullptr);

// POST capture-audio with the SD file `file` streamed as the body
// (bobocloud::plannerUpload); same admission, FIFO and Wi-Fi wait as start(),
// and a mutation barrier for shared GETs. No heap use. Empty when admission is
// busy or a string does not fit.
JobPtr startUpload(const char* file, const char* captureId, uint64_t startedAtMs, uint32_t durationMs);
// Stops an upload: a queued one finishes at once (status -1), a running one at
// its next body chunk. Requests are not affected.
void cancelUpload(const JobPtr& job);
// Nothing queued or running (finished results waiting for their pages do not count).
bool idle();

// True when the device is bound to a BoBo account (cached; no network).
bool accountBound();

}  // namespace planner
