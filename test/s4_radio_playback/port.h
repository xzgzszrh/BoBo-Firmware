#pragma once
#include "../s4_playback/sim.h"  // same real executor, short-write audio port, SD and FreeRTOS mailbox fixture
#include "media/ResolvedSource.h"

namespace stationtest {
inline std::atomic<unsigned> generation{7}, epoch{1}, scope{1}, tasks{0}, wifiLeases{0}, allocations{0};
inline std::atomic<bool> confirmed{true}, wifi{true}, failTask{false};
inline thread_local bool onNet = false;
}  // namespace stationtest
namespace bobocloud {
inline uint32_t accountGeneration() { return stationtest::generation; }
struct Status {
  bool lastCheckinOk, registered, bound;
  std::string ownerId;
};
inline Status status() { return {stationtest::confirmed, true, true, "id"}; }
bobo::svc::Result requestMediaSource(const std::string&, uint32_t, media::sources::detail::Destination);
}  // namespace bobocloud
namespace media::podcast {
enum class Kind { None, Radio };
inline Kind kindOf(std::string_view id) {
  return id.substr(0, 6) == "radio." && sources::detail::validId(id) ? Kind::Radio : Kind::None;
}
inline std::string currentScope() { return stationtest::scope ? std::string(64, char('a' + stationtest::scope)) : ""; }
}  // namespace media::podcast
namespace NetworkStartup {
struct WifiLease {
  WifiLease(bool, bool) { ++stationtest::wifiLeases; }
  ~WifiLease() { --stationtest::wifiLeases; }
};
struct Transfer {
  Transfer() { assert(stationtest::onNet); }
  ~Transfer() {}
};
inline uint32_t radioGeneration() { return stationtest::epoch; }
}  // namespace NetworkStartup
constexpr int WL_CONNECTED = 3;
inline struct Wifi {
  int status() const { return stationtest::wifi ? WL_CONNECTED : 0; }
} WiFi;
struct NetTask {
  std::thread thread;
  std::atomic<bool> parked{false};
};
inline thread_local NetTask* netSelf = nullptr;
inline constexpr int eSuspended = 1;
inline int eTaskGetState(TaskHandle_t t) { return static_cast<NetTask*>(t)->parked ? eSuspended : 0; }
struct Parked {};
inline void vTaskSuspend(TaskHandle_t h) {
  assert(!h && netSelf);
  netSelf->parked = true;
  throw Parked{};
}
inline int xTaskCreateWithCaps(void (*fn)(void*), const char*, unsigned bytes, void* arg, int, TaskHandle_t* handle,
                               int caps) {
  assert(bytes >= 32 * 1024 && caps == (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (stationtest::failTask) return 0;
  auto* t = new NetTask;
  *handle = t;
  assert(++stationtest::tasks == 1);
  t->thread = std::thread([=] {
    stationtest::onNet = true;
    netSelf = t;
    try {
      fn(arg);
    } catch (const Parked&) {
    }
  });
  return pdPASS;
}
inline void vTaskDeleteWithCaps(TaskHandle_t h) {
  auto* t = static_cast<NetTask*>(h);
  assert(!stationtest::onNet && t && t->parked);
  t->thread.join();
  delete t;
  --stationtest::tasks;
}
