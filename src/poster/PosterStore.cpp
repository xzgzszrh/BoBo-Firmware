#include "PosterStore.h"

#include <HalMemory.h>
#include <bobo/storage.h>
#include <Logging.h>
#include <SdPaths.h>
#include <TrustedTime.h>
#include <bobo/mem.h>
#include <bobo/os.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <new>
#include <string>

#include "CrossPointSettings.h"
#include "util/PsramJson.h"

namespace poster {
namespace {

constexpr const char* kStatePath = BOBO_SD_POSTER_DIR "/state.json";
constexpr const char* kMetaName = "meta.json";
constexpr size_t kMetaCap = 32 * 1024;
constexpr size_t kStateCap = 16 * 1024;
constexpr int kMaxAcks = 32;
constexpr int kMaxRecent = 8;
constexpr size_t kMaxImages = 60;
constexpr int kMaxFolders = 80;
constexpr uint32_t kDay = 86400;
constexpr uint32_t kMinValidEpoch = 1735689600UL;  // 2025-01-01
// The sleep decision waits this long for a sync that is updating the library.
constexpr bobo::os::Ticks kSleepLockWait = bobo::os::ms(1500);

constexpr const char* kImageDirs[] = {"/.sleep", "/sleep"};
constexpr const char* kRootImage = "/sleep.bmp";

struct AckItem {
  char id[41];
  Ack state;
};

// Lives in PSRAM (allocated on first use): ~3 KB of refs, acks and a scratch choice.
struct StateData {
  Settings settings;
  Ref lock;
  uint32_t lockUntil = 0;
  Ref image;  // a 我的图片 set as the lock screen
  uint32_t imageAt = 0;
  uint32_t imageUntil = 0;
  Ref recent[kMaxRecent];
  int recentCount = 0;
  AckItem acks[kMaxAcks] = {};
  int ackCount = 0;
  uint32_t lastSync = 0;
  bool lastSyncOk = false;
  // Choices made under the lock (too large for small task stacks).
  Choice scratch;
};

using EntryList = std::vector<Entry, psram::Allocator<Entry>>;
struct Name {
  char v[41];
};
using NameList = std::vector<Name, psram::Allocator<Name>>;

bobo::os::RecursiveMutexHandle lockHandle() {
  static bobo::os::RecursiveMutexHandle handle = bobo::os::rmutex_create();
  return handle;
}

class Guard {
 public:
  explicit Guard(const bobo::os::Ticks wait = bobo::os::kForever)
      : ok_(lockHandle() && bobo::os::rmutex_lock(lockHandle(), wait)) {}
  ~Guard() {
    if (ok_) bobo::os::rmutex_unlock(lockHandle());
  }
  Guard(const Guard&) = delete;
  Guard& operator=(const Guard&) = delete;
  bool ok() const { return ok_; }

 private:
  bool ok_;
};

EntryList entries;
StateData* st = nullptr;
bool loaded = false;
std::atomic<uint32_t> gen{0};
SleepPlan plan;

// --- small helpers --------------------------------------------------------------

void copyStr(char* out, const size_t cap, const char* in) {
  if (!cap) return;
  size_t n = in ? strlen(in) : 0;
  if (n >= cap) {
    n = cap - 1;
    while (n > 0 && (static_cast<uint8_t>(in[n]) & 0xC0) == 0x80) --n;  // whole UTF-8 characters
  }
  if (n) memcpy(out, in, n);
  out[n] = '\0';
}

bool validId(const char* id) {
  const size_t len = id ? strlen(id) : 0;
  if (len < 1 || len > 40) return false;
  for (size_t i = 0; i < len; ++i) {
    const char c = id[i];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_'))
      return false;
  }
  return true;
}

bool endsWithBmp(const char* name) {
  const size_t len = strlen(name);
  if (len < 5) return false;
  const char* ext = name + len - 4;
  return ext[0] == '.' && (ext[1] | 0x20) == 'b' && (ext[2] | 0x20) == 'm' && (ext[3] | 0x20) == 'p';
}

bool safeFileName(const char* name) {
  const size_t len = strlen(name);
  if (len < 5 || len >= sizeof(PosterFile::name) || name[0] == '.') return false;
  for (size_t i = 0; i < len; ++i) {
    const char c = name[i];
    if (c == '/' || c == '\\' || c == ':') return false;
  }
  return endsWithBmp(name);
}

bool validDate(const char* d) {
  if (!d || strlen(d) != 10 || d[4] != '-' || d[7] != '-') return false;
  for (int i = 0; i < 10; ++i)
    if (i != 4 && i != 7 && (d[i] < '0' || d[i] > '9')) return false;
  return true;
}

int64_t daysFromCivil(int y, const unsigned m, const unsigned d) {
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153u * (m + (m > 2 ? -3 : 9)) + 2u) / 5u + d - 1u;
  const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
  return static_cast<int64_t>(era) * 146097 + static_cast<int64_t>(doe) - 719468;
}

uint32_t clampEpoch(const double v) {
  if (v < kMinValidEpoch) return 0;
  if (v >= 4294967294.0) return kForever - 1;
  return static_cast<uint32_t>(v);
}

int twoDigits(const char* p) {
  return (p[0] >= '0' && p[0] <= '9' && p[1] >= '0' && p[1] <= '9') ? (p[0] - '0') * 10 + (p[1] - '0') : -1;
}

// Epoch seconds from a number (seconds or milliseconds) or an ISO-8601 string
// ("2026-11-20", "2026-11-20T23:59", with Z / ±HH:MM). Without a zone it is local time.
uint32_t parseTime(JsonVariantConst v) {
  if (v.isNull()) return 0;
  if (!v.is<const char*>()) {
    double x = v.as<double>();
    if (x > 1e11) x /= 1000.0;
    return clampEpoch(x);
  }
  const char* s = v.as<const char*>();
  if (!s || strlen(s) < 10 || !validDate(std::string(s, 10).c_str())) return 0;
  const int year = atoi(s);
  const int month = twoDigits(s + 5);
  const int day = twoDigits(s + 8);
  int hour = 0, minute = 0, second = 0;
  const char* p = s + 10;
  if ((*p == 'T' || *p == ' ') && twoDigits(p + 1) >= 0 && p[3] == ':' && twoDigits(p + 4) >= 0) {
    hour = twoDigits(p + 1);
    minute = twoDigits(p + 4);
    p += 6;
    if (*p == ':' && twoDigits(p + 1) >= 0) {
      second = twoDigits(p + 1);
      p += 3;
    }
    if (*p == '.')
      for (++p; *p >= '0' && *p <= '9'; ++p) {
      }
  }
  if (month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59 || second > 60) return 0;
  bool zoned = false;
  int offset = 0;
  if (*p == 'Z' || *p == 'z') {
    zoned = true;
  } else if ((*p == '+' || *p == '-') && twoDigits(p + 1) >= 0) {
    const int sign = *p == '-' ? -1 : 1;
    const int oh = twoDigits(p + 1);
    const char* m = p + 3;
    if (*m == ':') ++m;
    const int om = twoDigits(m) >= 0 ? twoDigits(m) : 0;
    zoned = true;
    offset = sign * (oh * 3600 + om * 60);
  }
  if (zoned) {
    const int64_t days = daysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day));
    return clampEpoch(static_cast<double>(days * 86400 + hour * 3600 + minute * 60 + second - offset));
  }
  std::tm t{};
  t.tm_year = year - 1900;
  t.tm_mon = month - 1;
  t.tm_mday = day;
  t.tm_hour = hour;
  t.tm_min = minute;
  t.tm_sec = second;
  t.tm_isdst = -1;
  return clampEpoch(static_cast<double>(mktime(&t)));
}

