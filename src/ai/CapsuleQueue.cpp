#include "CapsuleQueue.h"

#include <HalMemory.h>
#include <bobo/storage.h>
#include <Logging.h>
#include <bobo/net_wifi.h>
#include <strings.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>

#include "CapsuleRecorder.h"
#include "CapsuleUpload.h"
#include "activities/reader/WeReadStreamer.h"
#include "ai/VoiceAssistant.h"
#include "camera/Camera.h"
#include "network/BoBoCloud.h"
#include <bobo/net.h>
#include "planner/Planner.h"
#include <bobo/time.h>
namespace voice::capsule {

// CapsuleRecorder provides the real one; a build without it never records.
__attribute__((weak)) bool busy() { return false; }
// agent/Secretary.cpp provides the real one.
__attribute__((weak)) void appendUploaded(const char*) {}

namespace {

constexpr uint32_t kFirstScanMs = 20000;  // boot work (SD, Wi-Fi, check-in) goes first
constexpr uint32_t kEvalMs = 1000;
constexpr uint32_t kPartStaleMs = 120000;
constexpr uint32_t kCancelHoldMs = 5000;  // the recording that cancelled an upload gets the card and radio
constexpr uint32_t kBackoffMinMs = 30000;
constexpr uint32_t kBackoffMaxMs = 30 * 60 * 1000;
constexpr size_t kMinInternalFree = 48 * 1024;
constexpr size_t kMinInternalBlock = 16 * 1024;
// `<startedAtMs>-<durationMs>-<id>@<capsule ref>.bcap` is 70 (CapsuleRecorder.h).
constexpr size_t kNameCap = 80;
constexpr size_t kPathCap = sizeof(planner::Job::file);
constexpr size_t kIdCap = sizeof(planner::Job::captureId);
constexpr size_t kPartSlots = 4;
static_assert(std::char_traits<char>::length(kDir) + 1 + kNameCap <= kPathCap);

// Boot leftovers of interrupted recordings: remembered by the first scan and
// deleted kPartStaleMs later if they did not change while nothing recorded.
enum class Parts : uint8_t { Record, Wait, Done };
struct PartSeen {
  uint32_t hash;
  uint32_t size;
};

struct Outcome {
  int status;
  bool offline;
  bool cancelled;
  // The item an addition went to when the cloud names it (capture-audio `itemId`), else "".
  char item[kRefLen + 1];
};

std::atomic<int> pending{0};
std::atomic<int> photos{0};
std::atomic<bool> active{false};
std::atomic<bool> kicked{false};
std::atomic<bool> paused{false};
std::atomic<bool> rescan{true};
std::atomic<bool> held{false};
std::atomic<uint32_t> cancelledAt{0};
std::atomic<uint32_t> scanCount{0};
std::mutex jobMutex;  // `current`, shared by tick() and cancelUpload()
planner::JobPtr current;

// Main loop only.
char nextName[kNameCap] = {};
char sentName[kNameCap] = {};
bool settled = false;
bool wasConnected = false;
uint32_t backoffMs = 0;
uint32_t retryAt = 0;
uint32_t lastEval = 0;
Parts parts = Parts::Record;
PartSeen seen[kPartSlots] = {};
size_t seenCount = 0;
uint32_t seenAt = 0;

bool endsWith(const char* name, const char* suffix) {
  const size_t n = strlen(name);
  const size_t s = strlen(suffix);
  return n > s && strcasecmp(name + n - s, suffix) == 0;
}

uint32_t hashName(const char* name) {
  uint32_t hash = 2166136261u;  // FNV-1a
  for (; *name; ++name) hash = (hash ^ static_cast<uint8_t>(*name)) * 16777619u;
  return hash;
}

bool joinPath(char* out, const size_t cap, const char* dir, const char* name) {
  const int n = snprintf(out, cap, "%s/%s", dir, name);
  return n > 0 && static_cast<size_t>(n) < cap;
}

void sweepPart(bobo::storage::File& entry, const char* name, const bool sweep) {
  const uint32_t hash = hashName(name);
  const auto size = static_cast<uint32_t>(entry.size());
  if (parts == Parts::Record) {
    if (seenCount < kPartSlots) seen[seenCount++] = {hash, size};
    return;
  }
  if (!sweep) return;
  for (size_t i = 0; i < seenCount; ++i) {
    if (seen[i].hash != hash || seen[i].size != size) continue;
    char path[kPathCap];
    entry.close();
    if (joinPath(path, sizeof(path), kDir, name) && bobo::storage::remove(path))
      LOG_INF("CAPS", "removed a stale partial capture");
    return;
  }
}

// A capsule id (from 胶囊仓) is a UUID.
bool isUuid(const char* s) { return isCapsuleRef(s); }

// Photos (CapsulePhotoActivity) are `<owner>.jpg`, `<owner>-2.jpg` ... where the
// owner is a recording's name (`<startedAtMs>-<durationMs>-<id>`) or a capsule id.
// The owner: the name without ".jpg" and the photo's number.
void photoOwner(const char* name, char* out, const size_t cap) {
  size_t len = strlen(name) - 4;
  if (len > 2 && name[len - 2] == '-' && name[len - 1] >= '2' && name[len - 1] <= '9') {
    const size_t stem = len - 2;
    size_t dashes = 0;
    for (size_t i = 0; i < stem; ++i) dashes += name[i] == '-';
    if (stem == 36 || dashes == 2) len = stem;
  }
  snprintf(out, cap, "%.*s", static_cast<int>(len), name);
}

// A recording's photo goes after the recording (once its .bcap has left the
// directory); a capsule's at once.
bool photoReady(const char* name) {
  char owner[kNameCap];
  photoOwner(name, owner, sizeof(owner));
  if (isUuid(owner)) return true;
  char path[kPathCap];
  const int n = snprintf(path, sizeof(path), "%s/%s.bcap", kDir, owner);
  return n > 0 && static_cast<size_t>(n) < sizeof(path) && !bobo::storage::exists(path);
}

void scan(const uint32_t now) {
  rescan.store(false);
  scanCount.fetch_add(1);
  const bool sweep = parts == Parts::Wait && now - seenAt >= kPartStaleMs && !busy();
  int count = 0;
  int photoCount = 0;
  char nextPhoto[kNameCap] = {};
  nextName[0] = 0;
  auto dir = bobo::storage::open(kDir);
  if (dir && dir.isDirectory()) {
    for (auto entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
      char name[kNameCap];
      if (entry.isDirectory() || !entry.getName(name, sizeof(name))) continue;
      if (endsWith(name, ".bcap") || endsWith(name, ".jcap")) {
        if (!count++) snprintf(nextName, sizeof(nextName), "%s", name);
      } else if (endsWith(name, ".jpg")) {
        ++photoCount;
        if (!nextPhoto[0] && photoReady(name)) snprintf(nextPhoto, sizeof(nextPhoto), "%s", name);
      } else if (parts != Parts::Done && endsWith(name, ".part")) {
        sweepPart(entry, name, sweep);
      }
    }
  }
  // Recordings first, then the photos.
  if (!nextName[0]) snprintf(nextName, sizeof(nextName), "%s", nextPhoto);
  pending.store(count);
  photos.store(photoCount);
  if (parts == Parts::Record) {
    parts = seenCount ? Parts::Wait : Parts::Done;
    seenAt = now;
  } else if (sweep) {
    parts = Parts::Done;
  }
}

// `<startedAtMs>-<durationMs>-<rand>.bcap`; fields that do not parse are sent
// as 0 and the cloud falls back to the upload time / the audio length.
void parseName(const char* name, uint64_t& startedAtMs, uint32_t& durationMs) {
  char* end = nullptr;
  startedAtMs = strtoull(name, &end, 10);
  durationMs = 0;
  if (end == name || *end != '-') {
    startedAtMs = 0;
    return;
  }
  const char* rest = end + 1;
  const unsigned long duration = strtoul(rest, &end, 10);
  if (end != rest && *end == '-') durationMs = static_cast<uint32_t>(duration);
}

// `<hardwareId>-<name without .bcap>` in the cloud's alphabet: [A-Za-z0-9_-], at most 64.
// The capsule a recording adds to (`@<ref>`) is not part of it: it goes as X-Capture-Ref.
void captureIdFor(const char* name, char* out, const size_t cap) {
  const size_t base = uploadBaseLen(name);
  const int n = snprintf(out, cap, "%s-%.*s", bobocloud::hardwareId(), static_cast<int>(base), name);
  const size_t len = n < 0 ? 0 : std::min(static_cast<size_t>(n), cap - 1);
  out[len] = 0;
  for (size_t i = 0; i < len; ++i) {
    const auto c = static_cast<unsigned char>(out[i]);
    if (!isalnum(c) && c != '-' && c != '_') out[i] = '_';
  }
}

// The cloud will never take this capture: keep it out of the queue.
void reject(const char* path, const char* name) {
  char target[kPathCap + 8];
  if (bobo::storage::ensureDirectoryExists(kFailedDir) && joinPath(target, sizeof(target), kFailedDir, name) &&
      bobo::storage::rename(path, target)) {
    LOG_ERR("CAPS", "capture rejected, moved to failed/");
    return;
  }
  // One that cannot be moved would block the queue for good.
  if (bobo::storage::exists(path) && bobo::storage::remove(path)) LOG_ERR("CAPS", "capture rejected and deleted");
}

void retryLater(const uint32_t now) {
  backoffMs = backoffMs ? std::min(backoffMs * 2, kBackoffMaxMs) : kBackoffMinMs;
  retryAt = now + backoffMs;
  kicked.store(false);
}

void settle(const Outcome& result, const uint32_t now) {
  char path[kPathCap];
  joinPath(path, sizeof(path), kDir, sentName);
  const bool photo = endsWith(sentName, ".jpg");
  std::atomic<int>& count = photo ? photos : pending;
  if (result.status == 200) {
    if (!bobo::storage::remove(path)) LOG_ERR("CAPS", "cannot delete an uploaded capture");
    count.store(std::max(0, count.load() - 1));
    backoffMs = 0;
    // An addition went up: the item's conversation is worth a look once BoBo has it.
    char ref[kRefLen + 1];
    if (!photo && refOfName(sentName, ref)) appendUploaded(result.item[0] ? result.item : ref);
  } else if (result.cancelled) {
    // A recording took over; this capture goes out on a later attempt.
  } else if (result.status == 400 || result.status == 413 || result.status == 415 ||
             result.status == bobocloud::kUploadUnreadable || (photo && result.status == 409)) {
    // 409: the capsule has its 4 photos.
    reject(path, sentName);
    count.store(std::max(0, count.load() - 1));
  } else if (result.status == 401 || result.status == 403) {
    paused.store(true);
    kicked.store(false);
    LOG_ERR("CAPS", "uploads paused until the next kick: status=%d", result.status);
  } else {
    retryLater(now);
    LOG_INF("CAPS", "upload retry in %u s: status=%d offline=%d", static_cast<unsigned>(backoffMs / 1000),
            result.status, result.offline);
  }
  sentName[0] = 0;
  rescan.store(true);
}

bool ready(const uint32_t now, const bool connected) {
  if (!nextName[0] || paused.load()) return false;
  if (backoffMs && static_cast<int32_t>(now - retryAt) < 0) return false;
  if (!connected && !kicked.load()) return false;
  if (held.load()) return false;
  if (busy() || camera::busy() || voice::assistant().running() || WeReadStreamer::networkBusy() || !planner::idle())
    return false;
  const auto heap = HalMemory::getInternalHeap();
  if (heap.freeBytes < kMinInternalFree || heap.largestBlockBytes < kMinInternalBlock) return false;
  return planner::accountBound();  // last: copies the cloud status
}

void startNext() {
  char path[kPathCap];
  char id[kIdCap];
  joinPath(path, sizeof(path), kDir, nextName);
  uint64_t startedAtMs = 0;
  uint32_t durationMs = 0;
  const bool photo = endsWith(nextName, ".jpg");
  if (photo) {
    // X-Capture-Ref = the capsule id, or X-Capture-Id = its recording's upload id (BoBoCloud).
    char owner[kNameCap];
    photoOwner(nextName, owner, sizeof(owner));
    if (isUuid(owner))
      snprintf(id, sizeof(id), "%s", owner);
    else
      captureIdFor(owner, id, sizeof(id));
  } else {
    parseName(nextName, startedAtMs, durationMs);
    captureIdFor(nextName, id, sizeof(id));
  }
  std::lock_guard<std::mutex> lock(jobMutex);
  current = planner::startUpload(path, id, startedAtMs, durationMs);
  if (!current) return;  // admission busy: the next evaluation retries
  snprintf(sentName, sizeof(sentName), "%s", nextName);
  active.store(true);
  LOG_INF("CAPS", "uploading a %s (%d recordings, %d photos waiting)", photo ? "photo" : "capture", pending.load(),
          photos.load());
}

}  // namespace

void tick() {
  const uint32_t now = bobo::time::millis();
  const bool connected = bobo::net::online();
  if (connected && !wasConnected) {
    // A new connection (a network window): retry at once, a 401/403 pause included.
    backoffMs = 0;
    kick();
  }
  wasConnected = connected;

  Outcome result{};
  bool finished = false;
  {
    std::lock_guard<std::mutex> lock(jobMutex);
    if (current) {
      if (!current->done.load()) return;
      result = {current->status, current->offline, current->cancelled.load(), {}};
      // A ref the cloud resolved (a 胶囊仓 capture's item) is the thread to follow; older clouds send none.
      const char* item = current->doc["itemId"] | "";
      if (isCapsuleRef(item)) snprintf(result.item, sizeof(result.item), "%s", item);
      current.reset();
      finished = true;
    }
  }
  if (finished) {
    settle(result, now);
    active.store(false);
  }

  if (!settled) {
    if (now < kFirstScanMs) return;
    settled = true;
  }
  if (held.load() && now - cancelledAt.load() >= kCancelHoldMs) held.store(false);
  if (parts == Parts::Wait && now - seenAt >= kPartStaleMs && !busy()) rescan.store(true);
  if (rescan.load()) scan(now);
  if (now - lastEval < kEvalMs) return;
  lastEval = now;
  if (ready(now, connected)) startNext();
}

void kick() {
  kicked.store(true);
  paused.store(false);
  rescan.store(true);
}

void cancelUpload() {
  cancelledAt.store(bobo::time::millis());
  held.store(true);
  std::lock_guard<std::mutex> lock(jobMutex);
  planner::cancelUpload(current);
}

bool uploading() { return active.load(); }

int pendingCount() { return pending.load(); }

int pendingPhotos() { return photos.load(); }

int pendingAppends(const char* ref) {
  if (!isCapsuleRef(ref)) return 0;
  int count = 0;
  auto dir = bobo::storage::open(kDir);
  if (!dir || !dir.isDirectory()) return 0;
  for (auto entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
    char name[kNameCap];
    char of[kRefLen + 1];
    if (!entry.isDirectory() && entry.getName(name, sizeof(name)) && refOfName(name, of) && strcmp(of, ref) == 0)
      ++count;
  }
  return count;
}

uint32_t scans() { return scanCount.load(); }

}  // namespace voice::capsule
