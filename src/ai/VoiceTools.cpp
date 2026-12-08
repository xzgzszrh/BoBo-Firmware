#include "VoiceTools.h"
#include "reading/WeReadBookPath.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <HalClock.h>
#include <HalFrontlight.h>
#include <bobo/input.h>
#include <HalPowerManager.h>
#include <Logging.h>
#include <bobo/net_wifi.h>

#include <algorithm>
#include <cstring>
#include <iterator>

#include "CrossPointSettings.h"
#include "RecentBooksStore.h"
#include "VoiceAudio.h"
#include "weather/Weather.h"

namespace voice {
namespace {

bool getDeviceStatus(JsonObjectConst, JsonDocument& out) {
  out["battery_percent"] = powerManager.getBatteryPercentage();
  out["usb_power"] = bobo::input::isUsbConnected();
  out["speaker_volume"] = voiceAudio().volume();
  if (Frontlight.present()) {
    out["frontlight_on"] = Frontlight.isOn();
    out["frontlight_brightness"] = Frontlight.brightness();
  }
  if (bobo::net::wifi::connected()) out["wifi_rssi_dbm"] = bobo::net::wifi::rssi();
  struct tm now;
  // An unset RTC reads back as a nonsense date; only report a plausible one.
  if (halClock.localTime(now) && now.tm_year >= 124 && now.tm_year < 200) {
    char text[24];
    strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &now);
    out["local_time"] = text;
  }
  return true;
}

bool setVolume(JsonObjectConst args, JsonDocument& out) {
  if (!args["volume"].is<int>()) return false;
  setSpeakerVolume(args["volume"].as<int>());
  SETTINGS.saveToFile();
  out["speaker_volume"] = voiceAudio().volume();
  return true;
}

bool hasFrontlight() { return Frontlight.present(); }

bool setFrontlight(JsonObjectConst args, JsonDocument& out) {
  if (!args["brightness"].is<int>()) return false;
  const int brightness = std::clamp(args["brightness"].as<int>(), 0, 100);
  const bool on = brightness > 0;
  if (on) Frontlight.setBrightness(static_cast<uint8_t>(brightness));
  Frontlight.setOn(on);
  // Persist like the control center does, so the change survives sleep.
  if (on) SETTINGS.frontlightBrightness = static_cast<uint8_t>(brightness);
  SETTINGS.frontlightOn = on ? 1 : 0;
  SETTINGS.saveToFile();
  out["frontlight_on"] = on;
  out["frontlight_brightness"] = Frontlight.brightness();
  return true;
}

bool getRecentBooks(JsonObjectConst, JsonDocument& out) {
  JsonArray books = out["books"].to<JsonArray>();
  for (const auto& book : RECENT_BOOKS.getBooks()) {
    if (books.size() >= 5) break;
    if (!reading::bookPathAvailable(book.path)) continue;
    JsonObject b = books.add<JsonObject>();
    b["title"] = book.title;
    if (!book.author.empty()) b["author"] = book.author;
  }
  out["note"] = "most recently opened first";
  return true;
}

// The 天气 app's last response (SD cache): no network on the voice task.
bool getWeather(JsonObjectConst, JsonDocument& out) { return weather::summary(out); }

constexpr Tool kTools[] = {
    {"get_device_status", "查询阅读器当前状态：电量、是否接电源、扬声器音量、前光开关与亮度、Wi-Fi 信号、本地时间。",
     R"({"type":"object","properties":{}})", getDeviceStatus},
    {"set_volume", "设置阅读器扬声器音量（0-100）。",
     R"({"type":"object","properties":{"volume":{"type":"integer","minimum":0,"maximum":100,"description":"音量百分比"}},"required":["volume"]})",
     setVolume},
    {"set_frontlight", "调节阅读器前光亮度（0-100），0 表示关闭前光。",
     R"({"type":"object","properties":{"brightness":{"type":"integer","minimum":0,"maximum":100,"description":"亮度百分比，0 为关闭"}},"required":["brightness"]})",
     setFrontlight, hasFrontlight},
    {"get_recent_books", "列出用户最近在阅读器上打开的书（书名与作者，最近的在前）。",
     R"({"type":"object","properties":{}})", getRecentBooks},
    {"weather_now",
     "查询用户常用城市的天气（设备“天气”应用最近一次同步的数据，含更新时间）：默认城市的当前天气、今天最高最低温、"
     "降水概率、日出日落、未来三天，以及其它常用城市的当前温度。",
     R"({"type":"object","properties":{}})", getWeather},
};

}  // namespace

const Tool* tools(size_t& count) {
  count = sizeof(kTools) / sizeof(kTools[0]);
  return kTools;
}

bool callTool(const char* name, JsonObjectConst args, std::string& out) {
  JsonDocument result;
  bool ok = false;
  const auto* tool =
      std::find_if(std::begin(kTools), std::end(kTools), [name](const Tool& t) { return !strcmp(t.name, name); });
  if (tool == std::end(kTools) || !tool->available()) {
    result["error"] = "unknown tool";
  } else if (!(ok = tool->call(args, result)) && result["error"].isNull()) {
    result["error"] = "invalid arguments";
  }
  out.clear();
  serializeJson(result, out);
  LOG_INF("VOICE", "tool completed (ok=%d, bytes=%u)", ok, static_cast<unsigned>(out.size()));
  return ok;
}

}  // namespace voice