// Local date of `t` as YYYY-MM-DD; empty when the clock is unknown.
void dateOf(const uint32_t t, char (&out)[16]) {
  out[0] = '\0';
  if (!t) return;
  const time_t tt = static_cast<time_t>(t);
  std::tm lt{};
  if (!localtime_r(&tt, &lt)) return;
  snprintf(out, sizeof(out), "%04d-%02d-%02d", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday);
}

const char* statusName(const Status s) {
  switch (s) {
    case Status::Applied:
      return "applied";
    case Status::Ended:
      return "ended";
    default:
      return "pending";
  }
}

Status statusFrom(const char* s) {
  if (!strcmp(s, "applied")) return Status::Applied;
  if (!strcmp(s, "ended")) return Status::Ended;
  return Status::Pending;
}

void refString(const Ref& r, char* out, const size_t cap) {
  if (r.kind == Ref::Kind::None) {
    if (cap) out[0] = '\0';
    return;
  }
  snprintf(out, cap, "%c:%s", r.kind == Ref::Kind::Poster ? 'p' : 'f', r.value);
}

Ref refFrom(const char* s) {
  if (!s || strlen(s) < 3 || s[1] != ':') return {};
  if (s[0] == 'p' && validId(s + 2)) return Ref::poster(s + 2);
  if (s[0] == 'f' && s[2] == '/') return Ref::image(s + 2);
  return {};
}

// --- files ----------------------------------------------------------------------

// JSON files go through a PSRAM buffer, never internal RAM.
bool readJson(const std::string& path, JsonDocument& doc, const size_t cap) {
  if (!bobo::storage::exists(path.c_str())) return false;
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("POSTER", path, file)) return false;
  const size_t size = file.fileSize();
  if (size == 0 || size > cap) return false;
  auto buffer = HalMemory::allocatePsram(size);
  if (!buffer) {
    LOG_ERR("POSTER", "OOM: %u byte JSON buffer", static_cast<unsigned>(size));
    return false;
  }
  if (file.read(buffer.get(), size) != static_cast<int>(size)) return false;
  doc.clear();
  return deserializeJson(doc, reinterpret_cast<const char*>(buffer.get()), size) == DeserializationError::Ok;
}

bool writeJson(const std::string& path, const JsonDocument& doc) {
  const size_t size = measureJson(doc);
  auto buffer = HalMemory::allocatePsram(size + 1);
  if (!buffer) {
    LOG_ERR("POSTER", "OOM: %u byte JSON buffer", static_cast<unsigned>(size));
    return false;
  }
  serializeJson(doc, reinterpret_cast<char*>(buffer.get()), size + 1);
  const std::string tmp = path + ".tmp";
  {
    bobo::storage::File file;
    if (!bobo::storage::openFileForWrite("POSTER", tmp, file)) return false;
    if (file.write(buffer.get(), size) != size) {
      file.close();
      bobo::storage::remove(tmp.c_str());
      return false;
    }
  }
  if (!bobo::storage::replaceFile(tmp.c_str(), path.c_str())) {
    bobo::storage::remove(tmp.c_str());
    LOG_ERR("POSTER", "cannot write %s", path.c_str());
    return false;
  }
  return true;
}

// A stable device-side name per file: its date, else poster.bmp (poster-2.bmp...).
void defaultName(const char* date, const int undated, char (&out)[24]) {
  if (date && date[0])
    snprintf(out, sizeof(out), "%s.bmp", date);
  else if (undated == 0)
    snprintf(out, sizeof(out), "poster.bmp");
  else
    snprintf(out, sizeof(out), "poster-%d.bmp", undated + 1);
}

void assignNames(JsonArray files) {
  int undated = 0;
  for (JsonObject f : files) {
    const char* date = f["date"] | "";
    const char* given = f["name"] | "";
    char name[24];
    if (given[0] && safeFileName(given)) {
      copyStr(name, sizeof(name), given);
    } else {
      defaultName(validDate(date) ? date : "", undated, name);
    }
    if (!validDate(date)) ++undated;
    f["name"] = std::string(name);
  }
}

// Resets in place: these records are too large for a temporary on a small task stack.
template <typename T>
void reset(T& value) {
  value.~T();
  new (&value) T();
}

void fillEntry(const char* id, JsonObjectConst doc, Entry& e) {
  reset(e);
  copyStr(e.id, sizeof(e.id), id);
  copyStr(e.title, sizeof(e.title), doc["title"] | id);
  copyStr(e.source, sizeof(e.source), doc["source"] | "");
  e.from = parseTime(doc["from"]);
  e.until = parseTime(doc["until"]);
  e.landscape = strcmp(doc["orientation"] | "portrait", "landscape") == 0;
  e.confirm = doc["confirm"] | false;
  int undated = 0;
  for (JsonObjectConst f : doc["files"].as<JsonArrayConst>()) {
    if (e.fileCount >= kMaxFiles) break;
    PosterFile& pf = e.files[e.fileCount];
    const char* date = f["date"] | "";
    if (validDate(date)) copyStr(pf.date, sizeof(pf.date), date);
    const char* name = f["name"] | "";
    if (name[0] && safeFileName(name))
      copyStr(pf.name, sizeof(pf.name), name);
    else
      defaultName(pf.date, undated, pf.name);
    if (!pf.date[0]) ++undated;
    ++e.fileCount;
  }
  JsonObjectConst d = doc["device"];
  if (d.isNull()) {
    // Dropped in by hand: shows like a push under the current setting.
    e.remote = false;
    e.isNew = true;
    const bool ask = e.confirm || (st && st->settings.push != Push::Auto);
    e.status = ask ? Status::Pending : Status::Applied;
    return;
  }
  e.receivedAt = d["receivedAt"] | 0u;
  e.status = statusFrom(d["status"] | "pending");
  e.appliedAt = d["appliedAt"] | 0u;
  e.showUntil = d["showUntil"] | 0u;
  e.favorite = d["favorite"] | false;
  e.userApplied = d["user"] | false;
  e.remote = d["remote"] | false;
  e.isNew = d["new"] | false;
  e.ackedDownloaded = d["ackDownloaded"] | false;
  e.ackedApplied = d["ackApplied"] | false;
}

