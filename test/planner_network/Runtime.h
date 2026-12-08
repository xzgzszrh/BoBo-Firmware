#pragma once

#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

inline std::atomic<uint32_t> ticks{0};
inline uint32_t millis() { return ticks.load(); }
inline void delay(unsigned long ms) { ticks.fetch_add(ms); }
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
  WL_IDLE_STATUS,
  WL_NO_SSID_AVAIL,
  WL_SCAN_COMPLETED,
  WL_CONNECTED,
  WL_CONNECT_FAILED,
  WL_CONNECTION_LOST,
  WL_DISCONNECTED,
  WL_STOPPED
};
constexpr int WIFI_SCAN_RUNNING = -1, WIFI_ALL_CHANNEL_SCAN = 1, WIFI_CONNECT_AP_BY_SIGNAL = 1;
struct TestWifi {
  std::atomic<wifi_mode_t> currentMode{WIFI_OFF};
  std::atomic<wl_status_t> currentStatus{WL_DISCONNECTED};
  std::atomic<int> begins{0}, stops{0};
  bool failMode = false, failDisconnect = false, autoConnect = false, reconnect = false;
  wl_status_t beginResult = WL_DISCONNECTED;
  int scan = -2;
  std::string selected, password;
  wl_status_t status() { return currentStatus; }
  wifi_mode_t getMode() { return currentMode; }
  bool mode(wifi_mode_t m) {
    if (failMode) return false;
    currentMode = m;
    if ((m & WIFI_STA) == 0) currentStatus = WL_DISCONNECTED;
    return true;
  }
  bool disconnect(bool off = false, bool = false) {
    ++stops;
    if (failDisconnect) return false;
    currentStatus = WL_DISCONNECTED;
    if (off) currentMode = static_cast<wifi_mode_t>(currentMode.load() & ~WIFI_STA);
    return true;
  }
  wl_status_t begin(const char* ssid, const char* pass) {
    selected = ssid;
    password = pass;
    currentStatus = autoConnect ? WL_CONNECTED : beginResult;
    ++begins;
    return currentStatus;
  }
  void persistent(bool) {}
  void setAutoReconnect(bool value) { reconnect = value; }
  void setHostname(const char*) {}
  void setScanMethod(int) {}
  void setSortMethod(int) {}
  int scanComplete() { return scan; }
};
inline TestWifi WiFi;

using TaskHandle_t = void*;
constexpr int pdPASS = 1, pdTRUE = 1;
constexpr uint32_t portMAX_DELAY = UINT32_MAX;
inline uint32_t pdMS_TO_TICKS(uint32_t value) { return value; }
inline std::function<void(uint32_t)> delayHook;
inline void vTaskDelay(uint32_t ms) {
  ticks.fetch_add(ms);
  if (delayHook) delayHook(ms);
  std::this_thread::sleep_for(std::chrono::milliseconds(1));
}
inline std::atomic<int> taskDeletes{0};
inline std::function<void()> taskDeleteHook;
inline void vTaskDelete(TaskHandle_t handle) {
  assert(!handle);
  if (taskDeleteHook) taskDeleteHook();
  ++taskDeletes;
}
inline int xPortGetCoreID() { return 0; }
inline unsigned uxTaskGetNumberOfTasks() { return 7; }
inline std::mutex taskMutex;
inline std::condition_variable taskCv;
inline bool workerAllowed = false;
inline unsigned notifications = 0;
inline std::atomic<bool> workerWaiting{false};
inline std::atomic<int> creations{0}, creationAttempts{0};
inline bool failCreation = false;
inline bool wereadWorkerAllowed = false, failWeReadCreation = false;
inline unsigned wereadNotifications = 0;
inline std::atomic<bool> wereadWaiting{false};
inline thread_local TaskHandle_t currentTask = nullptr;
inline std::atomic<unsigned> wereadHwmReads{0};
inline unsigned uxTaskGetStackHighWaterMark(TaskHandle_t handle) {
  assert(!handle && currentTask == reinterpret_cast<void*>(2));
  ++wereadHwmReads;
  return 8192;
}
inline std::atomic<int> wereadCreations{0}, wereadCreationAttempts{0};
inline int xTaskCreatePinnedToCore(void (*entry)(void*), const char* name, uint32_t stack, void* arg, int,
                                   TaskHandle_t* handle, int core) {
  if (std::string(name) == "WeReadJob") {
    ++wereadCreationAttempts;
    assert(stack == 14336 && core == 0 && !arg && handle);
    if (failWeReadCreation) return 0;
    ++wereadCreations;
    *handle = reinterpret_cast<void*>(2);
    std::thread([=] {
      currentTask = reinterpret_cast<void*>(2);
      {
        std::unique_lock<std::mutex> lock(taskMutex);
        taskCv.wait(lock, [] { return wereadWorkerAllowed; });
      }
      entry(arg);
    }).detach();
    return pdPASS;
  }
  ++creationAttempts;
  assert(stack == 12 * 1024 && core == 0 && arg == nullptr);
  if (failCreation) return 0;
  ++creations;
  *handle = reinterpret_cast<void*>(1);
  std::thread([=] {
    currentTask = reinterpret_cast<void*>(1);
    entry(arg);
  }).detach();
  return pdPASS;
}
inline void xTaskNotifyGive(TaskHandle_t handle) {
  assert(handle);
  std::lock_guard<std::mutex> lock(taskMutex);
  if (handle == reinterpret_cast<void*>(2))
    ++wereadNotifications;
  else
    ++notifications;
  taskCv.notify_all();
}
inline uint32_t ulTaskNotifyTake(int, uint32_t) {
  std::unique_lock<std::mutex> lock(taskMutex);
  if (currentTask == reinterpret_cast<void*>(2)) {
    wereadWaiting = true;
    taskCv.wait(lock, [] { return wereadWorkerAllowed && wereadNotifications; });
    wereadWaiting = false;
    const auto n = wereadNotifications;
    wereadNotifications = 0;
    return n;
  }
  workerWaiting = true;
  taskCv.wait(lock, [] { return workerAllowed && notifications; });
  workerWaiting = false;
  const auto n = notifications;
  notifications = 0;
  return n;
}
inline void allowWorker(bool allowed) {
  std::lock_guard<std::mutex> lock(taskMutex);
  workerAllowed = allowed;
  taskCv.notify_all();
}
inline void allowWeReadWorker() {
  std::lock_guard<std::mutex> lock(taskMutex);
  wereadWorkerAllowed = true;
  taskCv.notify_all();
}
template <typename Predicate>
void waitFor(Predicate predicate) {
  for (unsigned i = 0; i < 3000; ++i) {
    if (predicate()) return;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  assert(false && "host test timed out");
}
