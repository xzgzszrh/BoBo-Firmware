// test/bobo_net_host: the network service's lease rules through the bobo::net names.
// The code under test is the firmware's own src/NetworkStartup.cpp, copied unchanged and compiled with
// -DSIMULATOR (its radio-task passes then run synchronously inside kick()/tick()); <bobo/net.h> comes from the
// bobo-hal host backend, which forwards every bobo::net name to it exactly as the ESP32 backend does on the
// device. Stand-ins: stubs/ (a scripted Wi-Fi station, a virtual clock, one saved network).
// Under -DSIMULATOR every caller counts as the UI task (NetworkStartup.cpp onUiTask()), so the retry spacing
// tested here is a user's session (at once, then 15 s); the background schedule (15 s, 30 s, 1 min, 5 min) needs
// the radio task and is on the on-device checklist.
#include <bobo/net.h>
#include <bobo/net_wifi.h>

#include <GfxRenderer.h>
#include <stand_ins.h>

#include <cassert>
#include <cstdio>
#include <string>
#include <type_traits>

namespace net = bobo::net;
using R = net::ConnectResult;

// The host bridge must hand out the firmware's own types, like the ESP32 backend.
static_assert(std::is_same_v<net::Lease, NetworkStartup::WifiLease>);
static_assert(std::is_same_v<net::Transfer, NetworkStartup::Transfer>);
static_assert(std::is_same_v<net::ConnectResult, NetworkStartup::ConnectResult>);
static_assert(!std::is_copy_constructible_v<net::Lease> && !std::is_copy_assignable_v<net::Lease>);