void deviceJson(const Entry& e, JsonObject d) {
  d["receivedAt"] = e.receivedAt;
  d["status"] = statusName(e.status);
  d["appliedAt"] = e.appliedAt;
  d["showUntil"] = e.showUntil;
  d["favorite"] = e.favorite;
  d["user"] = e.userApplied;
  d["remote"] = e.remote;
  d["new"] = e.isNew;
  d["ackDownloaded"] = e.ackedDownloaded;
  d["ackApplied"] = e.ackedApplied;
}

// Which files are on SD, and how much the folder holds. A folder without a
// file list (dropped in by hand) shows its first BMP.
void scanFolder(Entry& e) {
  bobo::storage::File dir = bobo::storage::open(folder(e.id).c_str());
  if (!dir || !dir.isDirectory()) return;
  uint32_t bytes = 0;
  char firstBmp[24] = {};
  for (bobo::storage::File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    if (f.isDirectory()) continue;
    char name[64];
    if (!f.getName(name, sizeof(name))) continue;
    const size_t size = f.size();
    bytes += static_cast<uint32_t>(size);
    if (size == 0) continue;
    bool matched = false;
    for (int i = 0; i < e.fileCount; ++i)
      if (!strcmp(e.files[i].name, name)) {
        e.files[i].present = true;
        matched = true;
      }
    if (!matched && !firstBmp[0] && safeFileName(name)) copyStr(firstBmp, sizeof(firstBmp), name);
  }
  e.bytes = bytes;
  if (e.fileCount == 0 && firstBmp[0]) {
    e.fileCount = 1;
    copyStr(e.files[0].name, sizeof(e.files[0].name), firstBmp);
    e.files[0].present = true;
  }
}

bool saveMeta(const Entry& e) {
  JsonDocument doc(psramJson());
  const std::string path = folder(e.id) + "/" + kMetaName;
  if (!readJson(path, doc, kMetaCap) || !doc.is<JsonObject>()) {
    doc.clear();
    doc["id"] = std::string(e.id);
    doc["title"] = std::string(e.title);
    if (e.source[0]) doc["source"] = std::string(e.source);
    doc["orientation"] = e.landscape ? "landscape" : "portrait";
    if (e.from) doc["from"] = e.from;
    if (e.until) doc["until"] = e.until;
  }
  if (!doc["files"].is<JsonArray>() && e.fileCount) {
    JsonArray files = doc["files"].to<JsonArray>();
    for (int i = 0; i < e.fileCount; ++i) {
      JsonObject f = files.add<JsonObject>();
      if (e.files[i].date[0])
        f["date"] = std::string(e.files[i].date);
      else
        f["date"] = nullptr;
      f["name"] = std::string(e.files[i].name);
    }
  }
  deviceJson(e, doc["device"].to<JsonObject>());
  return writeJson(path, doc);
}

// --- state ----------------------------------------------------------------------

const char* pushName(const Push p) { return p == Push::Confirm ? "confirm" : p == Push::Off ? "off" : "auto"; }

Push pushFrom(const char* s) {
  if (!strcmp(s, "confirm")) return Push::Confirm;
  if (!strcmp(s, "off")) return Push::Off;
  return Push::Auto;
}

Ack ackFrom(const char* s) {
  if (!strcmp(s, "applied")) return Ack::Applied;
  if (!strcmp(s, "dismissed")) return Ack::Dismissed;
  return Ack::Downloaded;
}

void loadState() {
  reset(*st);
  JsonDocument doc(psramJson());
  if (!readJson(kStatePath, doc, kStateCap)) return;
  Settings& s = st->settings;
  s.push = pushFrom(doc["push"] | "auto");
  s.lockBeatsApps = doc["lockApps"] | false;
  s.rotateLeft = strcmp(doc["rotate"] | "right", "left") == 0;
  s.badge = doc["badge"] | false;
  const int days = doc["cleanupDays"] | 7;
  s.cleanup = days <= 0 ? Cleanup::Never : days <= 7 ? Cleanup::Week : Cleanup::Month;
  st->lock = refFrom(doc["lock"]["ref"] | "");
  st->lockUntil = doc["lock"]["until"] | 0u;
  st->image = refFrom(doc["image"]["ref"] | "");
  if (st->image.kind != Ref::Kind::Image) st->image = Ref{};
  st->imageAt = doc["image"]["at"] | 0u;
  st->imageUntil = doc["image"]["until"] | 0u;
  for (JsonVariantConst r : doc["recent"].as<JsonArrayConst>()) {
    if (st->recentCount >= kMaxRecent) break;
    const Ref ref = refFrom(r | "");
    if (!ref.empty()) st->recent[st->recentCount++] = ref;
  }
  for (JsonObjectConst a : doc["acks"].as<JsonArrayConst>()) {
    if (st->ackCount >= kMaxAcks) break;
    const char* id = a["id"] | "";
    if (!validId(id)) continue;
    AckItem& item = st->acks[st->ackCount++];
    copyStr(item.id, sizeof(item.id), id);
    item.state = ackFrom(a["state"] | "");
  }
  st->lastSync = doc["lastSync"] | 0u;
  st->lastSyncOk = doc["lastSyncOk"] | false;
}

