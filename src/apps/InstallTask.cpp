#include "InstallTask.h"

#include "AppVersion.h"

#include <algorithm>
#include <cstring>

namespace apps::installtask {
namespace {

constexpr size_t kMaxIdBytes = 64;
constexpr size_t kMaxVersionBytes = 32;
constexpr size_t kMaxNameBytes = 64;

bool idChar(const char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}

bool hexChar(const char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

// At most maxBytes of text, cut on a UTF-8 character boundary.
std::string capped(const char* text, const size_t maxBytes) {
  size_t len = text ? strlen(text) : 0;
  if (len > maxBytes) {
    len = maxBytes;
    while (len > 0 && (static_cast<uint8_t>(text[len]) & 0xC0) == 0x80) --len;
  }
  return std::string(text ? text : "", len);
}

// millis() of a wait from nowMs; never 0, which means "now".
uint32_t dueAfter(const uint32_t nowMs, const uint32_t delayMs) {
  const uint32_t due = nowMs + delayMs;
  return due ? due : 1;
}

bool isDue(const uint32_t dueMs, const uint32_t nowMs) {
  return dueMs == 0 || static_cast<int32_t>(nowMs - dueMs) >= 0;
}

}  // namespace

bool validTaskId(const char* id) {
  const size_t len = id ? strlen(id) : 0;
  if (len == 0 || len > kMaxIdBytes) return false;
  return std::all_of(id, id + len, idChar);
}

bool isUuid(const char* id) {
  if (!id || strlen(id) != 36) return false;
  for (size_t i = 0; i < 36; ++i) {
    const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
    if (dash ? id[i] != '-' : !hexChar(id[i])) return false;
  }
  return true;
}

bool parse(JsonVariantConst task, InstallTask& out) {
  out = InstallTask{};
  if (strcmp(task["type"] | "", "install_app") != 0) return false;
  const char* id = task["id"] | "";
  JsonVariantConst payload = task["payload"];
  const char* appId = payload["appId"] | "";
  if (!validTaskId(id) || !validTaskId(appId)) return false;  // a UUID is hex digits and dashes
  JsonVariantConst version = payload["version"];
  if (!version.isNull()) {
    if (!version.is<const char*>()) return false;
    const char* v = version.as<const char*>();
    const size_t len = strlen(v);
    if (len > kMaxVersionBytes || std::any_of(v, v + len, [](char c) { return c <= ' ' || c > '~'; })) return false;
    out.version = v;
  }
  out.taskId = id;
  out.appId = appId;
  // Store ids are lowercase (apps::validId); a UUID's case carries no meaning.
  if (isUuid(appId))
    std::transform(out.appId.begin(), out.appId.end(), out.appId.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
  // The key into the catalog's `mine` and the card (absent in older tasks: the appId is used).
  const char* slug = payload["slug"] | "";
  if (slug[0] && !validSlug(slug)) {
    out = InstallTask{};
    return false;
  }
  out.slug = slug;
  out.mine = payload["mine"] | false;
  out.name = capped(payload["name"] | "", kMaxNameBytes);
  for (char& c : out.name)
    if (static_cast<uint8_t>(c) < 0x20) c = ' ';
  out.changelog = capped(payload["changelog"] | "", kMaxNameBytes * 4);
  return true;
}

bool validSlug(const char* id) {
  const size_t len = id ? strlen(id) : 0;
  if (len < 2 || len > 48) return false;
  if (!((id[0] >= 'a' && id[0] <= 'z') || (id[0] >= '0' && id[0] <= '9'))) return false;
  for (size_t i = 0; i < len; ++i) {
    const char c = id[i];
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return false;
  }
  return !strstr(id, "..");
}

Failure check(const Candidate& c, const int apiLevel, const int firmwareBuild, const uint64_t freeBytes) {
  if (!c.found) return Failure::NotFound;
  if (c.versionOrder < 0) return Failure::VersionMissing;
  if (firmwareBuild > 0 && c.minFirmwareBuild > firmwareBuild) return Failure::FirmwareTooOld;
  if (apiLevel > 0 && c.api > apiLevel) return Failure::ApiTooNew;
  if (freeBytes != kUnknownFree && freeBytes < uint64_t{c.size} + kSpareBytes) return Failure::NoSpace;
  return Failure::None;
}

bool transient(const Failure f) {
  return f == Failure::VersionMissing || f == Failure::Download || f == Failure::NoWifi;
}

uint32_t retryDelayMs(const uint8_t attempt) {
  if (attempt <= 1) return 60u * 1000;
  if (attempt == 2) return 5u * 60 * 1000;
  return 15u * 60 * 1000;
}

const char* failureText(const Failure f) {
  switch (f) {
    case Failure::None:
      return "";
    case Failure::NotFound:
      return "我的应用里没有它，或它不适用于这台设备";
    case Failure::VersionMissing:
      return "应用商店里还没有这个版本";
    case Failure::FirmwareTooOld:
      return "固件版本太旧，要先升级固件";
    case Failure::ApiTooNew:
      return "应用要求更新的固件 API";
    case Failure::NoSpace:
      return "SD 卡空间不足";
    case Failure::Download:
      return "下载或校验失败";
    case Failure::NoAccount:
      return "设备没有登录 BoBo 账号";
    case Failure::NoWifi:
      return "设备没有联网";
  }
  return "";
}

std::string releaseNote(const InstallTask& task, const std::string& version, const char* catalogNote) {
  const bool matches = !task.version.empty() && task.version == version && !task.changelog.empty();
  std::string line = capped(matches ? task.changelog.c_str() : catalogNote, kMaxNameBytes * 4);
  for (char& c : line)
    if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = ' ';
  const auto first = line.find_first_not_of(' ');
  return first == std::string::npos ? std::string() : line.substr(first, line.find_last_not_of(' ') - first + 1);
}

std::string doneText(const Done kind, const std::string& name, const std::string& version, const std::string& wanted,
                     const std::string& note) {
  std::string text = kind == Done::Already ? "已经装好了 " : kind == Done::Updated ? "已更新 " : "已安装 ";
  text += name;
  if (!version.empty()) text += " " + version;
  if (kind != Done::Already) {
    if (!wanted.empty() && compareVersions(version.c_str(), wanted.c_str()) > 0) text += "（比要求的 " + wanted + " 新）";
    if (!note.empty()) text += " · " + note;
  }
  return clipResult(text);
}

void dropLastChar(std::string& text) {
  size_t len = text.size();
  while (len > 0 && (static_cast<uint8_t>(text[len - 1]) & 0xC0) == 0x80) --len;  // continuation bytes
  if (len > 0) --len;                                                             // the lead byte
  while (len > 0 && text[len - 1] == ' ') --len;
  text.resize(len);
}

std::string clipResult(const std::string& text) { return capped(text.c_str(), kMaxResultBytes); }

Queue::Offer Queue::offer(const InstallTask& task) {
  if (findMutable(task.taskId) ||
      std::find(std::begin(remembered_), std::end(remembered_), task.taskId) != std::end(remembered_))
    return Offer::Known;
  if (entries_.size() >= kMaxEntries) return Offer::Full;  // sent again with the next check-in
  Entry entry;
  entry.task = task;
  entries_.push_back(std::move(entry));
  return Offer::Queued;
}

const Queue::Entry* Queue::next(const uint32_t nowMs) const {
  for (const Entry& e : entries_)
    if (isDue(e.dueMs, nowMs)) return &e;
  return nullptr;
}

const Queue::Entry* Queue::find(const std::string& taskId) const {
  for (const Entry& e : entries_)
    if (e.task.taskId == taskId) return &e;
  return nullptr;
}

Queue::Entry* Queue::findMutable(const std::string& taskId) {
  for (Entry& e : entries_)
    if (e.task.taskId == taskId) return &e;
  return nullptr;
}

Queue::Outcome Queue::installEnded(const std::string& taskId, const Failure failure, const std::string& result,
                                   const uint32_t nowMs) {
  Entry* e = findMutable(taskId);
  if (!e || e->decided) return Outcome::Gone;
  e->failure = failure;
  if (failure != Failure::None && transient(failure) && ++e->attempts < kMaxAttempts) {
    e->dueMs = dueAfter(nowMs, retryDelayMs(e->attempts));
    return Outcome::Retry;
  }
  e->decided = true;
  e->ok = failure == Failure::None;
  e->result = clipResult((e->ok || !result.empty()) ? result : std::string(failureText(failure)));
  e->dueMs = 0;
  return e->ok ? Outcome::Done : Outcome::Failed;
}

void Queue::reportEnded(const std::string& taskId, const bool sent, const uint32_t nowMs) {
  Entry* e = findMutable(taskId);
  if (!e) return;
  if (!sent) {
    e->dueMs = dueAfter(nowMs, kReportRetryMs);
    return;
  }
  remembered_[rememberedNext_] = taskId;
  rememberedNext_ = (rememberedNext_ + 1) % kRemembered;
  entries_.erase(entries_.begin() + (e - entries_.data()));
}

void Queue::postpone(const std::string& taskId, const uint32_t nowMs, const uint32_t delayMs) {
  if (Entry* e = findMutable(taskId)) e->dueMs = dueAfter(nowMs, delayMs);
}

}  // namespace apps::installtask
