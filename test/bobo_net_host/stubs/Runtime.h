// test/bobo_net_host: the Arduino runtime NetworkStartup.cpp needs under -DSIMULATOR - a virtual clock (delay()
// advances it at once, a hook sees every delay), a log the tests can search, and the Wi-Fi driver as a scripted
// station (TestWifi). Everything is inline: one definition per program.
#pragma once

#include <atomic>
#include <cassert>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

inline std::atomic<uint32_t> ticks{0};
inline uint32_t millis() { return ticks.load(); }
inline std::function<void(uint32_t)> delayHook;  // called after every delay() with the new time
inline void delay(unsigned long ms) {
  ticks.fetch_add(static_cast<uint32_t>(ms));
  if (delayHook) delayHook(ticks.load());
}
namespace bobo::time {  // bobo::time: this fake clock
inline unsigned long millis() { return ::millis(); }
inline void delay(uint32_t ms) { ::delay(ms); }
}  // namespace bobo::time
inline uint32_t getCpuFrequencyMhz() { return 240; }

inline std::mutex logMutex;
inline std::vector<std::string> logs;
inline void testLog(const char* fmt, ...) {
  char line[512];
  va_list args;
  va_start(args, fmt);
  vsnprintf(line, sizeof(line), fmt, args);
  va_end(args);
  std::lock_guard<std::mutex> lock(logMutex);
  logs.emplace_back(line);
}
inline bool logged(const char* part) {
  std::lock_guard<std::mutex> lock(logMutex);
  for (const auto& line : logs)
    if (line.find(part) != std::string::npos) return true;
  return false;
}

enum wifi_mode_t { WIFI_MODE_NULL = 0, WIFI_OFF = 0, WIFI_STA = 1, WIFI_AP = 2, WIFI_AP_STA = 3 };
enum wl_status_t {
  WL_IDLE_STATUS = 0,
  WL_NO_SSID_AVAIL = 1,
  WL_SCAN_COMPLETED = 2,
  WL_CONNECTED = 3,
  WL_CONNECT_FAILED = 4,
  WL_CONNECTION_LOST = 5,
  WL_DISCONNECTED = 6,
  WL_STOPPED = 254,
};
enum wifi_scan_method_t { WIFI_FAST_SCAN = 0, WIFI_ALL_CHANNEL_SCAN = 1 };
enum wifi_sort_method_t { WIFI_CONNECT_AP_BY_SIGNAL = 0 };
constexpr int WIFI_SCAN_RUNNING = -1, WIFI_SCAN_FAILED = -2;

// The station: a join either succeeds at once (reachable) or never answers (an AP that is away).
struct TestWifi {
  std::atomic<wifi_mode_t> currentMode{WIFI_OFF};
  std::atomic<wl_status_t> currentStatus{WL_DISCONNECTED};
  std::atomic<int> begins{0}, modeChanges{0};
  bool reachable = true;  // a saved network answers
  bool autoReconnect = false, sleep = true;
  std::string joined, password;
  wl_status_t status() { return currentStatus; }
  wifi_mode_t getMode() { return currentMode; }
  bool mode(wifi_mode_t m) {
    if (m != currentMode) ++modeChanges;
    currentMode = m;
    if ((m & WIFI_STA) == 0) currentStatus = (m == WIFI_OFF) ? WL_STOPPED : WL_DISCONNECTED;
    return true;
  }
  bool disconnect(bool = false, bool = false, unsigned long = 100) {
    currentStatus = WL_DISCONNECTED;
    return true;
  }
  wl_status_t begin(const char* ssid, const char* pass, int32_t = 0) {
    ++begins;
    joined = ssid;
    password = pass;
    currentStatus = reachable ? WL_CONNECTED : WL_DISCONNECTED;
    return currentStatus;
  }
  void persistent(bool) {}
  void setAutoReconnect(bool v) { autoReconnect = v; }
  bool getAutoReconnect() { return autoReconnect; }
  void setSleep(bool v) { sleep = v; }
  bool getSleep() { return sleep; }
  void setHostname(const char*) {}
  void setScanMethod(wifi_scan_method_t) {}
  void setSortMethod(wifi_sort_method_t) {}
  int scanComplete() { return WIFI_SCAN_FAILED; }
  std::string SSID() { return currentStatus == WL_CONNECTED ? joined : std::string(); }
  std::string psk() { return password; }
  int channel() { return 6; }
  int RSSI() { return -50; }
};
inline TestWifi WiFi;