void saveState() {
  if (!st) return;
  JsonDocument doc(psramJson());
  const Settings& s = st->settings;
  doc["v"] = 1;
  doc["push"] = pushName(s.push);
  doc["lockApps"] = s.lockBeatsApps;
  doc["rotate"] = s.rotateLeft ? "left" : "right";
  doc["badge"] = s.badge;
  doc["cleanupDays"] = s.cleanup == Cleanup::Never ? 0 : s.cleanup == Cleanup::Week ? 7 : 30;
  char ref[160];
  if (!st->lock.empty()) {
    refString(st->lock, ref, sizeof(ref));
    doc["lock"]["ref"] = std::string(ref);
    doc["lock"]["until"] = st->lockUntil;
  }
  if (!st->image.empty()) {
    refString(st->image, ref, sizeof(ref));
    doc["image"]["ref"] = std::string(ref);
    doc["image"]["at"] = st->imageAt;
    doc["image"]["until"] = st->imageUntil;
  }
  JsonArray recent = doc["recent"].to<JsonArray>();
  for (int i = 0; i < st->recentCount; ++i) {
    refString(st->recent[i], ref, sizeof(ref));
    recent.add(std::string(ref));
  }
  JsonArray acks = doc["acks"].to<JsonArray>();
  for (int i = 0; i < st->ackCount; ++i) {
    JsonObject a = acks.add<JsonObject>();
    a["id"] = std::string(st->acks[i].id);
    a["state"] = ackName(st->acks[i].state);
  }
  doc["lastSync"] = st->lastSync;
  doc["lastSyncOk"] = st->lastSyncOk;
  bobo::storage::ensureDirectoryExists(kRoot);
  writeJson(kStatePath, doc);
}

void queueAck(const char* id, const Ack state) {
  for (int i = 0; i < st->ackCount; ++i)
    if (st->acks[i].state == state && !strcmp(st->acks[i].id, id)) return;
  if (st->ackCount >= kMaxAcks) {
    memmove(&st->acks[0], &st->acks[1], sizeof(AckItem) * (kMaxAcks - 1));
    --st->ackCount;
  }
  AckItem& item = st->acks[st->ackCount++];
  copyStr(item.id, sizeof(item.id), id);
  item.state = state;
}

// --- library --------------------------------------------------------------------

void scanAll() {
  entries.clear();
  entries.reserve(kMaxPosters + 8);
  NameList names;
  {
    bobo::storage::File root = bobo::storage::open(kRoot);
    if (!root || !root.isDirectory()) return;
    names.reserve(16);
    for (bobo::storage::File f = root.openNextFile(); f && static_cast<int>(names.size()) < kMaxFolders; f = root.openNextFile()) {
      if (!f.isDirectory()) continue;
      char name[64];
      if (!f.getName(name, sizeof(name)) || !validId(name)) continue;
      Name n{};
      copyStr(n.v, sizeof(n.v), name);
      names.push_back(n);
    }
  }
  JsonDocument doc(psramJson());
  for (const Name& n : names) {
    const bool hasMeta = readJson(folder(n.v) + "/" + kMetaName, doc, kMetaCap) && doc.is<JsonObject>();
    if (!hasMeta) doc.clear();
    entries.emplace_back();
    Entry& e = entries.back();
    fillEntry(n.v, doc.as<JsonObjectConst>(), e);
    scanFolder(e);
    // Neither a record nor an image: not a poster.
    if (!hasMeta && e.fileCount == 0) entries.pop_back();
  }
  LOG_INF("POSTER", "library: %u posters", static_cast<unsigned>(entries.size()));
}

bool ensure() {
  if (loaded) return st != nullptr;
  if (!st) {
    void* mem = bobo::mem::calloc(1, sizeof(StateData), bobo::mem::Psram | bobo::mem::Byte);
    if (!mem) mem = calloc(1, sizeof(StateData));
    if (!mem) {
      LOG_ERR("POSTER", "OOM: %u byte state", static_cast<unsigned>(sizeof(StateData)));
      return false;
    }
    st = new (mem) StateData();
  }
  loadState();
  scanAll();
  loaded = true;
  return true;
}

Entry* findEntry(const char* id) {
  for (auto& e : entries)
    if (!strcmp(e.id, id)) return &e;
  return nullptr;
}

int presentFile(const Entry& e, const char* today) {
  int latestPast = -1, firstPresent = -1;
  for (int i = 0; i < e.fileCount; ++i) {
    const PosterFile& f = e.files[i];
    if (!f.present) continue;
    if (firstPresent < 0) firstPresent = i;
    if (!f.date[0] || !today[0]) continue;
    const int c = strcmp(f.date, today);
    if (c == 0) return i;
    if (c < 0 && (latestPast < 0 || strcmp(f.date, e.files[latestPast].date) > 0)) latestPast = i;
  }
  return latestPast >= 0 ? latestPast : firstPresent;
}

// Fetched: undated files, today and later, and the latest day before today.
bool neededFile(const Entry& e, const int i, const char* today) {
  const PosterFile& f = e.files[i];
  if (!f.date[0] || !today[0] || strcmp(f.date, today) >= 0) return true;
  for (int j = 0; j < e.fileCount; ++j)
    if (j != i && e.files[j].date[0] && strcmp(e.files[j].date, today) < 0 && strcmp(e.files[j].date, f.date) > 0)
      return false;
  return true;
}

bool showsAt(const Entry& e, const uint32_t t) {
  if (e.status != Status::Applied) return false;
  bool any = false;
  for (int i = 0; i < e.fileCount && !any; ++i) any = e.files[i].present;
  if (!any) return false;
  const uint32_t s = e.start();
  const uint32_t end = e.end();
  const bool openEnd = end == 0 || end == kForever;
  // Unknown clock: only posters without a window.
  if (!t) return s == 0 && openEnd;
  return s <= t && (openEnd || t < end);
}

bool expiredAt(const Entry& e, const uint32_t t) {
  const uint32_t end = e.end();
  return t && end && end != kForever && t >= end;
}

bool imageShows(const uint32_t t) {
  if (st->image.kind != Ref::Kind::Image) return false;
  const uint32_t until = st->imageUntil;
  if (until && until != kForever && (!t || t >= until)) return false;
  return bobo::storage::exists(st->image.value);
}

void pathFor(const Entry& e, const int file, char* out, const size_t cap) {
  snprintf(out, cap, "%s/%s/%s", kRoot, e.id, e.files[file].name);
}

bool fillChoice(const Ref& ref, const uint32_t t, Choice& out) {
  out.ref = ref;
  if (ref.kind == Ref::Kind::Poster) {
    const Entry* e = findEntry(ref.value);
    if (!e) return false;
    char today[16];
    dateOf(t, today);
    const int file = presentFile(*e, today);
    if (file < 0) return false;
    pathFor(*e, file, out.path, sizeof(out.path));
    copyStr(out.title, sizeof(out.title), e->title);
    copyStr(out.source, sizeof(out.source), e->source);
    out.landscape = e->landscape;
    out.until = e->end();
    return true;
  }
  if (ref.kind == Ref::Kind::Image) {
    if (!bobo::storage::exists(ref.value)) return false;
    copyStr(out.path, sizeof(out.path), ref.value);
    const char* slash = strrchr(ref.value, '/');
    copyStr(out.title, sizeof(out.title), slash ? slash + 1 : ref.value);
    out.source[0] = '\0';
    out.landscape = false;
    return true;
  }
  return false;
}