namespace {

// tick() at every millisecond boundary of interest: advance to `t` in steps, the main loop passing each step.
void runTo(uint32_t t, uint32_t step = 1000) {
  while (ticks.load() < t) {
    const uint32_t next = ticks.load() + step < t ? ticks.load() + step : t;
    ticks = next;
    net::tick();
  }
}

bool radioUp() { return WiFi.getMode() != WIFI_OFF && net::radioOn(); }

// A join was asked for and is under way: on the device the radio's task starts it after the call returns
// (Started); under -DSIMULATOR it already ran inside the call (Connecting).
bool joining(R r) { return r == R::Started || r == R::Connecting; }

void refcount() {
  {
    net::Lease first;
    assert(first.held() && !radioUp());
    assert(first.connect() == R::Connected && radioUp() && net::online() && WiFi.begins == 1);
    assert(net::active() == net::Link::Wifi);
    {
      net::Lease second;
      assert(second.connect() == R::Connected && WiFi.begins == 1);  // joined already: no second join
    }
    runTo(10 * 60 * 1000);  // the first lease still holds: no linger, no shutdown
    assert(radioUp() && WiFi.begins == 1);
  }
  const uint32_t released = ticks.load();
  runTo(released + 29999, 100);
  assert(radioUp());  // a user's session lingers 30 s (设置 › Wi-Fi 保持连接 default)
  runTo(released + 30000, 1);
  assert(!radioUp() && !net::online() && mcp::closes == 1 && logged("Radio off"));
  assert(net::active() == net::Link::None);
}

void holdOnly() {
  net::Lease lease(true);  // holding keeps a link up, it does not bring one up
  runTo(60000);
  assert(!radioUp() && WiFi.begins == 0);
  assert(lease.connect() == R::Connected && WiFi.begins == 1);
  lease.release();
  assert(!lease.held());
  lease.release();  // a second release is harmless
}

void shutdownWaits() {
  net::Lease lease;
  assert(lease.connect() == R::Connected);
  net::shutdown();
  runTo(5 * 60 * 1000);
  assert(radioUp());  // a held lease is never torn down by another user's shutdown
  lease.release();    // the last lease lets go: the pending shutdown runs at once, no linger
  assert(!radioUp());
}

void lingerSettings() {
  SETTINGS.wifiKeep = CrossPointSettings::WIFI_KEEP_5MIN;
  {
    net::Lease lease;
    lease.connect();
  }
  uint32_t t0 = ticks.load();
  runTo(t0 + 5 * 60 * 1000 - 1000);
  assert(radioUp());
  runTo(t0 + 5 * 60 * 1000);
  assert(!radioUp());
  // 30 s setting, but the user touched the device within 2 min: the link stays 2 min.
  SETTINGS.wifiKeep = CrossPointSettings::WIFI_KEEP_30S;
  {
    net::Lease lease;
    lease.connect();
  }
  t0 = ticks.load();
  HalDisplay::inputAt = t0;
  runTo(t0 + 119000);
  assert(radioUp());
  runTo(t0 + 120000);
  assert(!radioUp());
}

void waitTimeout() {
  WiFi.reachable = false;
  net::Lease lease;
  const uint32_t t0 = ticks.load();
  assert(!lease.wait(3000));
  const uint32_t spent = ticks.load() - t0;
  assert(spent >= 3000 && spent < 3200 && WiFi.begins == 1);
}

void waitCancel() {
  WiFi.reachable = false;
  std::atomic<bool> cancel{false};
  const uint32_t t0 = ticks.load();
  delayHook = [&](uint32_t now) {
    if (now >= t0 + 500) cancel = true;
  };
  net::Lease lease;
  assert(!lease.wait(60000, &cancel));
  const uint32_t spent = ticks.load() - t0;
  assert(spent >= 500 && spent < 700);
  delayHook = nullptr;
}

void waitUnavailable() {
  testStore.saved = false;  // nothing to join: the caller learns it at once
  net::Lease lease;
  const uint32_t t0 = ticks.load();
  assert(!lease.wait(60000) && ticks.load() == t0 && WiFi.begins == 0);
  assert(net::request() == R::Unavailable && !net::backgroundAllowed());
}

// The retry scenarios run on odd milliseconds; the even-millisecond case has its own regression scenario
// ("even-ms-pause" below: NetworkStartup.cpp records the first failure as millis() | 1, one ahead of millis()).
void offlineRetry() {
  ticks = 1;
  WiFi.reachable = false;
  net::Lease lease;
  assert(joining(lease.connect()) && WiFi.begins == 1);
  runTo(15000, 1000);
  assert(WiFi.begins == 1 && net::userConnecting());
  runTo(15001, 1);  // the attempt expires after 15 s; the first retry starts at once
  assert(logged("attempt expired") && WiFi.begins == 2 && !net::autoReconnectPaused());
  runTo(30001, 1);  // second expiry: now 15 s apart (a user's session)
  assert(WiFi.begins == 2);
  runTo(45000, 1000);
  assert(WiFi.begins == 2 && net::request() != R::Connected);
  runTo(45001, 1);
  assert(WiFi.begins == 3);
  WiFi.reachable = true;  // the network is back: the next attempt joins
  runTo(75001, 1000);
  assert(net::online() && WiFi.begins == 4 && lease.connect() == R::Connected);
}

void searchPause() {
  ticks = 1;
  WiFi.reachable = false;
  net::Lease lease;
  lease.connect();
  runTo(9 * 60 * 1000 + 1, 1000);
  assert(!net::autoReconnectPaused() && WiFi.begins > 10);  // still retrying after 9 min
  runTo(11 * 60 * 1000 + 1, 1000);
  assert(net::autoReconnectPaused() && logged("paused"));
  assert(!net::backgroundAllowed());
  const int before = WiFi.begins;
  runTo(25 * 60 * 1000, 1000);
  assert(WiFi.begins == before);  // paused: no more joins in the background
  assert(joining(net::request()) && !net::autoReconnectPaused());  // a user's request resumes at once
  assert(WiFi.begins == before + 1);
}

// Regression (behaviour fix): the first failed attempt of a session expiring at an even
// millisecond paused the background search at once instead of after 10 min - unreachableSince = millis() | 1 is
// one ahead of millis(), and the unsigned difference in the same pass wrapped to 0xFFFFFFFF >= 10 min. The check
// now compares the signed difference: no pause, the first retry starts at once as on an odd millisecond.
void evenMsPause() {
  ticks = 0;
  WiFi.reachable = false;
  net::Lease lease;
  lease.connect();
  runTo(15000, 1000);  // expiry at t = 15000 (even)
  std::printf("even-ms-pause: paused=%d begins=%d (10-minute rule: paused=0 begins=2)\n",
              net::autoReconnectPaused() ? 1 : 0, static_cast<int>(WiFi.begins));
  assert(!net::autoReconnectPaused() && WiFi.begins == 2);
}

void transferBusy() {
  ticks = 1;  // odd: the end is recorded as millis() | 1 (at an even millisecond busy() is false for that 1 ms)
  assert(!net::busy());
  {
    net::Transfer t;
    assert(net::busy());
  }
  assert(net::busy());  // a burst of requests keeps full speed for 2 s
  ticks += 1999;
  assert(net::busy());
  ticks += 1;
  assert(!net::busy());
}

void jobs() {
  assert(net::tryJob(0) && !net::tryJob(0));  // one background job at a time
  {
    std::atomic<bool> cancel{false};
    const uint32_t t0 = ticks.load();
    net::JobSlot slot(300, &cancel);  // waits for the slot, then gives up
    assert(!slot.held() && ticks.load() - t0 >= 300);
  }
  net::endJob();
  {
    net::JobSlot slot(300);
    assert(slot.held());
  }
  {
    net::Exclusive voice;  // the voice chat: no background job meanwhile
    assert(net::exclusive() && !net::tryJob(0));  // (backgroundHeapOk() is always true under -DSIMULATOR)
  }
  assert(!net::exclusive());
  net::readerBusyFor(1000);  // reader-first
  assert(net::readerBusy() && !net::tryJob(0));
  ticks += 1000;
  assert(!net::readerBusy() && net::tryJob(0));
  net::endJob();
  net::readerBusyFor(5000);
  net::readerDone();
  assert(!net::readerBusy());
}

void generation() {
  const uint32_t g0 = net::radioGeneration();
  {
    net::Lease lease;
    lease.connect();
    assert(net::radioGeneration() == g0 + 1);
    net::shutdown();
  }
  assert(!radioUp());
  net::Lease again;
  again.connect();
  assert(net::radioGeneration() == g0 + 2);  // a connection kept from the earlier session is dead
}

void picker() {
  GfxRenderer renderer;
  net::wifi::beginSelection();
  assert(net::request() == R::Unavailable && WiFi.begins == 0);  // background joins wait for the picker
  assert(net::wifi::connect("picker-test", "picker-secret") == R::Connected);
  assert(WiFi.joined == "picker-test" && WiFi.begins == 1);
  net::wifi::endSelection();
  net::shutdown(renderer);  // the pages' older spelling
  runTo(60000, 1000);
  assert(!radioUp());
}

}  // namespace

int main(int argc, char** argv) {
  assert(argc == 2);
  const std::string test = argv[1];
  if (test == "refcount") refcount();
  else if (test == "hold-only") holdOnly();
  else if (test == "shutdown-waits") shutdownWaits();
  else if (test == "linger") lingerSettings();
  else if (test == "wait-timeout") waitTimeout();
  else if (test == "wait-cancel") waitCancel();
  else if (test == "wait-unavailable") waitUnavailable();
  else if (test == "offline-retry") offlineRetry();
  else if (test == "pause") searchPause();
  else if (test == "transfer-busy") transferBusy();
  else if (test == "jobs") jobs();
  else if (test == "generation") generation();
  else if (test == "picker") picker();
  else if (test == "even-ms-pause") evenMsPause();
  else assert(false && "unknown scenario");
  // NetworkStartup never logs a network name or a password (as test/planner_network checks).
  for (const char* secret : {"home-test", "home-secret", "picker-test", "picker-secret"}) assert(!logged(secret));
  std::printf("PASS lease/%s\n", test.c_str());
  return 0;
}
