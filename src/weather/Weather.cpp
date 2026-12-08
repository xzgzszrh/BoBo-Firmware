#include "Weather.h"

#include <HalMemory.h>
#include <bobo/storage.h>
#include <Logging.h>
#include <bobo/net_wifi.h>
#include <bobo/os.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>
#include <utility>

#include "network/CloudLinks.h"
#include <bobo/net.h>
#include "network/BoBoCloud.h"
#include "util/PsramJson.h"
#include "util/TimeUtils.h"

namespace weather {
namespace {

constexpr uint32_t kWorkerStack = 12 * 1024;  // TLS, like the planner worker
constexpr uint32_t kWifiWaitMs = 15000;
constexpr size_t kCacheCap = 64 * 1024;  // ~15 KB for ten cities

// City names are cloud data (sent as typed, stored in the user's list), not UI
// text: they stay Chinese in every UI language, like the cloud's own names.
constexpr Preset kPresets[] = {
    {"北京", "北京", 39.9042f, 116.4074f},     {"上海", "上海", 31.2304f, 121.4737f},
    {"广州", "广东", 23.1291f, 113.2644f},     {"深圳", "广东", 22.5431f, 114.0579f},
    {"杭州", "浙江", 30.2741f, 120.1551f},     {"南京", "江苏", 32.0603f, 118.7969f},
    {"苏州", "江苏", 31.2989f, 120.5853f},     {"成都", "四川", 30.5728f, 104.0668f},
    {"重庆", "重庆", 29.5630f, 106.5516f},     {"武汉", "湖北", 30.5928f, 114.3055f},
    {"西安", "陕西", 34.3416f, 108.9398f},     {"天津", "天津", 39.3434f, 117.3616f},
    {"长沙", "湖南", 28.2282f, 112.9388f},     {"郑州", "河南", 34.7466f, 113.6254f},
    {"济南", "山东", 36.6512f, 117.1201f},     {"青岛", "山东", 36.0671f, 120.3826f},
    {"沈阳", "辽宁", 41.8057f, 123.4315f},     {"大连", "辽宁", 38.9140f, 121.6147f},
    {"哈尔滨", "黑龙江", 45.8038f, 126.5349f}, {"长春", "吉林", 43.8171f, 125.3235f},
    {"石家庄", "河北", 38.0428f, 114.5149f},   {"太原", "山西", 37.8706f, 112.5489f},
    {"合肥", "安徽", 31.8206f, 117.2272f},     {"福州", "福建", 26.0745f, 119.2965f},
    {"厦门", "福建", 24.4798f, 118.0894f},     {"南昌", "江西", 28.6820f, 115.8579f},
    {"昆明", "云南", 25.0389f, 102.7183f},     {"贵阳", "贵州", 26.6470f, 106.6302f},
    {"南宁", "广西", 22.8170f, 108.3665f},     {"海口", "海南", 20.0440f, 110.1999f},
    {"兰州", "甘肃", 36.0611f, 103.8343f},     {"乌鲁木齐", "新疆", 43.8256f, 87.6168f},
    {"拉萨", "西藏", 29.6500f, 91.1000f},      {"呼和浩特", "内蒙古", 40.8424f, 111.7490f},
    {"香港", "香港", 22.3193f, 114.1694f},     {"台北", "台湾", 25.0330f, 121.5654f},
};

std::mutex stateMutex;
// The pending request, read once by the worker.
char pendingMethod[8] = {};
char pendingPath[12] = {};
std::string pendingBody;
bool running = false;
std::atomic<uint32_t> gen{0};
Status lastStatus = Status::Idle;
std::string lastMessage;
// The latest good response (PSRAM pools), filled from the SD cache on first use.
JsonDocument latest(psramJson());
bool cacheTried = false;
// 我的地址: the pending request is a places fetch; the last good response of this boot.
bool pendingPlaces = false;
Status placesState = Status::Idle;
JsonDocument placesLatest(psramJson());

// The file goes through a PSRAM buffer: ~15 KB is too much internal RAM to ask
// for on the voice assistant's task (summary()).
bool readCache(JsonDocument& out) {
  bobo::storage::File file;
  if (!bobo::storage::exists(kCachePath) || !bobo::storage::openFileForRead("WX", kCachePath, file)) return false;
  const size_t size = file.fileSize();
  if (size == 0 || size > kCacheCap) return false;
  auto buffer = HalMemory::allocatePsram(size);
  if (!buffer) {
    LOG_ERR("WX", "OOM: %u byte cache buffer", static_cast<unsigned>(size));
    return false;
  }
  if (file.read(buffer.get(), size) != static_cast<int>(size)) return false;
  out.clear();
  if (deserializeJson(out, reinterpret_cast<const char*>(buffer.get()), size) || !out["cities"].is<JsonArrayConst>()) {
    LOG_ERR("WX", "cache is not a weather response");
    out.clear();
    return false;
  }
  return true;
}

void saveCache(const JsonDocument& doc) {
  const std::string staging = std::string(kCachePath) + ".tmp";
  {
    bobo::storage::File file;
    if (!bobo::storage::openFileForWrite("WX", staging, file)) return;
    serializeJson(doc, file);
  }
  if (!bobo::storage::replaceFile(staging.c_str(), kCachePath)) bobo::storage::remove(staging.c_str());
}

// One request; every local is gone when it returns (vTaskDelete never runs destructors).
void work() {
  char method[sizeof(pendingMethod)];
  char path[sizeof(pendingPath)];
  std::string body;
  bool placesJob = false;
  {
    std::lock_guard<std::mutex> lock(stateMutex);
    memcpy(method, pendingMethod, sizeof(method));
    memcpy(path, pendingPath, sizeof(path));
    body = std::move(pendingBody);
    pendingBody.clear();
    placesJob = pendingPlaces;
  }
  JsonDocument doc(psramJson());
  Status result = Status::Failed;
  std::string text;
  {
    // Released before the task ends; it only keeps Wi-Fi up for this request.
    bobo::net::Lease wifi;
    if (!wifi.wait(kWifiWaitMs)) {
      result = Status::Offline;
    } else if (placesJob) {
      const int code = bobocloud::placesRequest(doc);
      if (code == 200 && doc["places"].is<JsonArrayConst>())
        result = Status::Ok;
      else if (code == 401 || code == 403)
        result = Status::NotBound;
      else if (code < 0)
        result = bobo::net::online() ? Status::Failed : Status::Offline;
    } else {
      const int code = bobocloud::weatherRequest(method, path, body, doc);
      if (code == 200 && doc["cities"].is<JsonArrayConst>()) {
        result = Status::Ok;
        saveCache(doc);
      } else if (code == 401 || code == 403) {
        result = Status::NotBound;
      } else if (code < 0) {
        result = bobo::net::online() ? Status::Failed : Status::Offline;
      } else if (code == 400 || code == 404) {
        text = doc["message"] | "";
      }
    }
  }
  LOG_INF("WX", "%s %s%s: status=%u", method, placesJob ? "places" : "weather", path, static_cast<unsigned>(result));
  {
    std::lock_guard<std::mutex> lock(stateMutex);
    if (placesJob) {
      if (result == Status::Ok) placesLatest = std::move(doc);
      placesState = result;
    } else {
      if (result == Status::Ok) {
        latest = std::move(doc);
        cacheTried = true;
      }
      lastStatus = result;
      lastMessage = std::move(text);
    }
    running = false;
    ++gen;
  }
}

void run(void*) {
  work();
  bobo::os::task_exit();
}

bool start(const char* method, const char* path, std::string body, const bool userInitiated, const bool placesJob = false) {
  if (userInitiated) bobo::net::noteUserRequest();
  std::lock_guard<std::mutex> lock(stateMutex);
  if (running) return false;
  snprintf(pendingMethod, sizeof(pendingMethod), "%s", method);
  snprintf(pendingPath, sizeof(pendingPath), "%s", path);
  pendingBody = std::move(body);
  pendingPlaces = placesJob;
  running = true;
  if (placesJob) {
    placesState = Status::Loading;
  } else {
    lastStatus = Status::Loading;
    lastMessage.clear();
  }
  ++gen;
  // The task waits on stateMutex until this returns.
  if (!bobo::os::spawn({"weather", kWorkerStack, 1, bobo::os::Core::Background}, run, nullptr)) {
    LOG_ERR("WX", "worker allocation failed (stack/TCB)");
    pendingBody.clear();
    running = false;
    if (placesJob)
      placesState = Status::Failed;
    else
      lastStatus = Status::Failed;
    return false;
  }
  return true;
}

bool cityOp(const char* op, const char* id, const int dir = 0) {
  if (!id || !id[0] || strlen(id) > 64) return false;
  JsonDocument req;
  req["op"] = op;
  req["id"] = id;
  if (dir) req["dir"] = dir < 0 ? -1 : 1;
  std::string body;
  serializeJson(req, body);
  return start("POST", "/cities", std::move(body), true);
}

// Index of the default city (the first when none is marked).
size_t defaultIndex(JsonVariantConst root) {
  size_t i = 0;
  for (JsonObjectConst c : root["cities"].as<JsonArrayConst>()) {
    if (c["default"] | false) return i;
    ++i;
  }
  return 0;
}

}  // namespace

Icon iconFromKey(const char* key) {
  static constexpr struct {
    const char* key;
    Icon icon;
  } kKeys[] = {{"sun", Icon::Sun},         {"moon", Icon::Moon},   {"partly", Icon::Partly},
               {"partly-night", Icon::PartlyNight}, {"cloud", Icon::Cloud}, {"fog", Icon::Fog},
               {"drizzle", Icon::Drizzle}, {"rain", Icon::Rain},   {"heavy-rain", Icon::HeavyRain},
               {"snow", Icon::Snow},       {"sleet", Icon::Sleet}, {"thunder", Icon::Thunder}};
  if (key)
    for (const auto& k : kKeys)
      if (strcmp(k.key, key) == 0) return k.icon;
  return Icon::Cloud;
}

const Preset* presets(size_t& count) {
  count = sizeof(kPresets) / sizeof(kPresets[0]);
  return kPresets;
}

std::string webUrl() { return cloudlinks::endpoint("/weather"); }

bool refresh(const bool userInitiated) { return start("GET", "", std::string(), userInitiated); }

bool addCity(const Preset& city) { return addCity(city.name, city.admin, city.latitude, city.longitude); }

bool addCity(const char* name, const char* admin, const double latitude, const double longitude) {
  if (!name || !name[0] || !std::isfinite(latitude) || !std::isfinite(longitude)) return false;
  JsonDocument req;
  req["op"] = "add";
  req["name"] = name;
  req["admin"] = admin ? admin : "";
  req["latitude"] = latitude;
  req["longitude"] = longitude;
  std::string body;
  serializeJson(req, body);
  return start("POST", "/cities", std::move(body), true);
}

bool fetchPlaces() { return start("GET", "", std::string(), true, true); }

Status placesStatus() {
  std::lock_guard<std::mutex> lock(stateMutex);
  return placesState;
}

bool places(JsonDocument& out) {
  std::lock_guard<std::mutex> lock(stateMutex);
  if (!placesLatest["places"].is<JsonArrayConst>()) return false;
  if (!out.set(placesLatest.as<JsonVariantConst>())) {
    LOG_ERR("WX", "OOM: places copy");
    out.clear();
    return false;
  }
  return true;
}

bool removeCity(const char* id) { return cityOp("remove", id); }
bool moveCity(const char* id, const int dir) { return dir != 0 && cityOp("move", id, dir); }
bool setDefault(const char* id) { return cityOp("default", id); }

bool busy() {
  std::lock_guard<std::mutex> lock(stateMutex);
  return running;
}

uint32_t generation() { return gen.load(); }

Status status() {
  std::lock_guard<std::mutex> lock(stateMutex);
  return lastStatus;
}

std::string message() {
  std::lock_guard<std::mutex> lock(stateMutex);
  return lastMessage;
}

bool load(JsonDocument& out) {
  std::lock_guard<std::mutex> lock(stateMutex);
  if (!cacheTried) {
    cacheTried = true;
    readCache(latest);
  }
  if (!latest["cities"].is<JsonArrayConst>()) return false;
  if (!out.set(latest.as<JsonVariantConst>())) {
    LOG_ERR("WX", "OOM: weather copy");
    out.clear();
    return false;
  }
  return true;
}

uint32_t updatedAt(JsonVariantConst root) {
  const char* iso = root["updatedAt"] | "";
  int y = 0, mo = 0, d = 0, h = 0, mi = 0, s = 0;
  if (sscanf(iso, "%4d-%2d-%2dT%2d:%2d:%2d", &y, &mo, &d, &h, &mi, &s) != 6 || mo < 1 || mo > 12 || d < 1 || d > 31)
    return 0;
  // Days from 1970-01-01 (H. Hinnant's days_from_civil), the string is UTC.
  y -= mo <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  const int64_t days = static_cast<int64_t>(era) * 146097 + doe - 719468;
  const int64_t epoch = days * 86400 + h * 3600 + mi * 60 + s;
  return epoch > 0 && epoch < static_cast<int64_t>(UINT32_MAX) ? static_cast<uint32_t>(epoch) : 0;
}

bool summary(JsonDocument& out) {
  JsonDocument doc(psramJson());
  if (!readCache(doc) || doc["cities"].size() == 0) {
    out["error"] = "no weather yet: the user has no cities, or the 天气 app has not loaded while online";
    return false;
  }
  const size_t chosen = defaultIndex(doc.as<JsonVariantConst>());
  JsonObjectConst city = doc["cities"][chosen];
  out["city"] = city["name"] | "";
  if (const char* admin = city["admin"] | ""; admin[0]) out["region"] = admin;
  std::tm at{};
  const uint32_t updated = updatedAt(doc.as<JsonVariantConst>());
  if (updated && TimeUtils::getLocalDateTime(updated, at)) {
    char text[24];
    snprintf(text, sizeof(text), "%04d-%02d-%02d %02d:%02d", at.tm_year + 1900, at.tm_mon + 1, at.tm_mday, at.tm_hour,
             at.tm_min);
    out["updated_local_time"] = text;
  }
  if (city["now"].isNull()) {
    out["error"] = "no weather data for this city right now";
    return false;
  }
  JsonObjectConst now = city["now"];
  JsonObject n = out["now"].to<JsonObject>();
  n["condition"] = now["text"] | "";
  n["temperature_c"] = now["temp"] | 0;
  n["feels_like_c"] = now["feels"] | 0;
  n["humidity_percent"] = now["humidity"] | 0;
  n["wind"] = now["windDir"] | "";
  n["wind_level"] = now["wind"] | 0;
  JsonObjectConst today = city["today"];
  JsonObject t = out["today"].to<JsonObject>();
  t["high_c"] = today["max"] | 0;
  t["low_c"] = today["min"] | 0;
  t["rain_chance_percent"] = today["pop"] | 0;
  t["sunrise"] = today["sunrise"] | "";
  t["sunset"] = today["sunset"] | "";
  t["uv_index"] = today["uv"] | 0;
  JsonArray days = out["next_days"].to<JsonArray>();
  int i = 0;
  for (JsonObjectConst d : city["daily"].as<JsonArrayConst>()) {
    if (i++ == 0) continue;  // today
    if (i > 4) break;
    JsonObject day = days.add<JsonObject>();
    day["day"] = d["wd"] | "";
    day["condition"] = d["text"] | "";
    day["low_c"] = d["min"] | 0;
    day["high_c"] = d["max"] | 0;
    day["rain_chance_percent"] = d["pop"] | 0;
  }
  JsonArray others = out["other_cities"].to<JsonArray>();
  size_t index = 0;
  for (JsonObjectConst c : doc["cities"].as<JsonArrayConst>()) {
    if (index++ == chosen || c["now"].isNull()) continue;
    JsonObject o = others.add<JsonObject>();
    o["city"] = c["name"] | "";
    o["condition"] = c["now"]["text"] | "";
    o["temperature_c"] = c["now"]["temp"] | 0;
  }
  return true;
}

void dump() {
  JsonDocument doc(psramJson());
  const bool have = load(doc);
  logSerial.printf("WEATHER status=%u busy=%d gen=%u cities=%u updatedAt=%s\n", static_cast<unsigned>(status()), busy(),
                   static_cast<unsigned>(generation()), have ? static_cast<unsigned>(doc["cities"].size()) : 0u,
                   have ? (doc["updatedAt"] | "") : "");
  if (!have) return;
  for (JsonObjectConst c : doc["cities"].as<JsonArrayConst>()) {
    logSerial.printf("  %s%s (%s) id=%s now=%d %s %s hourly=%u daily=%u\n", c["name"] | "", (c["default"] | false) ? " *" : "",
                     c["admin"] | "", c["id"] | "", c["now"]["temp"] | 0, c["now"]["text"] | "-", c["now"]["icon"] | "-",
                     static_cast<unsigned>(c["hourly"].size()), static_cast<unsigned>(c["daily"].size()));
  }
}

}  // namespace weather