bool chooseLocked(const uint32_t t, Choice& out) {
  reset(out);
  if (!st->lock.empty()) {
    const uint32_t until = st->lockUntil;
    if (until && until != kForever && t && t >= until) {
      LOG_INF("POSTER", "lock ended");
      st->lock = Ref{};
      saveState();
    } else if (fillChoice(st->lock, t, out)) {
      out.locked = true;
      out.until = until;
      return true;
    }
    reset(out);
  }
  const Entry* best = nullptr;
  uint32_t bestStart = 0;
  for (const auto& e : entries) {
    if (!showsAt(e, t)) continue;
    const uint32_t s = e.start();
    if (!best || s > bestStart || (s == bestStart && e.receivedAt > best->receivedAt)) {
      best = &e;
      bestStart = s;
    }
  }
  if (imageShows(t) && (!best || st->imageAt >= bestStart) && fillChoice(st->image, t, out)) {
    out.until = st->imageUntil;
    return true;
  }
  if (best && fillChoice(Ref::poster(best->id), t, out)) return true;
  reset(out);
  return false;
}

void scrubRef(const Ref& ref) {
  if (st->lock == ref) st->lock = Ref{};
  if (st->image == ref) st->image = Ref{};
  int kept = 0;
  for (int i = 0; i < st->recentCount; ++i)
    if (!(st->recent[i] == ref)) st->recent[kept++] = st->recent[i];
  st->recentCount = kept;
}

void deleteEntryAt(const size_t index) {
  const Ref ref = Ref::poster(entries[index].id);
  const std::string dir = folder(entries[index].id);
  if (!bobo::storage::removeDir(dir.c_str())) LOG_ERR("POSTER", "cannot remove %s", dir.c_str());
  LOG_INF("POSTER", "removed %s", entries[index].id);
  entries.erase(entries.begin() + static_cast<std::ptrdiff_t>(index));
  scrubRef(ref);
}

void noteShown(const Ref& ref) {
  int at = -1;
  for (int i = 0; i < st->recentCount; ++i)
    if (st->recent[i] == ref) at = i;
  if (at == 0) return;
  if (at < 0) at = std::min(st->recentCount, kMaxRecent - 1);
  for (int i = at; i > 0; --i) st->recent[i] = st->recent[i - 1];
  st->recent[0] = ref;
  if (st->recentCount < kMaxRecent && at >= st->recentCount) ++st->recentCount;
  saveState();
}

void fillItem(const Entry& e, const uint32_t t, const char* today, const Choice* cur, Item& it) {
  it.ref = Ref::poster(e.id);
  const int file = presentFile(e, today);
  if (file >= 0) pathFor(e, file, it.path, sizeof(it.path));
  copyStr(it.title, sizeof(it.title), e.title);
  copyStr(it.source, sizeof(it.source), e.source);
  it.from = e.from;
  it.until = e.end() == kForever ? 0 : e.end();
  it.receivedAt = e.receivedAt;
  it.landscape = e.landscape;
  it.favorite = e.favorite;
  it.isNew = e.isNew;
  it.pending = e.status == Status::Pending;
  it.expired = expiredAt(e, t);
  it.locked = st->lock == it.ref;
  it.current = cur && cur->ref == it.ref;
}

void fillImageItem(const char* path, const Choice* cur, Item& it) {
  it.ref = Ref::image(path);
  copyStr(it.path, sizeof(it.path), path);
  const char* slash = strrchr(path, '/');
  copyStr(it.title, sizeof(it.title), slash ? slash + 1 : path);
  it.locked = st->lock == it.ref;
  it.current = cur && cur->ref == it.ref;
}

void scanImages(ItemList& out, const Choice* cur) {
  auto add = [&](const char* path) {
    if (out.size() >= kMaxImages || strlen(path) >= sizeof(Ref::value)) return;
    out.emplace_back();
    fillImageItem(path, cur, out.back());
  };
  if (bobo::storage::exists(kRootImage)) add(kRootImage);
  for (const char* dirPath : kImageDirs) {
    bobo::storage::File dir = bobo::storage::open(dirPath);
    if (!dir || !dir.isDirectory()) continue;
    for (bobo::storage::File f = dir.openNextFile(); f && out.size() < kMaxImages; f = dir.openNextFile()) {
      if (f.isDirectory()) continue;
      char name[96];
      if (!f.getName(name, sizeof(name)) || name[0] == '.' || !endsWithBmp(name)) continue;
      char path[160];
      snprintf(path, sizeof(path), "%s/%s", dirPath, name);
      add(path);
    }
  }
}

bool isProtected(const Entry& e, const Choice* cur) {
  if (e.favorite) return true;
  const Ref ref = Ref::poster(e.id);
  return st->lock == ref || (cur && cur->ref == ref);
}

}  // namespace

// --- types ----------------------------------------------------------------------

uint32_t Entry::start() const { return userApplied ? appliedAt : std::max(from, appliedAt); }

uint32_t Entry::end() const { return showUntil ? showUntil : until; }

Ref Ref::poster(const char* id) {
  Ref r;
  r.kind = Kind::Poster;
  copyStr(r.value, sizeof(r.value), id);
  return r;
}

Ref Ref::image(const char* path) {
  Ref r;
  r.kind = Kind::Image;
  copyStr(r.value, sizeof(r.value), path);
  return r;
}

bool Ref::operator==(const Ref& other) const {
  return kind == other.kind && (kind == Kind::None || strcmp(value, other.value) == 0);
}

const char* ackName(const Ack ack) {
  switch (ack) {
    case Ack::Applied:
      return "applied";
    case Ack::Dismissed:
      return "dismissed";
    default:
      return "downloaded";
  }
}

std::string folder(const char* id) { return std::string(kRoot) + "/" + id; }

uint32_t now() {
  const int64_t t = trustedtime::trustedNow();
  return t >= kMinValidEpoch && t < kForever ? static_cast<uint32_t>(t) : 0;
}

// --- library --------------------------------------------------------------------

void reload() {
  Guard g;
  if (!loaded) {
    ensure();
    return;
  }
  scanAll();
  ++gen;
}

uint32_t generation() { return gen.load(); }

bool choose(Choice& out) {
  Guard g;
  if (!ensure()) return false;
  return chooseLocked(now(), out);
}

