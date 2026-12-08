#pragma once

#include <ArduinoJson.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// The check-in's install_app task (bobo-cloud device tasks): an app the cloud agent made for
// the bound account, installed from the store's 我的应用 ("mine") list. The JSON, the checks
// and the queue only, free of the network, the SD card and I18n so test/install_task compiles
// it as it is. The device side is InstallTaskRunner.h.

// BoBoLite (BOBO_LITE, the no-PSRAM E39P1 envs) has no store and runs no installed apps
// (AppRegistry.cpp): install_app stays "unsupported by this firmware" there.
#if defined(BOBO_LITE) && BOBO_LITE
#define BOBO_INSTALL_TASK 0
#else
#define BOBO_INSTALL_TASK 1
#endif

namespace apps::installtask {

struct InstallTask {
  std::string taskId;
  std::string appId;    // the cloud's apps.id (a UUID, lowercased): only for the logs and older tasks
  std::string slug;     // app.json id: the app's id in the store catalog (StoreApp::id) and on the card
  std::string version;  // dotted; empty = what the catalog has
  std::string name;     // payload "name" when the cloud sends one, else empty
  std::string changelog;
  bool mine = false;    // payload "mine": from the account's own uploads (我的应用)
  // The catalog / registry id to install: the slug (cloud docs/API.md: find `slug` in the catalog's
  // `mine`), the appId for a task without one.
  const std::string& storeId() const { return slug.empty() ? appId : slug; }
};

// {id, type: "install_app", payload: {appId, slug, version, mine, name, changelog}} (cloud docs/API.md 2,
// docs/luaapp-agent.md 4). False for another type, a missing or unsafe id / appId, a slug that is no
// store id, or a version that is not a short string. Unknown keys are ignored.
bool parse(JsonVariantConst task, InstallTask& out);

// 1..64 of [A-Za-z0-9_-]: safe in the report's path /api/device/v1/tasks/<id>.
bool validTaskId(const char* id);
// 8-4-4-4-12 hex digits.
bool isUuid(const char* id);
// A store / app id (apps::validId's rule): 2..48 of [a-z0-9._-], starting with [a-z0-9], no "..".
bool validSlug(const char* id);

// The result of a task whose payload parse() refused.
constexpr const char* kInvalidResult = "任务内容不完整";

enum class Failure : uint8_t {
  None,
  NotFound,        // not in 我的应用 for this board (not uploaded, deleted, other board, bad files)
  VersionMissing,  // the catalog still lists an older version than the task asks for
  FirmwareTooOld,  // minFirmwareBuild > BOBO_FIRMWARE_BUILD
  ApiTooNew,       // api > kApiLevel
  NoSpace,         // the SD card cannot take the files
  Download,        // the catalog or a file did not come, or a file failed its check
  NoAccount,       // the device is not bound to an account
  NoWifi,          // no network
};

// The catalog's entry for the app, as the checks need it (the runner fills it from apps::StoreApp).
struct Candidate {
  bool found = false;
  int versionOrder = 0;  // apps::compareVersions(catalog version, task version); 0 when the task names none
  uint16_t minFirmwareBuild = 0;
  uint8_t api = 0;
  uint32_t size = 0;
};

constexpr uint64_t kUnknownFree = UINT64_MAX;
// Kept free on the card beside the app's files.
constexpr uint64_t kSpareBytes = 1u << 20;

// The first reason the candidate cannot be installed: not found, an older version, the firmware
// build, the API level, then free space (kUnknownFree: not checked). apiLevel / firmwareBuild 0: no check.
Failure check(const Candidate& c, int apiLevel, int firmwareBuild, uint64_t freeBytes);

// Worth another try later (catalog lag, network); every other failure is reported at once.
bool transient(Failure f);
// Install attempts before a transient failure is reported failed.
constexpr uint8_t kMaxAttempts = 4;
// The wait after failed attempt `attempt` (1-based): 1, 5, then 15 minutes.
uint32_t retryDelayMs(uint8_t attempt);
// The wait before a report that did not go through is sent again.
constexpr uint32_t kReportRetryMs = 2 * 60 * 1000;

// The short Chinese reason reported to the cloud; "" for None.
const char* failureText(Failure f);

// The requested version has its own release note; never attribute it to a newer catalog version.
std::string releaseNote(const InstallTask& task, const std::string& version, const char* catalogNote);
enum class Done : uint8_t { Installed, Updated, Already };
std::string doneText(Done kind, const std::string& name, const std::string& version, const std::string& wanted,
                     const std::string& note = {});

// Drops the last UTF-8 character of text (and the spaces before it), for fitNotice().
void dropLastChar(std::string& text);
constexpr const char* kEllipsis = "\xE2\x80\xA6";

// The one-line notice of an installed or updated app, at most maxWidth wide. compose(label, note) is the
// line with that name and note; an empty note means the form without one (and without its separator).
// width(text) measures a line. Too wide: the note is cut first (ending in "…"; dropped, separator and all,
// once not one character of it fits), then the name. What compose adds itself (the version) is never cut.
template <class Compose, class Width>
std::string fitNotice(const Compose& compose, std::string label, std::string note, const Width& width,
                      const int maxWidth) {
  if (!note.empty()) {
    std::string line = compose(label, note);
    if (width(line) <= maxWidth) return line;
    for (dropLastChar(note); !note.empty(); dropLastChar(note)) {
      line = compose(label, note + kEllipsis);
      if (width(line) <= maxWidth) return line;
    }
  }
  std::string line = compose(label, std::string());
  while (width(line) > maxWidth && !label.empty()) {
    dropLastChar(label);
    line = compose(label + kEllipsis, std::string());
  }
  return line;
}

// The report's "result": at most kMaxResultBytes, cut on a UTF-8 character boundary.
constexpr size_t kMaxResultBytes = 300;
std::string clipResult(const std::string& text);

// The tasks this device holds, oldest first. The cloud sends a task on every check-in until it is
// reported, so ids are deduplicated, also for a while after the report. Not thread-safe.
class Queue {
 public:
  struct Entry {
    InstallTask task;
    bool decided = false;  // the outcome is final: only the report is left
    bool ok = false;
    Failure failure = Failure::None;
    std::string result;    // the report's result once decided
    uint8_t attempts = 0;  // failed install attempts
    uint32_t dueMs = 0;    // not before this millis() value; 0 = now
  };
  enum class Offer : uint8_t { Queued, Known, Full };
  enum class Outcome : uint8_t { Retry, Done, Failed, Gone };
  static constexpr size_t kMaxEntries = 4;
  static constexpr size_t kRemembered = 8;

  Offer offer(const InstallTask& task);
  // The first entry due at nowMs, else nullptr.
  const Entry* next(uint32_t nowMs) const;
  const Entry* find(const std::string& taskId) const;
  // An install attempt ended (Failure::None: installed, or there already). Retry: due again later;
  // Done / Failed: decided, its report is due now.
  Outcome installEnded(const std::string& taskId, Failure failure, const std::string& result, uint32_t nowMs);
  // The report of a decided entry went through (forgotten, its id remembered) or not (due again later).
  void reportEnded(const std::string& taskId, bool sent, uint32_t nowMs);
  // Not before nowMs + delayMs, without counting an attempt (the store's own request was running).
  void postpone(const std::string& taskId, uint32_t nowMs, uint32_t delayMs);
  size_t size() const { return entries_.size(); }

 private:
  Entry* findMutable(const std::string& taskId);
  std::vector<Entry> entries_;
  std::string remembered_[kRemembered];
  size_t rememberedNext_ = 0;
};

}  // namespace apps::installtask
