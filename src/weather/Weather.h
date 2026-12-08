#pragma once

#include <ArduinoJson.h>
#include <SdPaths.h>

#include <cstddef>
#include <cstdint>
#include <string>

// 天气 on the device: the user's frequent cities and their weather from BoBo
// Cloud (GET /api/device/v1/weather, POST /api/device/v1/weather/cities;
// bobo-cloud docs/API.md "设备端天气"). The cloud formats everything (Chinese
// condition text, integer values, icon keys); the device only draws. One
// request at a time runs on a short-lived worker task; the last good response
// is kept at kCachePath, so the app shows the weather offline ("更新于 HH:MM").
namespace weather {

constexpr const char* kCachePath = sdpaths::kWeatherFile;
constexpr int kMaxCities = 10;
constexpr int kHours = 12;
constexpr int kDays = 7;

enum class Status : uint8_t { Idle, Loading, Ok, Offline, NotBound, Failed };

// The cloud's icon keys (sun, moon, partly, partly-night, cloud, fog, drizzle,
// rain, heavy-rain, snow, sleet, thunder); unknown keys draw a cloud.
enum class Icon : uint8_t { Sun, Moon, Partly, PartlyNight, Cloud, Fog, Drizzle, Rain, HeavyRain, Snow, Sleet, Thunder };
Icon iconFromKey(const char* key);

// A city the device can add without a keyboard (the keyboard has no Chinese).
struct Preset {
  const char* name;
  const char* admin;
  float latitude, longitude;
};
const Preset* presets(size_t& count);

// The BoBo website's weather page, where any city can be added.
std::string webUrl();

// Each starts one request unless one is running (then false). refresh(false)
// is the automatic load when the app opens; a tap passes true, which also
// resumes a paused Wi-Fi search. City changes are always user requests.
bool refresh(bool userInitiated);
bool addCity(const Preset& city);
// Any city by coordinates, e.g. one of the user's saved places (its label as the
// name, its city as the region; GCJ-02 is close enough for the weather).
bool addCity(const char* name, const char* admin, double latitude, double longitude);
bool removeCity(const char* id);
bool moveCity(const char* id, int dir);
bool setDefault(const char* id);
bool busy();

// Bumped whenever a request starts or finishes.
uint32_t generation();
Status status();
// The cloud's message for a refused change (400 / 404, e.g. 最多添加 10 个城市), else empty.
std::string message();

// Copies the latest response into out: this boot's last result, else the SD
// cache. False when there is none.
bool load(JsonDocument& out);
// updatedAt of a response as epoch seconds; 0 when missing or malformed.
uint32_t updatedAt(JsonVariantConst root);

// 我的地址 (GET /api/device/v1/places, bobo-cloud docs/API.md 6.10): the user's
// saved places, offered by 添加城市 → 从我的地址添加. The request shares the
// worker (one at a time, bumps generation()); the result stays in RAM for this
// boot and has its own status, so weather status()/message() are untouched.
bool fetchPlaces();
Status placesStatus();
// Copies the last good places response ({"places":[{id,label,kind,address,city,lat,lng,default}]}); false when none.
bool places(JsonDocument& out);

// The default city's weather from the SD cache, shaped for the voice assistant.
bool summary(JsonDocument& out);
// Serial WEATHER:DUMP: status and one line per cached city.
void dump();

}  // namespace weather