void list(const Filter filter, ItemList& out) {
  out.clear();
  Guard g;
  if (!ensure()) return;
  const uint32_t t = now();
  char today[16];
  dateOf(t, today);
  const Choice* cur = chooseLocked(t, st->scratch) ? &st->scratch : nullptr;
  if (filter == Filter::Images) {
    out.reserve(16);
    scanImages(out, cur);
    return;
  }
  if (filter == Filter::Recent) {
    out.reserve(kMaxRecent);
    for (int i = 0; i < st->recentCount; ++i) {
      const Ref& ref = st->recent[i];
      if (ref.kind == Ref::Kind::Poster) {
        const Entry* e = findEntry(ref.value);
        if (!e) continue;
        out.emplace_back();
        fillItem(*e, t, today, cur, out.back());
      } else if (ref.kind == Ref::Kind::Image && bobo::storage::exists(ref.value)) {
        out.emplace_back();
        fillImageItem(ref.value, cur, out.back());
      }
    }
    return;
  }
  // Pushed (and dropped-in) posters: waiting for a decision first, then the newest.
  std::vector<uint16_t> order;
  order.reserve(entries.size());
  for (size_t i = 0; i < entries.size(); ++i)
    if (filter != Filter::Favorites || entries[i].favorite) order.push_back(static_cast<uint16_t>(i));
  std::sort(order.begin(), order.end(), [](const uint16_t a, const uint16_t b) {
    const Entry& x = entries[a];
    const Entry& y = entries[b];
    const bool px = x.status == Status::Pending, py = y.status == Status::Pending;
    if (px != py) return px;
    return x.receivedAt > y.receivedAt;
  });
  out.reserve(order.size());
  for (const uint16_t i : order) {
    out.emplace_back();
    fillItem(entries[i], t, today, cur, out.back());
  }
}

int newCount() {
  Guard g;
  if (!ensure()) return 0;
  int n = 0;
  for (const auto& e : entries) n += e.isNew ? 1 : 0;
  return n;
}

int pendingCount() {
  Guard g;
  if (!ensure()) return 0;
  int n = 0;
  for (const auto& e : entries) n += e.status == Status::Pending ? 1 : 0;
  return n;
}

int upcoming(Upcoming* out, const int max) {
  Guard g;
  if (!ensure() || max <= 0) return 0;
  const uint32_t t = now();
  if (!t) return 0;
  int n = 0;
  for (const auto& e : entries) {
    if (e.status != Status::Applied || e.start() <= t) continue;
    // Sorted insert by start time; the list stays short.
    int at = n;
    while (at > 0 && out[at - 1].at > e.start()) --at;
    if (at >= max) continue;
    for (int i = std::min(n, max - 1); i > at; --i) out[i] = out[i - 1];
    out[at].at = e.start();
    copyStr(out[at].title, sizeof(out[at].title), e.title);
    if (n < max) ++n;
  }
  return n;
}

bool find(const char* id, Entry& out) {
  Guard g;
  if (!ensure()) return false;
  const Entry* e = findEntry(id);
  if (!e) return false;
  out = *e;
  return true;
}

bool imagePath(const Ref& ref, char* out, const size_t cap, bool* landscape) {
  Guard g;
  if (!ensure() || !cap) return false;
  if (!fillChoice(ref, now(), st->scratch)) return false;
  copyStr(out, cap, st->scratch.path);
  if (landscape) *landscape = st->scratch.landscape;
  return true;
}

Stats stats() {
  Stats s;
  Guard g;
  if (!ensure()) return s;
  const uint32_t t = now();
  for (const auto& e : entries) {
    ++s.count;
    s.bytes += e.bytes;
    s.expired += expiredAt(e, t) ? 1 : 0;
  }
  return s;
}

// --- actions --------------------------------------------------------------------

bool apply(const Ref& ref, const uint32_t until) {
  Guard g;
  if (!ensure()) return false;
  const uint32_t t = now();
  if (ref.kind == Ref::Kind::Poster) {
    Entry* e = findEntry(ref.value);
    if (!e) return false;
    e->status = Status::Applied;
    e->userApplied = true;
    e->appliedAt = t;
    e->showUntil = until;
    e->isNew = false;
    if (e->remote && !e->ackedApplied) {
      queueAck(e->id, Ack::Applied);
      e->ackedApplied = true;
    }
    saveMeta(*e);
  } else if (ref.kind == Ref::Kind::Image) {
    if (!bobo::storage::exists(ref.value)) return false;
    st->image = ref;
    st->imageAt = t;
    st->imageUntil = until;
  } else {
    return false;
  }
  if (!st->lock.empty()) {
    st->lock = ref;
    st->lockUntil = until;
  }
  saveState();
  ++gen;
  LOG_INF("POSTER", "applied %s until %u", ref.value, static_cast<unsigned>(until));
  return true;
}

bool lock(const Ref& ref, const uint32_t until) {
  Guard g;
  if (!ensure()) return false;
  if (!fillChoice(ref, now(), st->scratch)) return false;
  st->lock = ref;
  st->lockUntil = until;
  saveState();
  ++gen;
  LOG_INF("POSTER", "locked %s until %u", ref.value, static_cast<unsigned>(until));
  return true;
}

void unlock() {
  Guard g;
  if (!ensure() || st->lock.empty()) return;
  st->lock = Ref{};
  saveState();
  ++gen;
}

bool lockedRef(Ref& out) {
  Guard g;
  if (!ensure() || st->lock.empty()) return false;
  out = st->lock;
  return true;
}

bool endCurrent() {
  Guard g;
  if (!ensure() || !chooseLocked(now(), st->scratch)) return false;
  if (st->scratch.locked) st->lock = Ref{};
  if (st->scratch.ref.kind == Ref::Kind::Poster) {
    if (Entry* e = findEntry(st->scratch.ref.value)) {
      e->status = Status::Ended;
      e->showUntil = 0;
      saveMeta(*e);
    }
  } else if (st->image == st->scratch.ref) {
    st->image = Ref{};
  }
  saveState();
  ++gen;
  return true;
}

bool remove(const Ref& ref) {
  Guard g;
  if (!ensure()) return false;
  if (ref.kind == Ref::Kind::Poster) {
    for (size_t i = 0; i < entries.size(); ++i) {
      if (strcmp(entries[i].id, ref.value) != 0) continue;
      if (entries[i].remote) queueAck(entries[i].id, Ack::Dismissed);
      deleteEntryAt(i);
      saveState();
      ++gen;
      return true;
    }
    return false;
  }
  if (ref.kind != Ref::Kind::Image || !bobo::storage::remove(ref.value)) return false;
  scrubRef(ref);
  saveState();
  ++gen;
  return true;
}

