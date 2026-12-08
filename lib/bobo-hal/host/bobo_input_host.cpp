// bobo-hal host backend: <bobo/input.h> defaults for PC tests (EventFrame mode of host/bobo_backend/input.h).
// Every definition is weak: a test that wants other behaviour (its own clock, a scripted queue) defines the
// function itself. The queue is a mutex + condition variable (host only; firmware backends use their own
// RTOS queue). poll() is the portable EventPump - the same classification code an event-queue backend
// (SiFli) runs - over that queue, with real waits.
#include <bobo/input.h>

#if !BOBO_INPUT_HOST_HALGPIO

#include <bobo/os.h>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>

#define BOBO_INPUT_HOST_WEAK __attribute__((weak))

namespace bobo::input {
namespace {
struct HostInput {
  std::mutex m;
  std::condition_variable cv;
  std::deque<Event> q;
  EventPump pump;
  EventFrame frame;
  EventFrame::Config config;
};
HostInput& host() {
  static HostInput h;
  return h;
}
bool recvRaw(Event& e, uint32_t waitMs) {
  HostInput& h = host();
  std::unique_lock<std::mutex> lock(h.m);
  const auto ready = [&] { return !h.q.empty(); };
  if (waitMs == kForever) {
    h.cv.wait(lock, ready);
  } else if (!h.cv.wait_for(lock, std::chrono::milliseconds(waitMs), ready)) {
    return false;
  }
  e = h.q.front();
  h.q.pop_front();
  return true;
}
}  // namespace

BOBO_INPUT_HOST_WEAK Device& device() { return host().frame; }

BOBO_INPUT_HOST_WEAK void configureHost(const EventFrame::Config& config) {
  host().config = config;
  host().frame.configure(config);
  host().pump.touch.setConfig(config.touch);
}

BOBO_INPUT_HOST_WEAK void resetHost() {
  HostInput& h = host();
  std::lock_guard<std::mutex> lock(h.m);
  h.q.clear();
  h.pump = EventPump{};
  h.pump.touch.setConfig(h.config.touch);
  h.frame = EventFrame{};
  h.frame.configure(h.config);
}

BOBO_INPUT_HOST_WEAK bool poll(Event& event, uint32_t waitMs) {
  return host().pump.poll(event, waitMs, recvRaw, [] { return os::now_ms(); });
}

BOBO_INPUT_HOST_WEAK bool post(const Event& event) {
  HostInput& h = host();
  {
    std::lock_guard<std::mutex> lock(h.m);
    Event e = event;
    e.flags = static_cast<uint8_t>(e.flags | kInjected);
    if (!e.tMs) e.tMs = os::now_ms();
    h.q.push_back(e);
  }
  h.cv.notify_one();
  return true;
}

BOBO_INPUT_HOST_WEAK void dispatch(const Event& event) { device().push(event); }

BOBO_INPUT_HOST_WEAK bool setKeyPolicy(uint8_t key, KeyPolicy policy) {
  if (key >= kKeyCount) return false;
  host().pump.keys.setPolicy(key, policy);
  return true;
}

BOBO_INPUT_HOST_WEAK KeyPolicy keyPolicy(uint8_t key) { return host().pump.keys.policy(key); }

BOBO_INPUT_HOST_WEAK uint32_t nextSampleMs() {
  const uint32_t a = device().nextSampleMs(), b = host().pump.nextDueMs(os::now_ms());
  return a < b ? a : b;
}

BOBO_INPUT_HOST_WEAK Caps caps() {
  Caps c = host().config.caps;
  c.events = true;
  return c;
}

BOBO_INPUT_HOST_WEAK size_t wakeSources(WakeSource* out, size_t max) {
  if (!out || max == 0) return 0;
  WakeSource w;
  w.kind = Kind::Key;
  w.code = BTN_POWER;
  w.light = true;
  w.deep = true;
  out[0] = w;
  return 1;
}

BOBO_INPUT_HOST_WEAK bool boardHasTouch() { return host().config.caps.touch; }
BOBO_INPUT_HOST_WEAK bool boardHasHomeKey() { return host().config.caps.homeKey; }
#if BOBO_PM_LIGHT_SLEEP
BOBO_INPUT_HOST_WEAK bool armLightSleep() { return false; }  // a PC does not sleep between passes
#endif

}  // namespace bobo::input

#endif  // !BOBO_INPUT_HOST_HALGPIO
