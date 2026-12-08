#include "BoBoCloud.h"
#include "apps/WeReadInstall.h"

#include <ArduinoJson.h>
#include <HalMemory.h>
#include <HalPowerManager.h>
#include <bobo/storage.h>
#include <Logging.h>
#include <Memory.h>
#include <bobo/kv_store.h>
#include <bobo/net_http.h>
#include <bobo/net_wifi.h>
#include <esp_mac.h>
#include <esp_timer.h>
#include <bobo/os.h>
#include <http_parser.h>
#include <strings.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "BoBoCloudOrigin.h"
#include "CrossPointSettings.h"
#include "FirmwareBoardTag.h"
#if defined(BOBO_PLATFORM_SIFLI) && BOBO_PLATFORM_SIFLI
#include <bobo/sys.h>
#else
#include <esp_attr.h>
#include <esp_rtc_time.h>
#include <esp_system.h>
#endif
#include <bobo/net.h>
#include "OwnerEpoch.h"
#include "PetCloud.h"
#include "pet/PetHome.h"
#include "activities/reader/WeReadStreamer.h"
#include <SdPaths.h>
#include "components/CoverService.h"
#include "components/RemoteCoverImage.h"
#include "ai/CapsuleUpload.h"
#include "apps/InstallTaskRunner.h"
#include "diagnostics/SupportPolicy.h"
#include "diagnostics/SupportTrustRoots.h"
#include <bobo/net_https.h>
#include "media/CatalogCard.h"
#include "media/RadioWire.h"
#include "media/ResolvedSource.h"
#include "poster/PosterSync.h"
#include "reading/ReadingStats.h"
#include "util/PsramJson.h"
#include <bobo/time.h>
namespace bobocloud {
namespace {

constexpr const char* NVS_TOKEN = "token";
constexpr size_t MAX_RESPONSE = 16 * 1024;
// Cloud apps: tool results run to 64 KB of text plus the JSON envelope.
constexpr size_t MAX_APP_RESPONSE = 96 * 1024;
constexpr int APP_LIST_TIMEOUT_MS = 20000;
// The server gives one tool call ~25 s.
constexpr int APP_CALL_TIMEOUT_MS = 35000;
constexpr uint32_t APP_LOCK_WAIT_MS = 20000;
constexpr int PLANNER_TIMEOUT_MS = 20000;
// Capture uploads: the server transcribes (up to ~20 s) before it answers.
constexpr int UPLOAD_TIMEOUT_MS = 45000;
constexpr size_t UPLOAD_MIN_BYTES = 12;          // the BCAP header
constexpr size_t UPLOAD_MAX_BYTES = 512 * 1024;  // the server answers 413 above this
constexpr size_t PHOTO_MAX_BYTES = 2 * 1024 * 1024;  // capture-image: 413 above this
constexpr size_t UPLOAD_REPLY_CAP = 8 * 1024;    // {id, status, text}
constexpr uint32_t WORKER_STACK = 12 * 1024;  // the check-in's task (TLS)
// Another job's connection: the check-in joins it once that job has started.
constexpr uint32_t CONNECT_SETTLE_MS = 3000;
// A call brings the radio up when it is down (a direct join takes about a second).
constexpr uint32_t WIFI_WAIT_MS = 15000;
constexpr int CALL_TIMEOUT_MS = 30000;
// The check-in opens the background window while the device is awake (online mode): at
// boot, then every WINDOW_MS (the cloud shows a device online for 15 minutes after a
// check-in), or sooner when the radio is up for something else (NetworkStartup::due).
// 画报 and planner pulls ride the same window. A failed window is retried this much later.
constexpr uint32_t WINDOW_MS = 14 * 60 * 1000;
constexpr uint32_t WINDOW_RETRY_MS = 5 * 60 * 1000;

// The last check-in and the last window start survive a deep sleep (tick()): in RAM alone every wake found
// the window due at once, so each unlock brought Wi-Fi up for a check-in. Kept in RTC memory in the RTC
// timer's time (it runs through deep sleep); used only on a deep-sleep wake - a restart (an OTA, a
// maintenance reboot) checks in at boot as before.
#if !(defined(BOBO_PLATFORM_SIFLI) && BOBO_PLATFORM_SIFLI)
constexpr uint32_t RTC_CHECKIN_MAGIC = 0x424b4331;  // "BKC1"
RTC_NOINIT_ATTR uint32_t rtcCheckinMagic;
RTC_NOINIT_ATTR uint64_t rtcCheckinUs;  // the last successful check-in, 0 = none
RTC_NOINIT_ATTR uint64_t rtcWindowUs;   // the last window start, 0 = none

void rtcCheckinReady() {
  if (rtcCheckinMagic == RTC_CHECKIN_MAGIC) return;
  rtcCheckinUs = rtcWindowUs = 0;
  rtcCheckinMagic = RTC_CHECKIN_MAGIC;
}

void noteCheckinRtc() {
  rtcCheckinReady();
  rtcCheckinUs = esp_rtc_get_time_us();
}

void noteWindowRtc() {
  rtcCheckinReady();
  rtcWindowUs = esp_rtc_get_time_us();
}

// A stamp from before the deep sleep as a millis() stamp of this boot (unsigned: it may lie before the
// boot, as due() and the retry test expect); 0 for none, a cold boot or a restart, or a day or more ago.
uint32_t carriedMs(const uint64_t& stampUs) {
  if (esp_reset_reason() != ESP_RST_DEEPSLEEP) return 0;
  rtcCheckinReady();
  const uint64_t nowUs = esp_rtc_get_time_us();
  if (!stampUs || stampUs > nowUs) return 0;
  const uint64_t ageMs = (nowUs - stampUs) / 1000;
  if (ageMs >= 24ULL * 60 * 60 * 1000) return 0;
  const uint32_t ms = bobo::time::millis() - static_cast<uint32_t>(ageMs);
  return ms ? ms : 1;
}
uint32_t carriedCheckinMs() { return carriedMs(rtcCheckinUs); }
uint32_t carriedWindowMs() { return carriedMs(rtcWindowUs); }
#else
void noteCheckinRtc() {}
void noteWindowRtc() {}
uint32_t carriedCheckinMs() { return 0; }
uint32_t carriedWindowMs() { return 0; }
#endif

std::mutex stateMutex;  // 保护 state / token / heartbeatSeconds
std::mutex netMutex;    // 同一时间只跑一个云端请求
Status state;
std::string token;
bool tokenLoaded = false;
uint32_t heartbeatSeconds = 600;
bool bootReported = false;

std::atomic<bool> workerRunning{false};
std::atomic<bool> busy{false};
char hwId[20] = {};

// Account fields survive reboots so the Me page shows the bound account
// before (or without) the next check-in.
constexpr const char* NVS_BOUND = "bound";
constexpr const char* NVS_OWNER = "owner";
constexpr const char* NVS_AVATAR = "avatar";       // avatar URL last reported
constexpr const char* NVS_AVATAR_DL = "avatarDl";  // avatar URL whose image is cached
constexpr const char* NVS_CHANNEL = "channel";
constexpr const char* NVS_OWNER_ID = "ownerId";
constexpr const char* NVS_OWNER_USER = "ownerUser";

// accountGeneration(): bumped whenever the account fields may have changed.
std::atomic<uint32_t> accountGen{1};
// ownerEpoch() (OwnerEpoch.h): bumped only when the owner itself changed.
// Written under stateMutex, read lock-free.
std::atomic<uint32_t> ownerGen{1};
#if !defined(BOBO_DEV_TOOLS) || BOBO_DEV_TOOLS
std::atomic<uint32_t> devCheckinTouches{0};
#endif

// The caller holds stateMutex.
OwnerIdentity ownerIdentityLocked() { return {state.bound, state.ownerId, state.ownerUsername}; }
void noteOwnerLocked(const OwnerIdentity& before) {
  uint32_t epoch = ownerGen.load();
  if (advanceOwnerEpoch(epoch, before, ownerIdentityLocked())) {
    ownerGen.store(epoch);
    LOG_INF("BOBO", "owner changed (epoch %lu)", static_cast<unsigned long>(epoch));
  }
}
#if BOBO_SYNC_V1
// S2: protected by stateMutex; zero means no unconsumed window.
uint32_t syncCheckinGen = 0;
uint64_t syncOpenedAtMs = 0;
#endif

std::string loadToken() {
  if (!origin::configured) return {};
  std::lock_guard<std::mutex> lock(stateMutex);
  if (!tokenLoaded) {
    bobo::storage::kv::Store prefs;
    if (prefs.begin(origin::kvNamespace, true)) {
      token = prefs.getString(NVS_TOKEN, "").c_str();
      state.bound = prefs.getBool(NVS_BOUND, false);
      state.ownerName = prefs.getString(NVS_OWNER, "").c_str();
      state.ownerAvatarUrl = prefs.getString(NVS_AVATAR, "").c_str();
      state.channel = prefs.getString(NVS_CHANNEL, "").c_str();
      state.ownerId = prefs.getString(NVS_OWNER_ID, "").c_str();
      state.ownerUsername = prefs.getString(NVS_OWNER_USER, "").c_str();
      prefs.end();
    }
    tokenLoaded = true;
    state.registered = !token.empty();
  }
  return token;
}

// The account fields of `s` into NVS (the caller holds stateMutex).
void saveAccount(const Status& s) {
  if (!origin::configured) return;
  bobo::storage::kv::Store prefs;
  if (!prefs.begin(origin::kvNamespace, false)) return;
  prefs.putBool(NVS_BOUND, s.bound);
  prefs.putString(NVS_OWNER, s.ownerName.c_str());
  prefs.putString(NVS_AVATAR, s.ownerAvatarUrl.c_str());
  if (!s.channel.empty()) prefs.putString(NVS_CHANNEL, s.channel.c_str());
  prefs.putString(NVS_OWNER_ID, s.ownerId.c_str());
  prefs.putString(NVS_OWNER_USER, s.ownerUsername.c_str());
  prefs.end();
}

// The account's id and username from a check-in (or a sign-in) answer. A cloud that
// does not send the id yet keeps the one a sign-in stored, as long as the username
// says it is the same account.
void setOwnerIds(const bool bound, const char* id, const char* username) {
  state.liveOwnerId = bound && id && id[0];
  if (!bound) {
    state.ownerId.clear();
    state.ownerUsername.clear();
    return;
  }
  if (id && id[0])
    state.ownerId = id;
  else if (state.ownerUsername != (username ? username : ""))
    state.ownerId.clear();
  state.ownerUsername = username ? username : "";
}

uint8_t channelBit(const char* channel) {
  if (strcmp(channel, "stable") == 0) return 1;
  if (strcmp(channel, "beta") == 0) return 2;
  if (strcmp(channel, "dev") == 0) return 4;
  return 0;
}

// Fetch the bound account's avatar into the cover cache when its URL changed.
void refreshAvatar(const std::string& avatarUrl) {
  if (!origin::configured || avatarUrl.empty()) return;
  const auto dir = origin::avatarCacheDir();
  std::string cachedFor;
  {
    bobo::storage::kv::Store prefs;
    if (prefs.begin(origin::kvNamespace, true)) {
      cachedFor = prefs.getString(NVS_AVATAR_DL, "").c_str();
      prefs.end();
    }
  }
  if (cachedFor == avatarUrl && !ui::CoverService::cachedCoverPath(dir).empty()) return;
  if (bobo::storage::ensureDirectoryExists(sdpaths::kDataDir) &&
      ui::CoverService::downloadImage(dir, avatarUrl, false, nullptr, /*refresh=*/true)) {
    bobo::storage::kv::Store prefs;
    if (prefs.begin(origin::kvNamespace, false)) {
      prefs.putString(NVS_AVATAR_DL, avatarUrl.c_str());
      prefs.end();
    }
    LOG_INF("BOBO", "avatar cached");
  }
}

void saveToken(const std::string& value) {
  if (!origin::configured) return;
  bobo::storage::kv::Store prefs;
  if (prefs.begin(origin::kvNamespace, false)) {
    prefs.putString(NVS_TOKEN, value.c_str());
    prefs.end();
  }
  std::lock_guard<std::mutex> lock(stateMutex);
  token = value;
  tokenLoaded = true;
  state.registered = !value.empty();
}

std::string url(const char* path) { return origin::configured ? std::string(BOBO_CLOUD_URL) + path : std::string(); }

// 发请求并解析 JSON。返回 HTTP 状态码，-1 表示传输失败或响应不是 JSON。
int appRequest(const char* method, const std::string& path, const std::string& body, int timeoutMs, JsonDocument& doc,
               size_t cap = MAX_APP_RESPONSE, bool withToken = true);

int call(const char* method, const char* path, const std::string& body, bool withToken, JsonDocument& doc) {
  return appRequest(method, path, body, CALL_TIMEOUT_MS, doc, MAX_RESPONSE, withToken);
}

// Every cloud call: verified TLS through McpHttp (one connection kept alive across a
// window's calls) and the response in a PSRAM buffer of `cap` bytes.
int appRequest(const char* method, const std::string& path, const std::string& body, const int timeoutMs,
               JsonDocument& doc, const size_t cap, const bool withToken) {
  if (!origin::configured) return -1;
  std::vector<bobo::net::https::Header> headers;
  const bool appTools = path.starts_with("/api/device/v1/apps/");
  headers.reserve(appTools ? 4 : 3);
  headers.push_back({"Content-Type", "application/json"});
  headers.push_back({"Accept", "application/json"});
  if (appTools) headers.push_back({"X-BoBo-WeRead-Installed", weread::installed() ? "1" : "0"});
  if (withToken) {
    const std::string t = loadToken();
    if (!t.empty()) headers.push_back({"Authorization", "Bearer " + t});
  }
  auto buffer = HalMemory::allocatePsram(cap);
  if (!buffer) {
    LOG_ERR("BOBO", "OOM: %u byte app response buffer", static_cast<unsigned>(cap));
    return -1;
  }
  size_t used = 0;
  bool overflow = false;
  int status = 0;
  const bool completed = bobo::net::https::stream(
      method, url(path.c_str()), headers, body, timeoutMs,
      [&](const uint8_t* data, size_t len) {
        if (len > cap - used) {
          overflow = true;
          return false;
        }
        memcpy(buffer.get() + used, data, len);
        used += len;
        return true;
      },
      nullptr, status);
  if (!completed || overflow) {
    LOG_ERR("BOBO", "%s %s failed: status=%d overflow=%d", method, path.c_str(), status, overflow);
    return -1;
  }
  doc.clear();
  // Tool input schemas nest deeper than ArduinoJson's default limit of 10.
  if (used && deserializeJson(doc, reinterpret_cast<const char*>(buffer.get()), used,
                              DeserializationOption::NestingLimit(32)) != DeserializationError::Ok) {
    LOG_ERR("BOBO", "%s %s: bad JSON (status %d, %u bytes)", method, path.c_str(), status, static_cast<unsigned>(used));
    return -1;
  }
  return status;
}

// One capture-audio POST streaming `file` from its current position; the reply
// lands in a small PSRAM buffer. HTTP status, or -1 on transport failure/cancel.
// `capture`: its X-Capture-* headers (ai/CapsuleUpload.h).
int uploadOnce(bobo::storage::File& file, const size_t size,
               const std::vector<voice::capsule::UploadHeader>& capture, JsonDocument& doc,
               const std::atomic<bool>* cancelled) {
  if (!origin::configured) return -1;
  std::vector<bobo::net::https::Header> headers;
  headers.reserve(capture.size() + 3);
  headers.push_back({"Content-Type", "application/octet-stream"});
  headers.push_back({"Accept", "application/json"});
  for (const auto& h : capture) headers.push_back({h.first, h.second});
  const std::string t = loadToken();
  if (!t.empty()) headers.push_back({"Authorization", "Bearer " + t});
  auto reply = HalMemory::allocatePsram(UPLOAD_REPLY_CAP);
  if (!reply) {
    LOG_ERR("BOBO", "OOM: %u byte upload reply buffer", static_cast<unsigned>(UPLOAD_REPLY_CAP));
    return -1;
  }
  size_t used = 0;
  int status = 0;
  const bool completed = bobo::net::https::streamBody(
      "POST", url("/api/device/v1/planner/capture-audio"), headers, size,
      [&file, cancelled](uint8_t* buf, size_t cap) {
        return cancelled && cancelled->load() ? -1 : file.read(buf, cap);
      },
      UPLOAD_TIMEOUT_MS,
      [&reply, &used](const uint8_t* data, size_t len) {
        // The status decides the outcome; reply bytes past the cap are dropped.
        const size_t n = std::min(len, UPLOAD_REPLY_CAP - used);
        memcpy(reply.get() + used, data, n);
        used += n;
        return true;
      },
      nullptr, status);
  if (!completed) return -1;
  doc.clear();
  if (used && deserializeJson(doc, reinterpret_cast<const char*>(reply.get()), used) != DeserializationError::Ok)
    doc.clear();
  return status;
}

// netMutex for a foreground call that should not wait forever behind a slow one.
bool lockWithin(std::unique_lock<std::mutex>& lock, const uint32_t ms, const std::atomic<bool>* cancelled = nullptr) {
  const uint32_t began = bobo::time::millis();
  while (!lock.try_lock()) {
    if ((cancelled && cancelled->load()) || bobo::time::millis() - began > ms) return false;
    bobo::os::sleep_ms(20);
  }
  return !cancelled || !cancelled->load();
}

// Room for a cloud request on a task already running (its stack is taken): internal RAM for
// TLS and the radio (NetworkStartup), so deferrable work never starves the foreground's TLS.
bool heapOk() { return bobo::net::backgroundHeapOk(0); }

// The report's HTTP status, -1 on a transport failure.
int ackTask(const char* id, bool ok, const char* result) {
  JsonDocument req;
  req["status"] = ok ? "done" : "failed";
  req["result"] = result;
  std::string body;
  serializeJson(req, body);
  JsonDocument resp;
  char path[96];
  snprintf(path, sizeof(path), "/api/device/v1/tasks/%s", id);
  return call("POST", path, body, true, resp);
}

#if BOBO_PET_HOME  // the pet's cloud level-up (2.6: off, pet/PetHome.h - no pet traffic at all)
// Pet level-up (PetCloud.h): the pending request and the last outcome. On the heap
// (PSRAM where present: CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=16) and only while there is
// a pending request or an outcome the pet pump has not taken; static DRAM keeps one
// pointer (3.97: ~190 B less than two static structs).
struct PetMailbox {
  PetLevelUp request;
  PetOutcome outcome;
  bool hasOutcome = false;
};
std::mutex petMutex;
std::unique_ptr<PetMailbox> petBox;  // guarded by petMutex
bool petRefused = false;  // 400/401/403: not resent until a restart (logged, not replayed)

// The caller holds petMutex. Null only when the allocation failed.
PetMailbox* petBoxLocked() {
  if (!petBox) {
    petBox = makeUniqueNoThrow<PetMailbox>();
    if (!petBox) LOG_ERR("BOBO", "pet level-up: no memory for the mailbox");
  }
  return petBox.get();
}

// The caller holds petMutex: give the memory back once nothing is pending.
void releaseIdlePetBoxLocked() {
  if (petBox && !petBox->request.valid && !petBox->hasOutcome) petBox.reset();
}
#endif  // BOBO_PET_HOME

// 小智激活码（等待绑定时非空）与“尽快上报一次”的请求。
std::mutex xiaozhiMutex;
std::string xiaozhiCode;
std::atomic<bool> reportSoon{false};
std::atomic<bool> forceReport{false};

bool checkinLocked(const char* kind) {
  JsonDocument req;
  req["hardwareId"] = hardwareId();
  req["board"] = std::string(board_tag::boardName(), board_tag::boardNameLen());
#if defined(BOBO_PLATFORM_SIFLI) && BOBO_PLATFORM_SIFLI
  req["chip"] = bobo::sys::chip_model();  // e.g. "SF32LB57"
#elif CONFIG_IDF_TARGET_ESP32S31
  req["chip"] = "ESP32-S31";
#else
  req["chip"] = "ESP32-S3";
#endif
  req["firmwareVersion"] = BOBO_FIRMWARE_VERSION;
  req["firmwareBuild"] = BOBO_FIRMWARE_BUILD;
  req["kind"] = kind;
  JsonObject st = req["state"].to<JsonObject>();
  st["battery"] = powerManager.getBatteryPercentage();
  st["rssi"] = bobo::net::wifi::rssi();
  st["heapFree"] = HalMemory::getInternalHeap().freeBytes;
  st["networkMode"] = SETTINGS.wereadNetworkMode == CrossPointSettings::WEREAD_NETWORK_ONLINE ? "online" : "offline";
  st["uptimeSeconds"] = bobo::time::millis() / 1000;
  st["coreVersion"] = CROSSPOINT_VERSION;
  {
    std::lock_guard<std::mutex> lock(xiaozhiMutex);
    if (!xiaozhiCode.empty()) st["xiaozhiActivation"]["code"] = xiaozhiCode;
  }
  std::string body;
  serializeJson(req, body);

  JsonDocument resp;
  const int status = call("POST", "/api/device/v1/checkin", body, true, resp);
  if (status != 200) {
    LOG_ERR("BOBO", "checkin failed: status=%d error=%s", status, resp["error"] | "");
    std::lock_guard<std::mutex> lock(stateMutex);
    state.lastCheckinOk = false;
    return false;
  }
  const char* issued = resp["deviceToken"] | "";
  if (issued[0]) {
    saveToken(issued);
    LOG_INF("BOBO", "device token issued");
  }
  bool bound, hasUpdate;
  std::string avatar;
  {
    std::lock_guard<std::mutex> lock(stateMutex);
    const OwnerIdentity ownerBefore = ownerIdentityLocked();
    state.lastCheckinOk = true;
    state.lastCheckinMs = bobo::time::millis();
    noteCheckinRtc();
    state.bound = resp["device"]["bound"] | false;
    state.ownerName = resp["device"]["owner"]["displayName"] | "";
    state.ownerAvatarUrl = resp["device"]["owner"]["avatarUrl"] | "";
    state.deviceName = resp["device"]["name"] | "";
    setOwnerIds(state.bound, resp["device"]["owner"]["id"] | "", resp["device"]["owner"]["username"] | "");
    state.channel = resp["device"]["channel"] | state.channel.c_str();
    if (resp["device"]["channels"].is<JsonArrayConst>()) {
      state.channelMask = 0;
      for (const char* c : resp["device"]["channels"].as<JsonArrayConst>()) state.channelMask |= channelBit(c ? c : "");
    }
    saveAccount(state);
    avatar = state.bound ? state.ownerAvatarUrl : std::string();
    JsonVariantConst update = resp["update"];
    state.updateAvailable = !update.isNull();
    state.updateVersion = update["version"] | "";
    state.updateBuild = update["build"] | 0;
    heartbeatSeconds = resp["heartbeatSeconds"] | 600;
    bound = state.bound;
    hasUpdate = state.updateAvailable;
    // Observers must never see a new owner with the previous generation.
    accountGen.fetch_add(1);
    noteOwnerLocked(ownerBefore);  // Only a real owner change fences pet/AI work
#if BOBO_SYNC_V1
    syncCheckinGen = 0;
#endif
  }
  LOG_INF("BOBO", "checkin ok (%s): bound=%d update=%d", kind, bound, hasUpdate);

  refreshAvatar(avatar);

  // 任务：ota_check（上报结果里已经带了更新信息）、poster_sync（拉一次画报）和 install_app（装一个应用），
  // 其余回报不支持。
  bool posterTask = false;
  for (JsonObjectConst task : resp["tasks"].as<JsonArrayConst>()) {
    const char* id = task["id"] | "";
    const char* type = task["type"] | "";
    if (!id[0]) continue;
    if (strcmp(type, "ota_check") == 0) {
      ackTask(id, true, hasUpdate ? "update available" : "up to date");
    } else if (strcmp(type, "poster_sync") == 0) {
      posterTask = true;
      ackTask(id, true, "pull queued");
    } else if (strcmp(type, "install_app") == 0) {
      // 只排进队列：主循环另起任务去装，装完再回报（apps/InstallTaskRunner.h）。任务每次签到都重发，
      // 直到回报为止，同一个任务只排一次。
      const apps::installtask::Accept accepted = apps::installtask::accept(task);
      if (accepted == apps::installtask::Accept::Invalid)
        ackTask(id, false, apps::installtask::kInvalidResult);
      else if (accepted == apps::installtask::Accept::Unsupported)
        ackTask(id, false, "unsupported by this firmware");
    } else {
      ackTask(id, false, "unsupported by this firmware");
    }
  }
  // 画报跟着签到拉取：只记一笔，主循环另起任务去拉（这里还占着 netMutex）。
  poster::sync::onCheckin(posterTask);
  // 阅读统计 uploads what the cloud does not have in this window too.
  readingstats::onCheckin();
#if BOBO_SYNC_V1
  // netMutex is held. Publish only a signal; no SD, callbacks, or recursive HTTP.
  const char* confirmedOwner = resp["device"]["owner"]["id"] | "";
  if (bound && strlen(confirmedOwner) == 36) {
    std::lock_guard<std::mutex> lock(stateMutex);
    syncOpenedAtMs = static_cast<uint64_t>(esp_timer_get_time()) / 1000;
    syncCheckinGen = accountGen.load();
  }
#endif
  return true;
}

#if BOBO_PET_HOME
// A pending pet level-up goes in the window the check-in just opened (the cloud's
// POST /api/device/v1/pet/level-up). Caller holds netMutex.
void petLevelUpLocked() {
  PetLevelUp q;
  {
    std::lock_guard<std::mutex> lock(petMutex);
    if (!petBox || !petBox->request.valid || petRefused) return;
    q = petBox->request;
  }
  {
    std::lock_guard<std::mutex> lock(stateMutex);
    if (!state.bound || state.ownerId != q.ownerId) return;  // not this owner's request any more
  }
  JsonDocument req;
  req["opId"] = q.opId;
  req["ownerId"] = q.ownerId;
  req["deviceId"] = hardwareId();
  req["currentFormId"] = q.currentFormId;
  req["level"] = q.level;
  req["affection"] = q.affection;
  JsonObject h = req["habits"].to<JsonObject>();
  h["schema"] = 1;
  h["asOfLocalDay"] = q.asOfLocalDay;
  h["days"] = 14;
  h["readingMinutes"] = q.readingMinutes;
  h["nightPercent"] = q.nightPercent;
  h["readingDays"] = q.readingDays;
  h["streakDays"] = q.streakDays;
  h["booksFinished"] = 0;          // not tracked on the device yet
  h["longestSessionMinutes"] = 0;  // not tracked on the device yet
  h["notes"] = 0;
  h["careDays"] = q.careDays;
  h["chatDays"] = q.chatDays;
  h["pomodoros"] = 0;
  h["aiChats"] = q.aiChats;
  h["listens"] = 0;
  std::string body;
  serializeJson(req, body);
  JsonDocument resp;
  const int status = call("POST", "/api/device/v1/pet/level-up", body, true, resp);
  PetOutcome o;
  o.ownerId = q.ownerId;
  o.opId = q.opId;
  o.status = status;
  if (status == 200 || status == 422) {
    const int level = resp["level"] | -1;
    o.form = resp["formId"] | "";
    o.decided = level >= 0 && level <= 6 && !o.form.empty();
    o.level = o.decided ? static_cast<uint8_t>(level) : 0;
    o.settled = true;
  } else if (status == 409 || status == 400 || status == 401 || status == 403) {
    o.settled = true;
    if (status != 409) {
      std::lock_guard<std::mutex> lock(petMutex);
      petRefused = true;
    }
  } else {
    LOG_INF("BOBO", "pet level-up: status=%d, same opId next window", status);
    return;  // network, 5xx, 429: the same request next window
  }
  LOG_INF("BOBO", "pet level-up: status=%d level=%d form=%s error=%s", status, o.decided ? o.level : -1,
          o.form.c_str(), resp["error"] | "");
  offerPetOutcome(o);
}
#endif  // BOBO_PET_HOME

void worker(void*) {
  // The window: the radio comes up here when it is down. One attempt: it holds the
  // network-job slot, so it never pauses for a retry (a failed window is retried
  // WINDOW_RETRY_MS later).
  bobo::net::Lease wifi(false);
  do {
    // Room first: a deferred check-in neither brings the radio up nor keeps it from idling.
    if (!heapOk()) {
      LOG_INF("BOBO", "heap low, checkin deferred to the next window");
      break;
    }
    if (!wifi.wait(WIFI_WAIT_MS)) break;
    {
      std::lock_guard<std::mutex> lock(netMutex);
      {
        // 前台（BoBo 账号页、OTA 页）刚上报过就不再重复。
        std::lock_guard<std::mutex> s(stateMutex);
        if (state.lastCheckinOk && bobo::time::millis() - state.lastCheckinMs < 10000 && !forceReport.load()) break;
      }
      const char* kind = bootReported ? "online" : "boot";
      if (!checkinLocked(kind)) break;
      bootReported = true;
      forceReport.store(false);
#if BOBO_PET_HOME
      petLevelUpLocked();  // Only when a level-up waits; same window, no extra wake-up
#endif
    }
    // Only an opened catalog joins this window. No TLS during a local browse.
    media::catalog::refreshInWindow([](std::string_view cursor, JsonDocument& page) {
      std::unique_lock<std::mutex> lock(netMutex, std::try_to_lock);
      if (!lock.owns_lock() || busy.load() || loadToken().empty()) return -1;
      std::string path = "/api/device/v1/media/catalog?limit=16";
      if (!cursor.empty()) {
        if (!media::catalog::validCursor(cursor)) return -1;
        path += "&since=";
        path.append(cursor.data(), cursor.size());
      }
      return appRequest("GET", path, {}, 8000, page, 24 * 1024);
    });
  } while (false);
  wifi.release();  // vTaskDelete() never returns to run the destructor
  bobo::net::endJob();
  workerRunning.store(false);
  bobo::os::task_exit();
}

void startWorker() {
  if (workerRunning.exchange(true)) return;
  if (!bobo::os::spawn({"BoBoCloud", WORKER_STACK, 1, bobo::os::Core::Background}, worker, nullptr)) {
    LOG_ERR("BOBO", "cannot start worker");
    workerRunning.store(false);
    bobo::net::endJob();
  }
}

}  // namespace

const char* hardwareId() {
  if (!hwId[0]) {
    uint8_t mac[6] = {};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(hwId, sizeof(hwId), "bobo-%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  }
  return hwId;
}

void setXiaozhiActivation(const char* code) {
  if (!origin::configured) return;
  {
    std::lock_guard<std::mutex> lock(xiaozhiMutex);
    if (xiaozhiCode == (code ? code : "")) return;
    xiaozhiCode = code ? code : "";
  }
  forceReport.store(true);
  reportSoon.store(true);
}

const char* firmwareVersion() { return BOBO_FIRMWARE_VERSION; }
int firmwareBuild() { return BOBO_FIRMWARE_BUILD; }

void tick() {
  if (!origin::configured) return;
  static bool wasConnected = false;
  static uint32_t connectedAt = 0;
  static uint32_t lastWindow = 0;  // the last worker start
  // The check-in before a deep sleep, in this boot's millis() (0: none), and that sleep's last window:
  // a wake respects WINDOW_MS / WINDOW_RETRY_MS instead of finding the window due at once.
  static uint32_t carriedCheckin = 0;
  static bool carriedLoaded = false;
  if (!carriedLoaded) {
    carriedLoaded = true;
    carriedCheckin = carriedCheckinMs();
    lastWindow = carriedWindowMs();
  }
  const bool connected = bobo::net::online();
  const uint32_t now = bobo::time::millis();
  if (connected && !wasConnected) connectedAt = now;
  wasConnected = connected;
  // Not beside a transfer of the 微信读书 streamer: the window waits here, the job slot stays free.
  if (workerRunning.load() || busy.load() || WeReadStreamer::networkBusy()) return;
  uint32_t last, interval;
  {
    std::lock_guard<std::mutex> lock(stateMutex);
    last = state.lastCheckinMs ? state.lastCheckinMs : carriedCheckin;
    interval = std::max<uint32_t>(heartbeatSeconds * 1000UL, WINDOW_MS);
  }
  // A forced report (a binding in progress) goes now; otherwise the window is due.
  const bool soon = reportSoon.load();
  if (!soon && (!bobo::net::due(last, interval) || (lastWindow && now - lastWindow < WINDOW_RETRY_MS)))
    return;
  if (connected ? now - connectedAt < CONNECT_SETTLE_MS : !soon && !bobo::net::backgroundAllowed()) return;
  // One background network job at a time (worker stacks and TLS side by side exhaust internal
  // RAM), none during a voice chat; behind another job the radio's window stays open.
  if (!bobo::net::tryJob(WORKER_STACK)) {
    bobo::net::keepWindow();
    return;
  }
  reportSoon.store(false);
  lastWindow = now | 1;
  noteWindowRtc();
  startWorker();
}

Status status() {
  loadToken();
  std::lock_guard<std::mutex> lock(stateMutex);
  return state;
}

bool checkin(const char* kind) {
  if (!origin::configured) return false;
  bobo::net::Lease wifi;
  if (!wifi.wait(WIFI_WAIT_MS)) return false;
  std::lock_guard<std::mutex> lock(netMutex);
  const bool ok = checkinLocked(kind);
  if (ok) bootReported = true;
  return ok;
}

int checkUpdate(UpdateInfo& out) {
  if (!origin::configured) {
    out = {};
    return -1;
  }
  bobo::net::Lease wifi;
  if (!wifi.wait(WIFI_WAIT_MS)) return -1;
  std::lock_guard<std::mutex> lock(netMutex);
  if (loadToken().empty() && !checkinLocked(bootReported ? "online" : "boot")) return -1;
  JsonDocument resp;
  int status = call("GET", "/api/device/v1/ota/check", "", true, resp);
  if (status == 401 && checkinLocked("online")) status = call("GET", "/api/device/v1/ota/check", "", true, resp);
  if (status != 200) {
    LOG_ERR("BOBO", "ota check failed: status=%d", status);
    return -1;
  }
  JsonVariantConst u = resp["update"];
  if (u.isNull()) return 0;
  out.releaseId = u["releaseId"] | "";
  out.version = u["version"] | "";
  out.title = u["title"] | "";
  out.notes = u["notes"] | "";
  out.channel = u["channel"] | "";
  out.url = u["url"] | "";
  out.sha256 = u["sha256"] | "";
  out.build = u["build"] | 0;
  out.size = u["size"] | 0;
  out.mandatory = u["mandatory"] | false;
  return out.url.empty() || out.size == 0 ? -1 : 1;
}

void reportOta(const std::string& releaseId, const char* st, int toBuild, const char* error) {
  if (!origin::configured) return;
  JsonDocument req;
  req["releaseId"] = releaseId;
  req["status"] = st;
  req["toBuild"] = toBuild;
  req["error"] = error ? error : "";
  std::string body;
  serializeJson(req, body);
  bobo::net::Lease wifi;
  if (!wifi.wait(WIFI_WAIT_MS)) return;
  std::lock_guard<std::mutex> lock(netMutex);
  JsonDocument resp;
  call("POST", "/api/device/v1/ota/report", body, true, resp);
}

bool reportTask(const char* id, const bool ok, const char* result) {
  if (!origin::configured) return false;
  if (!id || !id[0]) return false;
  bobo::net::Lease wifi;
  if (!wifi.wait(WIFI_WAIT_MS)) return false;
  std::lock_guard<std::mutex> lock(netMutex);
  if (loadToken().empty()) return false;
  int status = ackTask(id, ok, result ? result : "");
  if (status == 401 && checkinLocked("online")) status = ackTask(id, ok, result ? result : "");
  if (status >= 200 && status < 300) return true;
  // Refused for good (the task is gone, or the body is not taken): sending it again changes nothing.
  if (status >= 400 && status < 500 && status != 401 && status != 408 && status != 429) {
    LOG_ERR("BOBO", "task %s: report refused (HTTP %d)", id, status);
    return true;
  }
  return false;
}

bool aiGateway(std::string& gatewayUrl, std::string& authorization) {
  // No check-in here: this runs on the UI task when a chat starts, and the
  // boot check-in has registered the device long before.
  const std::string t = loadToken();
  if (t.empty()) {
    gatewayUrl.clear();
    authorization.clear();
    return false;
  }
  std::string base = BOBO_CLOUD_URL;
  if (base.rfind("https://", 0) == 0) base.replace(0, 8, "wss://");
  gatewayUrl = base + "/api/ai/v1/realtime";
  authorization = "Bearer " + t;
  return true;
}

std::string authorization() {
  const std::string t = loadToken();
  return t.empty() ? std::string() : "Bearer " + t;
}

int aiAccount(AiAccount& out) {
  out = AiAccount{};
  if (!origin::configured) return -1;
  bobo::net::Lease wifi;
  if (!wifi.wait(WIFI_WAIT_MS)) return -1;
  std::lock_guard<std::mutex> lock(netMutex);
  if (loadToken().empty() && !checkinLocked(bootReported ? "online" : "boot")) return -1;
  JsonDocument resp;
  int status = call("GET", "/api/device/v1/ai", "", true, resp);
  if (status == 401 && checkinLocked("online")) status = call("GET", "/api/device/v1/ai", "", true, resp);
  if (status == 200) {
    out.canStart = resp["canStart"] | false;
    out.balance = resp["balance"]["text"] | "";
    for (JsonObjectConst provider : resp["providers"].as<JsonArrayConst>()) {
      AiService service;
      service.slug = provider["slug"] | "";
      if (service.slug.empty()) continue;
      service.name = provider["name"] | service.slug.c_str();
      for (JsonObjectConst v : provider["voices"].as<JsonArrayConst>()) {
        const char* id = v["id"] | "";
        if (*id) service.voiceList.push_back({id, v["name"] | id});
      }
      // 没有 features 的旧服务器只提供阶跃星辰（音色、联网搜索、工具都支持）。
      JsonObjectConst features = provider["features"];
      const bool known = !features.isNull();
      service.voices = known ? (features["voices"] | false) : !service.voiceList.empty();
      service.webSearch = known ? (features["webSearch"] | false) : service.slug == "stepfun";
      service.tools = known ? (features["tools"] | false) : true;
      out.services.push_back(std::move(service));
    }
  }
  return status;
}

int appsList(const char* query, JsonDocument& out) {
  if (!origin::configured) return -1;
  bobo::net::Lease wifi;
  if (!wifi.wait(WIFI_WAIT_MS)) return -1;
  std::unique_lock<std::mutex> lock(netMutex, std::defer_lock);
  if (!lockWithin(lock, APP_LOCK_WAIT_MS)) return -1;
  if (loadToken().empty() && !checkinLocked(bootReported ? "online" : "boot")) return -1;
  const std::string path = std::string("/api/device/v1/apps/cloud") + (query ? query : "");
  int status = appRequest("GET", path, std::string(), APP_LIST_TIMEOUT_MS, out);
  if (status == 401 && checkinLocked("online"))
    status = appRequest("GET", path, std::string(), APP_LIST_TIMEOUT_MS, out);
  if (status != 200) LOG_ERR("BOBO", "apps list failed: status=%d error=%s", status, out["error"] | "");
  return status;
}

int appCall(const std::string& tool, const std::string& argsJson, const std::string& selectJson, const size_t maxChars,
            AppCallResult& out) {
  out = AppCallResult{};
  if (!origin::configured) return -1;
  std::string body;
  {
    JsonDocument req(psramJson());
    req["tool"] = tool;
    req["args"] = serialized(argsJson.empty() ? std::string("{}") : argsJson);
    if (!selectJson.empty()) req["select"] = serialized(selectJson);
    if (maxChars > 0) req["maxChars"] = maxChars;
    serializeJson(req, body);
  }
  bobo::net::Lease wifi;
  if (!wifi.wait(WIFI_WAIT_MS)) return -1;
  std::unique_lock<std::mutex> lock(netMutex, std::defer_lock);
  if (!lockWithin(lock, APP_LOCK_WAIT_MS)) return -1;
  if (loadToken().empty() && !checkinLocked(bootReported ? "online" : "boot")) return -1;
  JsonDocument resp(psramJson());
  static constexpr const char* kPath = "/api/device/v1/apps/call";
  int status = appRequest("POST", kPath, body, APP_CALL_TIMEOUT_MS, resp);
  if (status == 401 && checkinLocked("online")) status = appRequest("POST", kPath, body, APP_CALL_TIMEOUT_MS, resp);
  if (status < 0) return status;
  out.message = resp["message"] | "";
  if (status == 200) {
    out.ok = resp["ok"] | false;
    out.truncated = resp["truncated"] | false;
    out.text = resp["text"] | "";
  } else {
    out.error = resp["error"] | "";
  }
  LOG_INF("BOBO", "app call %s: status=%d ok=%d %u chars%s %s", tool.c_str(), status, out.ok,
          static_cast<unsigned>(out.text.size()), out.truncated ? " (truncated)" : "", out.error.c_str());
  return status;
}

int plannerRequest(const char* method, const std::string& path, const std::string& body, JsonDocument& out,
                   const std::atomic<bool>* cancelled) {
  if (!origin::configured) return -1;
  bobo::net::Lease wifi;
  if (!wifi.wait(WIFI_WAIT_MS, cancelled)) return -1;
  std::unique_lock<std::mutex> lock(netMutex, std::defer_lock);
  if (!lockWithin(lock, APP_LOCK_WAIT_MS, cancelled)) return -1;
  if (loadToken().empty() && !checkinLocked(bootReported ? "online" : "boot")) return -1;
  const std::string full = "/api/device/v1/planner/" + path;
  int status = appRequest(method, full, body, PLANNER_TIMEOUT_MS, out);
  // Never replay a mutation, even when refreshing authentication would succeed.
  if (status == 401 && strcmp(method, "GET") == 0 && (!cancelled || !cancelled->load()) && checkinLocked("online") &&
      (!cancelled || !cancelled->load()))
    status = appRequest(method, full, body, PLANNER_TIMEOUT_MS, out);
  if (status != 200) LOG_ERR("BOBO", "planner request failed: status=%d", status);
  return status;
}

int plannerPhotoUpload(const char* file, const char* target, JsonDocument& out, const std::atomic<bool>* cancelled) {
  if (!origin::configured) return -1;
  bobo::storage::File body;
  if (!file || !target || !target[0] || !bobo::storage::openFileForRead("BOBO", file, body)) return kUploadUnreadable;
  const size_t size = body.size();
  if (size < 4 || size > PHOTO_MAX_BYTES) {
    LOG_ERR("BOBO", "photo upload refused: %u bytes", static_cast<unsigned>(size));
    return size > PHOTO_MAX_BYTES ? 413 : 400;
  }
  // A capsule id is a UUID; anything else is the recording's upload id.
  const bool ref = strlen(target) == 36 && target[8] == '-' && target[13] == '-' && target[18] == '-' && target[23] == '-';
  bobo::net::Lease wifi;
  if (!wifi.wait(WIFI_WAIT_MS, cancelled)) return -1;
  std::unique_lock<std::mutex> lock(netMutex, std::defer_lock);
  if (!lockWithin(lock, APP_LOCK_WAIT_MS, cancelled)) return -1;
  if (loadToken().empty() && !checkinLocked(bootReported ? "online" : "boot")) return -1;
  const auto send = [&]() -> int {
    std::vector<bobo::net::https::Header> headers;
    headers.reserve(4);
    headers.push_back({"Content-Type", "image/jpeg"});
    headers.push_back({"Accept", "application/json"});
    headers.push_back({ref ? "X-Capture-Ref" : "X-Capture-Id", target});
    const std::string t = loadToken();
    if (!t.empty()) headers.push_back({"Authorization", "Bearer " + t});
    auto reply = HalMemory::allocatePsram(UPLOAD_REPLY_CAP);
    if (!reply) return -1;
    size_t used = 0;
    int status = 0;
    const bool completed = bobo::net::https::streamBody(
        "POST", url("/api/device/v1/planner/capture-image"), headers, size,
        [&body, cancelled](uint8_t* buf, size_t cap) {
          return cancelled && cancelled->load() ? -1 : body.read(buf, cap);
        },
        UPLOAD_TIMEOUT_MS,
        [&reply, &used](const uint8_t* data, size_t len) {
          const size_t n = std::min(len, UPLOAD_REPLY_CAP - used);
          memcpy(reply.get() + used, data, n);
          used += n;
          return true;
        },
        nullptr, status);
    if (!completed) return -1;
    out.clear();
    if (used && deserializeJson(out, reinterpret_cast<const char*>(reply.get()), used) != DeserializationError::Ok)
      out.clear();
    return status >= 200 && status < 300 ? 200 : status;
  };
  int status = send();
  // A 401 stored nothing: once more with a refreshed token.
  if (status == 401 && (!cancelled || !cancelled->load()) && checkinLocked("online") &&
      (!cancelled || !cancelled->load()) && body.seek(0))
    status = send();
  if (status == 200)
    LOG_INF("BOBO", "photo uploaded: %u bytes, linked=%d", static_cast<unsigned>(size), out["linked"] | false);
  else
    LOG_ERR("BOBO", "photo upload failed: status=%d", status);
  return status;
}

int plannerUpload(const char* file, const char* captureId, const uint64_t startedAtMs, const uint32_t durationMs,
                  JsonDocument& out, const std::atomic<bool>* cancelled) {
  if (!origin::configured) return -1;
  // The capsule queue's photos ride the same worker job.
  const size_t nameLen = file ? strlen(file) : 0;
  if (nameLen > 4 && strcasecmp(file + nameLen - 4, ".jpg") == 0)
    return plannerPhotoUpload(file, captureId, out, cancelled);
  // The name says the rest: 瞬间's narration (.jcap) goes up for the journal, one made on a capsule's
  // page (`...@<ref>.bcap`) adds to that capsule (ai/CapsuleUpload.h).
  const auto capture = voice::capsule::uploadHeaders(file, captureId, startedAtMs, durationMs);
  bobo::storage::File body;
  if (!file || !captureId || !bobo::storage::openFileForRead("BOBO", file, body)) return kUploadUnreadable;
  const size_t size = body.size();
  if (size < UPLOAD_MIN_BYTES || size > UPLOAD_MAX_BYTES) {
    LOG_ERR("BOBO", "capture upload refused: %u bytes", static_cast<unsigned>(size));
    return size > UPLOAD_MAX_BYTES ? 413 : 400;
  }
  bobo::net::Lease wifi;
  if (!wifi.wait(WIFI_WAIT_MS, cancelled)) return -1;
  std::unique_lock<std::mutex> lock(netMutex, std::defer_lock);
  if (!lockWithin(lock, APP_LOCK_WAIT_MS, cancelled)) return -1;
  if (loadToken().empty() && !checkinLocked(bootReported ? "online" : "boot")) return -1;
  int status = uploadOnce(body, size, capture, out, cancelled);
  // The one planner write that is replayed: X-Capture-Id makes a repeat of the
  // same capture idempotent, so it is sent once more with a refreshed token.
  if (status == 401 && (!cancelled || !cancelled->load()) && checkinLocked("online") &&
      (!cancelled || !cancelled->load()) && body.seek(0))
    status = uploadOnce(body, size, capture, out, cancelled);
  if (status == 200)
    LOG_INF("BOBO", "capture uploaded: %u bytes, %s", static_cast<unsigned>(size), out["status"] | "?");
  else
    LOG_ERR("BOBO", "capture upload failed: status=%d", status);
  return status;
}

int weatherRequest(const char* method, const std::string& path, const std::string& body, JsonDocument& out,
                   const std::atomic<bool>* cancelled) {
  if (!origin::configured) return -1;
  bobo::net::Lease wifi;
  if (!wifi.wait(WIFI_WAIT_MS, cancelled)) return -1;
  std::unique_lock<std::mutex> lock(netMutex, std::defer_lock);
  if (!lockWithin(lock, APP_LOCK_WAIT_MS, cancelled)) return -1;
  if (loadToken().empty() && !checkinLocked(bootReported ? "online" : "boot")) return -1;
  const std::string full = "/api/device/v1/weather" + path;
  int status = appRequest(method, full, body, PLANNER_TIMEOUT_MS, out);
  // A city change is never replayed, even when refreshing authentication would succeed.
  if (status == 401 && strcmp(method, "GET") == 0 && (!cancelled || !cancelled->load()) && checkinLocked("online"))
    status = appRequest(method, full, body, PLANNER_TIMEOUT_MS, out);
  if (status != 200) LOG_ERR("BOBO", "weather request failed: status=%d", status);
  return status;
}

int placesRequest(JsonDocument& out, const std::atomic<bool>* cancelled) {
  if (!origin::configured) return -1;
  bobo::net::Lease wifi;
  if (!wifi.wait(WIFI_WAIT_MS, cancelled)) return -1;
  std::unique_lock<std::mutex> lock(netMutex, std::defer_lock);
  if (!lockWithin(lock, APP_LOCK_WAIT_MS, cancelled)) return -1;
  if (loadToken().empty() && !checkinLocked(bootReported ? "online" : "boot")) return -1;
  static constexpr const char* kPath = "/api/device/v1/places";
  int status = appRequest("GET", kPath, std::string(), PLANNER_TIMEOUT_MS, out);
  if (status == 401 && (!cancelled || !cancelled->load()) && checkinLocked("online"))
    status = appRequest("GET", kPath, std::string(), PLANNER_TIMEOUT_MS, out);
  if (status != 200) LOG_ERR("BOBO", "places request failed: status=%d", status);
  return status;
}

int posterRequest(const char* method, const std::string& path, const std::string& body, JsonDocument& out,
                  const int timeoutMs, const std::atomic<bool>* cancelled) {
  if (!origin::configured) return -1;
  bobo::net::Lease wifi;
  if (!wifi.wait(WIFI_WAIT_MS, cancelled)) return -1;
  std::unique_lock<std::mutex> lock(netMutex, std::defer_lock);
  if (!lockWithin(lock, APP_LOCK_WAIT_MS, cancelled)) return -1;
  if (loadToken().empty()) return 401;
  const int status = appRequest(method, "/api/device/v1/posters" + path, body, timeoutMs, out);
  if (status != 200) LOG_ERR("BOBO", "poster %s%s failed: status=%d", method, path.c_str(), status);
  return status;
}

int posterDownload(const std::string& url, const std::function<bool(const uint8_t*, size_t)>& onData,
                   const int timeoutMs, const std::atomic<bool>* cancelled) {
  if (!origin::configured) return -1;
  const std::string base = BOBO_CLOUD_URL;
  const std::string full = !url.empty() && url[0] == '/' ? base + url : url;
  if (full.compare(0, 8, "https://") != 0) return -1;
  std::vector<bobo::net::https::Header> headers;
  headers.reserve(1);
  // The device token goes to BoBo Cloud only, never to another host a URL names.
  if (full.compare(0, base.size(), base) == 0 && (full.size() == base.size() || full[base.size()] == '/')) {
    const std::string t = loadToken();
    if (!t.empty()) headers.push_back({"Authorization", "Bearer " + t});
  }
  bobo::net::Lease wifi;
  if (!wifi.wait(WIFI_WAIT_MS, cancelled)) return -1;
  std::unique_lock<std::mutex> lock(netMutex, std::defer_lock);
  if (!lockWithin(lock, APP_LOCK_WAIT_MS, cancelled)) return -1;
  int status = 0;
  const bool completed = bobo::net::https::stream("GET", full, headers, std::string(), timeoutMs, onData, nullptr, status);
  if (!completed) LOG_ERR("BOBO", "poster download failed: status=%d", status);
  return completed ? status : -1;
}

bool requestDeviceCode(DeviceCode& out) {
  if (!origin::configured) {
    out = {};
    return false;
  }
  bobo::net::Lease wifi;
  if (!wifi.wait(WIFI_WAIT_MS)) return false;
  std::lock_guard<std::mutex> lock(netMutex);
  if (loadToken().empty() && !checkinLocked(bootReported ? "online" : "boot")) return false;
  JsonDocument resp;
  int status = call("POST", "/api/oauth/device/code", "{\"client\":\"firmware\"}", true, resp);
  if (status != 200) return false;
  out.deviceCode = resp["device_code"] | "";
  out.userCode = resp["user_code"] | "";
  out.verifyUrl = resp["verification_uri_complete"] | "";
  out.interval = resp["interval"] | 5;
  out.expiresIn = resp["expires_in"] | 600;
  return !out.deviceCode.empty() && !out.userCode.empty();
}

PollResult pollDeviceCode(const std::string& deviceCode, std::string& userName) {
  if (!origin::configured) return PollResult::Error;
  JsonDocument req;
  req["device_code"] = deviceCode;
  std::string body;
  serializeJson(req, body);
  bobo::net::Lease wifi;
  if (!wifi.wait(WIFI_WAIT_MS)) return PollResult::Error;
  std::lock_guard<std::mutex> lock(netMutex);
  JsonDocument resp;
  const int status = call("POST", "/api/oauth/device/token", body, false, resp);
  if (status < 0) return PollResult::Error;
  const char* accessToken = resp["access_token"] | "";
  if (accessToken[0]) {
    userName = resp["user"]["displayName"] | "";
    std::lock_guard<std::mutex> s(stateMutex);
    const OwnerIdentity ownerBefore = ownerIdentityLocked();
    state.bound = true;
    state.ownerName = userName;
    state.ownerUsername.clear();  // a sign-in names its account: never keep another one's id
    setOwnerIds(true, resp["user"]["id"] | "", resp["user"]["username"] | "");
    saveAccount(state);
    accountGen.fetch_add(1);
    noteOwnerLocked(ownerBefore);
    return PollResult::Approved;
  }
  const char* error = resp["error"] | "";
  if (strcmp(error, "authorization_pending") == 0) return PollResult::Pending;
  if (strcmp(error, "slow_down") == 0) return PollResult::SlowDown;
  if (strcmp(error, "access_denied") == 0) return PollResult::Denied;
  if (strcmp(error, "expired_token") == 0 || strcmp(error, "invalid_grant") == 0) return PollResult::Expired;
  return PollResult::Error;
}

bool logout() {
  if (!origin::configured) return false;
  bobo::net::Lease wifi;
  if (!wifi.wait(WIFI_WAIT_MS)) return false;
  std::lock_guard<std::mutex> lock(netMutex);
  JsonDocument resp;
  if (call("POST", "/api/device/v1/auth/logout", "{}", true, resp) != 200) return false;
  std::lock_guard<std::mutex> s(stateMutex);
  const OwnerIdentity ownerBefore = ownerIdentityLocked();
  state.bound = false;
  state.ownerName.clear();
  state.ownerAvatarUrl.clear();
  setOwnerIds(false, "", "");
  saveAccount(state);
  accountGen.fetch_add(1);
  noteOwnerLocked(ownerBefore);
  return true;
}

bool listReleases(std::vector<ReleaseInfo>& out, std::string& currentChannel) {
  if (!origin::configured) return false;
  bobo::net::Lease wifi;
  if (!wifi.wait(WIFI_WAIT_MS)) return false;
  std::lock_guard<std::mutex> lock(netMutex);
  if (loadToken().empty() && !checkinLocked(bootReported ? "online" : "boot")) return false;
  JsonDocument resp;
  int status = call("GET", "/api/device/v1/ota/releases?limit=20", "", true, resp);
  if (status == 401 && checkinLocked("online"))
    status = call("GET", "/api/device/v1/ota/releases?limit=20", "", true, resp);
  if (status != 200) {
    LOG_ERR("BOBO", "release list failed: status=%d", status);
    return false;
  }
  currentChannel = resp["current"]["channel"] | "";
  out.clear();
  for (JsonObjectConst r : resp["releases"].as<JsonArrayConst>()) {
    ReleaseInfo info;
    info.releaseId = r["releaseId"] | "";
    info.version = r["version"] | "";
    info.title = r["title"] | "";
    info.notes = r["notes"] | "";
    info.channel = r["channel"] | "";
    info.publishedAt = r["publishedAt"] | "";
    info.build = r["build"] | 0;
    info.size = r["size"] | 0;
    info.installed = r["installed"] | false;
    if (!info.releaseId.empty()) out.push_back(std::move(info));
  }
  return true;
}

int fetchRelease(const std::string& releaseId, UpdateInfo& out) {
  if (!origin::configured) {
    out = {};
    return -1;
  }
  bobo::net::Lease wifi;
  if (!wifi.wait(WIFI_WAIT_MS)) return -1;
  std::lock_guard<std::mutex> lock(netMutex);
  std::string path = "/api/device/v1/ota/releases/" + releaseId;
  JsonDocument resp;
  const int status = call("GET", path.c_str(), "", true, resp);
  if (status == 404) return 0;
  if (status != 200) return -1;
  JsonVariantConst u = resp["update"];
  if (u.isNull()) return 0;
  out.releaseId = u["releaseId"] | "";
  out.version = u["version"] | "";
  out.title = u["title"] | "";
  out.notes = u["notes"] | "";
  out.channel = u["channel"] | "";
  out.url = u["url"] | "";
  out.sha256 = u["sha256"] | "";
  out.build = u["build"] | 0;
  out.size = u["size"] | 0;
  out.mandatory = u["mandatory"] | false;
  return out.url.empty() || out.size == 0 ? -1 : 1;
}

int setChannel(const char* channel) {
  if (!origin::configured) return -1;
  JsonDocument req;
  req["channel"] = channel;
  std::string body;
  serializeJson(req, body);
  bobo::net::Lease wifi;
  if (!wifi.wait(WIFI_WAIT_MS)) return -1;
  std::lock_guard<std::mutex> lock(netMutex);
  JsonDocument resp;
  const int status = call("POST", "/api/device/v1/channel", body, true, resp);
  if (status == 403) return 0;
  if (status != 200) return -1;
  std::lock_guard<std::mutex> s(stateMutex);
  state.channel = resp["channel"] | channel;
  if (resp["channels"].is<JsonArrayConst>()) {
    state.channelMask = 0;
    for (const char* c : resp["channels"].as<JsonArrayConst>()) state.channelMask |= channelBit(c ? c : "");
  }
  saveAccount(state);
  return 1;
}

std::string accountUrl() { return url(kAccountPath); }

std::string accountKey(std::string* legacy) {
  loadToken();
  if (legacy) legacy->clear();
  std::lock_guard<std::mutex> lock(stateMutex);
  if (!state.bound) return std::string();
  std::string user = state.ownerUsername;
  for (char& c : user)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  if (!user.empty()) user = "user:" + user;
  if (state.ownerId.empty()) return user;
  if (legacy) *legacy = user;
  return "id:" + state.ownerId;
}

uint32_t accountGeneration() { return accountGen.load(); }
uint32_t ownerEpoch() { return ownerGen.load(); }

#if BOBO_PET_HOME
void setPetLevelUp(const PetLevelUp& request) {
  std::lock_guard<std::mutex> lock(petMutex);
  if (!request.valid && !petBox) return;  // nothing pending: nothing to withdraw
  // On a failed allocation the request is not stored; the pet module publishes it
  // again on its next refresh, long before the next check-in window.
  if (PetMailbox* box = petBoxLocked()) box->request = request;
  releaseIdlePetBoxLocked();
}
void offerPetOutcome(const PetOutcome& outcome) {
  std::lock_guard<std::mutex> lock(petMutex);
  PetMailbox* box = petBoxLocked();
  if (!box) return;  // a decided level comes back with the same opId next window
  box->outcome = outcome;
  box->hasOutcome = true;
  if (outcome.settled && box->request.opId == outcome.opId) box->request.valid = false;  // never resend it
}
bool takePetOutcome(PetOutcome& out) {
  std::lock_guard<std::mutex> lock(petMutex);
  if (!petBox || !petBox->hasOutcome) return false;
  petBox->hasOutcome = false;
  out = std::move(petBox->outcome);
  releaseIdlePetBoxLocked();
  return true;
}
#endif  // BOBO_PET_HOME

#if !defined(BOBO_DEV_TOOLS) || BOBO_DEV_TOOLS
// Dev builds only (CMD:CHECKIN_TOUCH): what a successful check-in that re-sends the
// same owner does to the counters, without the network. Lets the device show that
// such a check-in no longer looks like an account switch to the pet page.
uint32_t devTouchAccountFields() {
  loadToken();  // the NVS account fields, as a real check-in has them (takes stateMutex itself)
  std::lock_guard<std::mutex> lock(stateMutex);
  const OwnerIdentity ownerBefore = ownerIdentityLocked();
  accountGen.fetch_add(1);
  noteOwnerLocked(ownerBefore);
  return devCheckinTouches.fetch_add(1) + 1;
}
#endif

// Fixed-origin transport for one explicit media action. No appRequest/parked client,
// redirects, auth refresh, or connection to any host named by the response.
namespace {
using MediaResult = bobo::svc::Result;
static_assert(offsetof(Status, ownerName) == alignof(std::string), "liveOwnerId must fit existing Status padding");
constexpr const char* kResolveHost = BOBO_CLOUD_HOST;

bool confirmedMediaAccount(uint32_t generation) {
  // Caller holds stateMutex. In particular NVS bound/ownerId alone is not confirmation.
  return generation && accountGen.load() == generation && state.lastCheckinOk && state.bound && state.liveOwnerId &&
         !state.ownerId.empty() && state.registered && tokenLoaded && !token.empty();
}
struct ResolvePermit final : media::radio::SystemOutput {
  MediaResult permit(uint32_t generation, bobo::svc::MediaRef) override {
    std::lock_guard<std::mutex> lock(stateMutex);
    return confirmedMediaAccount(generation) ? MediaResult::Ok : MediaResult::Denied;
  }
  MediaResult pcm(uint32_t, unsigned, const int16_t*, size_t, size_t&) override { return MediaResult::Denied; }
};
struct ResolveExchange {
  media::radio::detail::Wire wire;
  char request[512];  // includes a temporary bearer; never log it or reuse the connection
  uint8_t chunk[512];
  char reply[1024];
  size_t used = 0;
  bool complete = false;
  MediaResult failure = MediaResult::Invalid;
  ~ResolveExchange() {
    support::wipe(request, sizeof(request));
    wire.close();
  }
  MediaResult receive() {
    // Reuse the SDK's HTTP/1 parser (including chunk framing). Bound wire bytes independently
    // of decoded body size and require explicit end-of-message, not a socket drop/timeout.
    http_parser p{};
    http_parser_init(&p, HTTP_RESPONSE);
    p.data = this;
    http_parser_settings callbacks{};
    callbacks.on_headers_complete = [](http_parser* p) {
      auto& x = *static_cast<ResolveExchange*>(p->data);
      switch (p->status_code) {
        case 200:
          if (p->http_major == 1 && p->http_minor <= 1 && !p->upgrade &&
              ((p->flags & F_CHUNKED) || ((p->flags & F_CONTENTLENGTH) && p->content_length <= sizeof(x.reply))))
            return 0;
          break;
        case 401:
        case 403:
          x.failure = MediaResult::Denied;
          break;
        case 404:
          x.failure = MediaResult::NotFound;
          break;
        case 429:
          x.failure = MediaResult::Busy;
          break;
        default:
          x.failure = p->status_code / 100 == 3 ? MediaResult::Denied : MediaResult::Io;
      }
      return -1;  // 1 and 2 have special success meanings in on_headers_complete
    };
    callbacks.on_body = [](http_parser* p, const char* data, size_t size) {
      auto& x = *static_cast<ResolveExchange*>(p->data);
      if (size > sizeof(x.reply) - x.used) return -1;
      memcpy(x.reply + x.used, data, size);
      x.used += size;
      return 0;
    };
    callbacks.on_message_complete = [](http_parser* p) {
      static_cast<ResolveExchange*>(p->data)->complete = true;
      http_parser_pause(p, 1);
      return 0;
    };
    size_t total = 0;
    const uint32_t began = bobo::time::millis();
    while (bobo::time::millis() - began < 8000) {
      size_t n = 0;
      auto rc = wire.read(chunk, sizeof(chunk), n);
      if (rc == MediaResult::Busy) {
        bobo::os::sleep_ticks(1);
        continue;
      }
      if (rc != MediaResult::Ok || !n) return MediaResult::Io;
      total += n;
      if (total > 8192) return MediaResult::Invalid;
      const auto parsed = http_parser_execute(&p, &callbacks, reinterpret_cast<const char*>(chunk), n);
      if (parsed == n && complete && HTTP_PARSER_ERRNO(&p) == HPE_PAUSED) return MediaResult::Ok;
      if (parsed != n || HTTP_PARSER_ERRNO(&p) != HPE_OK) return failure;
    }
    return MediaResult::Io;
  }
};
}  // namespace

MediaResult requestMediaSource(const std::string& id, uint32_t generation, media::sources::detail::Destination out) {
  if (!media::sources::detail::validId(id)) return MediaResult::Invalid;
  if (!origin::mediaResolve) return MediaResult::Denied;
  ResolvePermit gate;
  if (gate.permit(generation, 0) != MediaResult::Ok) return MediaResult::Denied;
  bobo::net::Lease wifi(true, true);
  if (!wifi.wait(WIFI_WAIT_MS)) return MediaResult::Io;
  std::unique_lock<std::mutex> net(netMutex, std::try_to_lock);
  if (!net.owns_lock() || busy.load()) return MediaResult::Busy;
  // netMutex serializes checkin/login/logout through publication. No lock held on behalf of
  // the eventual media executor: it must check its own current scope and generation again.
  if (gate.permit(generation, 0) != MediaResult::Ok) return MediaResult::Denied;
  auto x = makeUniqueNoThrow<ResolveExchange>();  // bounded, only while resolving; not on worker stack
  if (!x) return MediaResult::NoSpace;
  int len;
  {
    std::lock_guard<std::mutex> lock(stateMutex);
    if (token.size() > 256 || token.compare(0, 9, "bobo_dev_") || token.size() == 9 ||
        token.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") !=
            std::string::npos)
      return MediaResult::Denied;
    len = snprintf(x->request, sizeof(x->request),
                   "GET /api/device/v1/media/resolve?id=%s HTTP/1.1\r\nHost: %s\r\nAuthorization: Bearer %s\r\n"
                   "Accept: application/json\r\nConnection: close\r\n\r\n",
                   id.c_str(), kResolveHost, token.c_str());
  }
  if (len < 0 || size_t(len) >= sizeof(x->request)) return MediaResult::Invalid;
  bobo::net::Transfer transfer;
  // Wire pins a public Wi-Fi peer, validates CA/name and chain dates against TrustedTime,
  // THEN calls permit immediately before writing. No bearer is sent during the handshake.
  MediaResult rc;
  do {
    rc = x->wire.open(kResolveHost);
    if (rc == MediaResult::Busy) bobo::os::sleep_ticks(1);
  } while (rc == MediaResult::Busy);
  if (rc != MediaResult::Ok) return rc;
  rc = x->wire.send(x->request, size_t(len), gate, generation, 0);
  support::wipe(x->request, sizeof(x->request));
  if (rc != MediaResult::Ok || (rc = x->receive()) != MediaResult::Ok) return rc;
  if (gate.permit(generation, 0) != MediaResult::Ok) return MediaResult::Denied;
  return media::sources::detail::decode(id, {x->reply, x->used}, out);
}

bool takeSyncCheckin(SyncCheckin& out) {
#if BOBO_SYNC_V1
  std::lock_guard<std::mutex> lock(stateMutex);
  const uint32_t gen = syncCheckinGen;
  syncCheckinGen = 0;
  out = {};
  if (!gen || gen != accountGen.load() || !state.lastCheckinOk || !state.bound || state.ownerId.size() != 36)
    return false;
  out.openedAtMs = syncOpenedAtMs;
  out.generation = gen;
  memcpy(out.ownerId, state.ownerId.c_str(), sizeof(out.ownerId));
  return true;
#else
  out = {};
  return false;  // S2 off (BOBO_SYNC_V1 = 0): no sync window is ever published
#endif
}

int readingStatsUpload(const std::string& body, JsonDocument& out, const std::atomic<bool>* cancelled) {
  if (!origin::configured) return -1;
  static constexpr const char* kPath = "/api/device/v1/reading-stats";
  bobo::net::Lease wifi;
  if (!wifi.wait(WIFI_WAIT_MS, cancelled)) return -1;
  std::unique_lock<std::mutex> lock(netMutex, std::defer_lock);
  if (!lockWithin(lock, APP_LOCK_WAIT_MS, cancelled)) return -1;
  if (loadToken().empty() && !checkinLocked(bootReported ? "online" : "boot")) return -1;
  int status = appRequest("POST", kPath, body, PLANNER_TIMEOUT_MS, out, MAX_RESPONSE);
  // Absolute values: sending them again with a refreshed token is safe.
  if (status == 401 && (!cancelled || !cancelled->load()) && checkinLocked("online") &&
      (!cancelled || !cancelled->load()))
    status = appRequest("POST", kPath, body, PLANNER_TIMEOUT_MS, out, MAX_RESPONSE);
  if (status != 200) LOG_ERR("BOBO", "reading stats upload failed: status=%d", status);
  return status;
}

int supportRequest(bool upload, const uint8_t* body, size_t bodySize, char* response, size_t responseCapacity,
                   const std::atomic<bool>& cancelled) {
  if (!response || responseCapacity < 2 || bodySize > support::MAX_BODY) return -1;
  response[0] = '\0';
  if (!origin::configured) return -1;
  // Never share httprequest's insecure transport and never follow even same-origin redirects.
  const std::string base = BOBO_CLOUD_URL;
  if (base.compare(0, 8, "https://") != 0 || base.find('@') != std::string::npos ||
      base.find_first_of("\r\n?#") != std::string::npos)
    return -1;
  bobo::net::Lease wifi;
  if (!wifi.wait(WIFI_WAIT_MS, &cancelled)) return -1;
  std::unique_lock<std::mutex> lock(netMutex, std::defer_lock);
  const uint32_t began = bobo::time::millis();
  while (!lock.try_lock()) {
    if (cancelled.load() || bobo::time::millis() - began > 15000) return -1;
    bobo::os::sleep_ms(20);
  }
  if (cancelled.load() || !heapOk()) return -1;
  std::string bearer = loadToken();
  struct WipeBearer {
    std::string& value;
    ~WipeBearer() { support::wipe(value.data(), value.size()); }
  } wipeBearer{bearer};
  {
    std::lock_guard<std::mutex> stateLock(stateMutex);
    if (bearer.empty() || !state.bound) return 401;
  }
  // The client object exceeds the small-stack local budget; one fallible worker allocation.
  auto http = makeUniqueNoThrow<bobo::net::HttpClient>();
  if (!http) {
    LOG_ERR("SUPPORT", "OOM: HTTPS client");
    return -1;
  }
  http->setCACert(support::TRUST_ROOTS);
  http->setFollowRedirects(0);
  http->setAllowRedirectDowngrade(false);
  http->setReuse(false);
  http->setTimeout(15000);
  bobo::net::Transfer transfer;
  if (!http->begin(base + (upload ? "/api/support/v1/tickets" : "/api/support/v1/capabilities"))) return -1;
  bearer.insert(0, "Bearer ");
  http->addHeader("Authorization", bearer);
  http->addHeader("Content-Type", "application/json");
  http->addHeader("Accept", "application/json");
  size_t used = 0;
  const int code = http->sendRequest(
      upload ? "POST" : "GET", body, bodySize,
      [&](const uint8_t* bytes, size_t length) {
        if (length >= responseCapacity - used) return false;
        memcpy(response + used, bytes, length);
        used += length;
        response[used] = '\0';
        return true;
      },
      [&] { return cancelled.load(); });
  return http->responseComplete() && !cancelled.load() ? code : -1;
}

int wereadSkill(const std::string& body, String& out, const size_t maxBytes, std::string& error) {
  constexpr int kTimeoutMs = 25000;  // the server gives the gateway 15 s
  out = "";
  error.clear();
  if (!origin::configured) return -1;
  if (!weread::installed()) {
    error = "weread_not_installed";
    return -1;
  }
  bobo::net::Lease wifi;
  if (!wifi.wait(WIFI_WAIT_MS)) return -1;
  std::unique_lock<std::mutex> lock(netMutex, std::defer_lock);
  if (!lockWithin(lock, APP_LOCK_WAIT_MS)) return -1;
  if (loadToken().empty() && !checkinLocked(bootReported ? "online" : "boot")) return -1;
  bool overflow = false;
  int status = 0;
  const auto send = [&] {
    std::vector<bobo::net::https::Header> headers;
    headers.reserve(3);
    headers.push_back({"Content-Type", "application/json"});
    headers.push_back({"Accept", "application/json"});
    headers.push_back({"Authorization", "Bearer " + loadToken()});
    out = "";
    overflow = false;
    return bobo::net::https::stream(
        "POST", url("/api/device/v1/weread/skill"), headers, body, kTimeoutMs,
        [&](const uint8_t* data, size_t len) {
          if (out.length() + len > maxBytes) {
            overflow = true;
            return false;
          }
          return out.concat(reinterpret_cast<const char*>(data), len);
        },
        nullptr, status);
  };
  bool completed = send();
  // Read-only gateway calls: repeating one with a refreshed device token is safe.
  if (completed && status == 401 && checkinLocked("online")) completed = send();
  if (!completed || overflow) {
    LOG_ERR("BOBO", "weread skill failed: status=%d overflow=%d %u bytes", status, overflow,
            static_cast<unsigned>(out.length()));
    out = "";
    return -1;
  }
  if (status != 200) {
    JsonDocument doc;
    if (out.length() && deserializeJson(doc, out.c_str(), out.length()) == DeserializationError::Ok)
      error = doc["error"] | "";
    out = "";
  }
  return status;
}

int wereadRequest(const char* method, const std::string& path, const std::string& body, JsonDocument& out) {
  if (!origin::configured || !weread::installed()) {
    out.clear();
    return -1;
  }
  bobo::net::Lease wifi;
  if (!wifi.wait(WIFI_WAIT_MS)) return -1;
  std::unique_lock<std::mutex> lock(netMutex, std::defer_lock);
  if (!lockWithin(lock, APP_LOCK_WAIT_MS)) return -1;
  if (loadToken().empty() && !checkinLocked(bootReported ? "online" : "boot")) return -1;
  const std::string full = "/api/device/v1/weread" + path;
  int status = appRequest(method, full, body, PLANNER_TIMEOUT_MS, out);
  // The key upload is not replayed, even when refreshing authentication would succeed.
  if (status == 401 && strcmp(method, "GET") == 0 && checkinLocked("online"))
    status = appRequest(method, full, body, PLANNER_TIMEOUT_MS, out);
  if (status != 200) LOG_ERR("BOBO", "weread request %s %s failed: status=%d", method, path.c_str(), status);
  return status;
}

// The trimmed WeRead endpoints: the reply goes to onData chunk by chunk (an
// error reply is kept, at most 512 bytes, only for its code).
int wereadStream(const char* method, const std::string& path, const std::string& body, std::string* etag,
                 const std::function<bool(const uint8_t*, size_t)>& onData, std::string& error) {
  error.clear();
  if (!origin::configured) return -1;
  if (!weread::installed()) {
    error = "weread_not_installed";
    return -1;
  }
  constexpr int kTimeoutMs = 25000;  // the server gives the gateway 15 s
  bobo::net::Lease wifi;
  if (!wifi.wait(WIFI_WAIT_MS)) return -1;
  std::unique_lock<std::mutex> lock(netMutex, std::defer_lock);
  if (!lockWithin(lock, APP_LOCK_WAIT_MS)) return -1;
  if (loadToken().empty() && !checkinLocked(bootReported ? "online" : "boot")) return -1;
  int status = 0;
  std::string reply, tag;
  const auto send = [&] {
    std::vector<bobo::net::https::Header> headers;
    headers.reserve(4);
    headers.push_back({"Content-Type", "application/json"});
    headers.push_back({"Authorization", "Bearer " + loadToken()});
    if (etag && !etag->empty()) headers.push_back({"If-None-Match", *etag});
    reply.clear();
    tag.clear();
    return bobo::net::https::stream(
        method, url(("/api/device/v1/weread" + path).c_str()), headers, body, kTimeoutMs,
        [&](const uint8_t* data, size_t len) {
          if (status == 200) return onData(data, len);
          reply.append(reinterpret_cast<const char*>(data), std::min(len, 512 - std::min(reply.size(), size_t(512))));
          return true;
        },
        [&tag](const char* name, const char* value) {
          if (name && value && !strcasecmp(name, "ETag")) tag = value;
        },
        status);
  };
  bool completed = send();
  // Read-only: repeating a call with a refreshed device token is safe (a 401 never reaches onData).
  if (completed && status == 401 && checkinLocked("online")) completed = send();
  if (!completed) {
    LOG_ERR("BOBO", "weread %s %s failed: status=%d", method, path.c_str(), status);
    return -1;
  }
  if (status == 200 && etag) *etag = tag;
  if (status != 200 && status != 304) {
    JsonDocument doc;
    if (!reply.empty() && deserializeJson(doc, reply) == DeserializationError::Ok) error = doc["error"] | "";
  }
  return status;
}

void setBusy(bool value) { busy.store(value); }

}  // namespace bobocloud