bool setFavorite(const char* id, const bool on) {
  Guard g;
  if (!ensure()) return false;
  Entry* e = findEntry(id);
  if (!e) return false;
  e->favorite = on;
  saveMeta(*e);
  ++gen;
  return true;
}

void markSeen(const char* id) {
  Guard g;
  if (!ensure()) return;
  Entry* e = findEntry(id);
  if (!e || !e->isNew) return;
  e->isNew = false;
  saveMeta(*e);
  ++gen;
}

void clearAll() {
  Guard g;
  if (!ensure()) return;
  st->lock = Ref{};
  st->image = Ref{};
  for (auto& e : entries) {
    if (e.status != Status::Applied) continue;
    e.status = Status::Ended;
    saveMeta(e);
  }
  saveState();
  ++gen;
}

int cleanup(const bool expiredNow) {
  Guard g;
  if (!ensure()) return 0;
  const uint32_t t = now();
  const Choice* cur = chooseLocked(t, st->scratch) ? &st->scratch : nullptr;
  const uint32_t keep = st->settings.cleanup == Cleanup::Week    ? 7 * kDay
                        : st->settings.cleanup == Cleanup::Month ? 30 * kDay
                                                                 : 0;
  int removed = 0;
  // Expired past the retention (all expired ones for 清空已过期).
  for (size_t i = entries.size(); i-- > 0;) {
    const Entry& e = entries[i];
    if (isProtected(e, cur) || !expiredAt(e, t)) continue;
    if (!expiredNow && (!keep || t - e.end() < keep)) continue;
    deleteEntryAt(i);
    ++removed;
  }
  // Days of dynamic posters before the one shown now.
  char today[16];
  dateOf(t, today);
  if (today[0]) {
    for (auto& e : entries) {
      const int shown = presentFile(e, today);
      if (shown < 0 || !e.files[shown].date[0]) continue;
      for (int i = 0; i < e.fileCount; ++i) {
        PosterFile& f = e.files[i];
        if (!f.present || !f.date[0] || strcmp(f.date, e.files[shown].date) >= 0) continue;
        const std::string path = folder(e.id) + "/" + f.name;
        if (bobo::storage::remove(path.c_str())) f.present = false;
      }
    }
  }
  // The caps: oldest unprotected first.
  auto total = [] {
    uint64_t bytes = 0;
    for (const auto& e : entries) bytes += e.bytes;
    return bytes;
  };
  while (static_cast<int>(entries.size()) > kMaxPosters || total() > kMaxBytes) {
    size_t oldest = SIZE_MAX;
    for (size_t i = 0; i < entries.size(); ++i) {
      if (isProtected(entries[i], cur)) continue;
      if (oldest == SIZE_MAX || entries[i].receivedAt < entries[oldest].receivedAt) oldest = i;
    }
    if (oldest == SIZE_MAX) break;
    deleteEntryAt(oldest);
    ++removed;
  }
  if (removed) {
    saveState();
    ++gen;
    LOG_INF("POSTER", "cleanup removed %d", removed);
  }
  return removed;
}

Settings settings() {
  Guard g;
  if (!ensure()) return {};
  return st->settings;
}

void setSettings(const Settings& s) {
  Guard g;
  if (!ensure()) return;
  st->settings = s;
  saveState();
  ++gen;
}

// --- sleep ----------------------------------------------------------------------

const SleepPlan& planSleep(const LockScreen& front, const bool fromTimeout) {
  plan = SleepPlan{};
  bool have = false;
  Settings s;
  {
    Guard g(kSleepLockWait);
    if (g.ok() && ensure()) {
      s = st->settings;
      have = chooseLocked(now(), st->scratch);
      const bool lockWins = have && st->scratch.locked && s.lockBeatsApps;
      if (front.kind == LockScreen::Kind::None || lockWins) {
        if (have) {
          plan.source = SleepPlan::Source::Poster;
          copyStr(plan.path, sizeof(plan.path), st->scratch.path);
          plan.landscape = st->scratch.landscape;
          plan.flip = st->scratch.landscape && s.rotateLeft;
          plan.badge = s.badge;
          noteShown(st->scratch.ref);
        }
      }
    } else {
      LOG_ERR("POSTER", "library busy at sleep; using the default lock screen");
    }
  }
  if (plan.source != SleepPlan::Source::Poster) {
    if (front.kind == LockScreen::Kind::Custom && front.draw) {
      plan.source = SleepPlan::Source::AppCustom;
      plan.draw = front.draw;
    } else if (front.kind == LockScreen::Kind::System) {
      plan.source = SleepPlan::Source::App;
    }
  }
  if (plan.source == SleepPlan::Source::Default || plan.source == SleepPlan::Source::App) {
    plan.quickResume = SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::QUICK_RESUME ||
                       (fromTimeout && SETTINGS.quickResumeSleepScreen ==
                                           CrossPointSettings::QUICK_RESUME_SLEEP_SCREEN::QUICK_RESUME_AFTER_TIMEOUT);
  }
  static constexpr const char* kSources[] = {"default", "app", "app-custom", "poster"};
  LOG_INF("POSTER", "lock screen: %s %s", kSources[static_cast<int>(plan.source)], plan.path);
  return plan;
}

const SleepPlan& sleepPlan() { return plan; }

void dump() {
  Guard g;
  if (!ensure()) {
    logSerial.println("ERR:POSTER_STORE");
    return;
  }
  const uint32_t t = now();
  char today[16];
  dateOf(t, today);
  for (const auto& e : entries) {
    int present = 0;
    for (int i = 0; i < e.fileCount; ++i) present += e.files[i].present ? 1 : 0;
    const int shown = presentFile(e, today);
    logSerial.printf("POSTER:%s status=%s from=%u until=%u show=%u..%u land=%d fav=%d new=%d remote=%d files=%d/%d "
                     "today=%s bytes=%u title=%s\n",
                     e.id, statusName(e.status), unsigned(e.from), unsigned(e.until), unsigned(e.start()),
                     unsigned(e.end()), e.landscape, e.favorite, e.isNew, e.remote, present, e.fileCount,
                     shown >= 0 ? e.files[shown].name : "-", unsigned(e.bytes), e.title);
  }
  char ref[160];
  refString(st->lock, ref, sizeof(ref));
  logSerial.printf("POSTER_LOCK:%s until=%u\n", ref[0] ? ref : "-", unsigned(st->lockUntil));
  refString(st->image, ref, sizeof(ref));
  logSerial.printf("POSTER_IMAGE:%s at=%u until=%u\n", ref[0] ? ref : "-", unsigned(st->imageAt),
                   unsigned(st->imageUntil));
  if (chooseLocked(t, st->scratch))
    logSerial.printf("POSTER_NOW:%s locked=%d until=%u\n", st->scratch.path, st->scratch.locked, unsigned(st->scratch.until));
  else
    logSerial.println("POSTER_NOW:default");
  const Settings& s = st->settings;
  logSerial.printf("POSTER_SETTINGS push=%s lockApps=%d rotate=%s badge=%d cleanup=%u acks=%d lastSync=%u ok=%d now=%u\n",
                   pushName(s.push), s.lockBeatsApps, s.rotateLeft ? "left" : "right", s.badge,
                   static_cast<unsigned>(s.cleanup), st->ackCount, unsigned(st->lastSync), st->lastSyncOk,
                   unsigned(t));
}

// --- sync -----------------------------------------------------------------------

int mergeRemote(JsonArrayConst posters, DownloadList& out) {
  Guard g;
  if (!ensure()) return 0;
  bobo::storage::ensureDirectoryExists(kRoot);
  const uint32_t t = now();
  char today[16];
  dateOf(t, today);
  int created = 0;
  NameList listed;
  listed.reserve(posters.size());
  JsonDocument meta(psramJson());
  JsonDocument old(psramJson());
  for (JsonObjectConst p : posters) {
    const char* id = p["id"] | "";
    if (!validId(id)) {
      LOG_ERR("POSTER", "skipping a poster with a bad id");
      continue;
    }
    Name n{};
    copyStr(n.v, sizeof(n.v), id);
    listed.push_back(n);
    meta.clear();
    meta.set(p);
    if (!meta["files"].is<JsonArray>()) meta["files"].to<JsonArray>();
    assignNames(meta["files"].as<JsonArray>());
    const std::string dir = folder(n.v);
    const std::string metaPath = dir + "/" + kMetaName;
    Entry* e = findEntry(n.v);
    if (!e) {
      if (!bobo::storage::ensureDirectoryExists(dir.c_str())) continue;
      const bool ask = (p["confirm"] | false) || st->settings.push != Push::Auto;
      JsonObject d = meta["device"].to<JsonObject>();
      d["receivedAt"] = t;
      d["status"] = ask ? "pending" : "applied";
      d["appliedAt"] = ask ? 0u : t;
      d["remote"] = true;
      d["new"] = true;
      if (!writeJson(metaPath, meta)) continue;
      entries.emplace_back();
      e = &entries.back();
      fillEntry(n.v, meta.as<JsonObjectConst>(), *e);
      scanFolder(*e);
      ++created;
      LOG_INF("POSTER", "new poster %s (%s)", n.v, ask ? "pending" : "applied");
    } else {
      // A file whose sha256 changed is fetched again.
      if (readJson(metaPath, old, kMetaCap)) {
        for (JsonObjectConst f : meta["files"].as<JsonArrayConst>()) {
          const char* name = f["name"] | "";
          for (JsonObjectConst o : old["files"].as<JsonArrayConst>()) {
            if (strcmp(o["name"] | "", name) != 0) continue;
            if (strcmp(o["sha256"] | "", f["sha256"] | "") != 0) bobo::storage::remove((dir + "/" + name).c_str());
          }
        }
      }
      e->remote = true;
      deviceJson(*e, meta["device"].to<JsonObject>());
      if (!writeJson(metaPath, meta)) continue;
      fillEntry(n.v, meta.as<JsonObjectConst>(), *e);
      scanFolder(*e);
    }
    JsonArrayConst files = meta["files"].as<JsonArrayConst>();
    for (uint8_t i = 0; i < e->fileCount; ++i) {
      if (e->files[i].present || !neededFile(*e, i, today)) continue;
      JsonObjectConst f = files[i].as<JsonObjectConst>();
      const char* url = f["url"] | "";
      if (!url[0]) continue;
      out.emplace_back();
      Download& d = out.back();
      copyStr(d.id, sizeof(d.id), e->id);
      d.file = i;
      copyStr(d.name, sizeof(d.name), e->files[i].name);
      copyStr(d.sha256, sizeof(d.sha256), f["sha256"] | "");
      d.size = f["size"] | 0u;
      d.url = url;
    }
  }
  // Withdrawn in the cloud: stop showing (a poster the user set themselves stays).
  for (auto& e : entries) {
    if (!e.remote || e.userApplied || e.status == Status::Ended) continue;
    bool there = false;
    for (const Name& n : listed)
      if (!strcmp(n.v, e.id)) there = true;
    if (there) continue;
    LOG_INF("POSTER", "%s no longer listed: ended", e.id);
    e.status = Status::Ended;
    saveMeta(e);
  }
  ++gen;
  return created;
}

void fileReady(const char* id, const uint8_t file, const uint32_t bytes) {
  Guard g;
  if (!ensure()) return;
  Entry* e = findEntry(id);
  if (!e || file >= e->fileCount) return;
  e->files[file].present = true;
  e->bytes += bytes;
  if (e->remote && !e->ackedDownloaded) {
    queueAck(e->id, Ack::Downloaded);
    e->ackedDownloaded = true;
  }
  if (e->remote && e->status == Status::Applied && !e->ackedApplied) {
    queueAck(e->id, Ack::Applied);
    e->ackedApplied = true;
  }
  saveMeta(*e);
  saveState();
  ++gen;
}

int pendingAcks(PendingAck* out, const int max) {
  Guard g;
  if (!ensure()) return 0;
  const int n = std::min(max, st->ackCount);
  for (int i = 0; i < n; ++i) {
    copyStr(out[i].id, sizeof(out[i].id), st->acks[i].id);
    out[i].state = st->acks[i].state;
  }
  return n;
}

void ackSent(const char* id, const Ack state) {
  Guard g;
  if (!ensure()) return;
  int kept = 0;
  for (int i = 0; i < st->ackCount; ++i)
    if (!(st->acks[i].state == state && !strcmp(st->acks[i].id, id))) st->acks[kept++] = st->acks[i];
  if (kept == st->ackCount) return;
  st->ackCount = kept;
  saveState();
}

void noteSync(const bool ok) {
  Guard g;
  if (!ensure()) return;
  st->lastSync = now();
  st->lastSyncOk = ok;
  saveState();
  ++gen;
}

uint32_t lastSync() {
  Guard g;
  if (!ensure()) return 0;
  return st->lastSync;
}

}  // namespace poster
