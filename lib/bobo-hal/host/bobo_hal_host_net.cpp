// bobo-hal host backend: weak defaults of <bobo/net.h> / <bobo/net_wifi.h> in the own mode (a test without a
// <NetworkStartup.h>; see host/bobo_backend/net_types.h): a link that is always up unless a test clears
// bobo::net::host::link; leases and transfers are only counted. Every definition is weak, so a test replaces any
// of them by defining it. Never part of a firmware build.
//
//   g++ -std=c++20 ... -I lib/bobo-hal/include -I lib/bobo-hal/host lib/bobo-hal/host/bobo_hal_host_net.cpp
#define BOBO_NET_HOST_OWN 1
#include <bobo/net.h>
#include <bobo/net_wifi.h>

#define BOBO_HOST_WEAK __attribute__((weak))

namespace bobo::net {

namespace host {
std::atomic<int> leases{0};
std::atomic<int> transfers{0};
std::atomic<bool> link{true};
}  // namespace host

BOBO_HOST_WEAK Lease::Lease(const bool hold, const bool user) : user_(user) {
  if (hold) this->hold();
}
BOBO_HOST_WEAK Lease::~Lease() { release(); }
BOBO_HOST_WEAK void Lease::hold() {
  if (held_) return;
  held_ = true;
  ++host::leases;
}
BOBO_HOST_WEAK void Lease::release() {
  if (!held_) return;
  held_ = false;
  --host::leases;
}
BOBO_HOST_WEAK ConnectResult Lease::connect() {
  hold();
  return host::link.load() ? ConnectResult::Connected : ConnectResult::Unavailable;
}
BOBO_HOST_WEAK bool Lease::wait(uint32_t, const std::atomic<bool>* cancelled) {
  return connect() == ConnectResult::Connected && !(cancelled && cancelled->load());
}

BOBO_HOST_WEAK Transfer::Transfer() { ++host::transfers; }
BOBO_HOST_WEAK Transfer::~Transfer() { --host::transfers; }

BOBO_HOST_WEAK JobSlot::JobSlot(uint32_t, const std::atomic<bool>* cancelled) : held_(!(cancelled && cancelled->load())) {}
BOBO_HOST_WEAK JobSlot::~JobSlot() = default;

BOBO_HOST_WEAK Exclusive::Exclusive(const std::atomic<bool>*) {}
BOBO_HOST_WEAK Exclusive::~Exclusive() = default;

BOBO_HOST_WEAK Link active() { return host::link.load() ? Link::Wifi : Link::None; }
BOBO_HOST_WEAK bool online() { return host::link.load(); }
BOBO_HOST_WEAK bool radioOn() { return host::link.load(); }
BOBO_HOST_WEAK bool busy() { return host::transfers.load() > 0; }
BOBO_HOST_WEAK uint32_t radioGeneration() { return 1; }
BOBO_HOST_WEAK bool userConnecting() { return false; }
BOBO_HOST_WEAK bool autoReconnectPaused() { return false; }
BOBO_HOST_WEAK bool backgroundAllowed() { return host::link.load(); }
BOBO_HOST_WEAK bool keepJoinedWanted() { return false; }
BOBO_HOST_WEAK ConnectResult request() {
  return host::link.load() ? ConnectResult::Connected : ConnectResult::Unavailable;
}
BOBO_HOST_WEAK void noteUserRequest() {}
BOBO_HOST_WEAK bool due(const uint32_t lastMs, uint32_t) { return lastMs == 0; }
BOBO_HOST_WEAK bool backgroundHeapOk(size_t) { return true; }
BOBO_HOST_WEAK bool tryJob(size_t) { return true; }
BOBO_HOST_WEAK void endJob() {}
BOBO_HOST_WEAK void keepWindow() {}
BOBO_HOST_WEAK bool exclusive() { return false; }
BOBO_HOST_WEAK void readerBusyFor(uint32_t) {}
BOBO_HOST_WEAK void readerDone() {}
BOBO_HOST_WEAK bool readerBusy() { return false; }
BOBO_HOST_WEAK void tick() {}
BOBO_HOST_WEAK void shutdown() {}
BOBO_HOST_WEAK void shutdown(GfxRenderer&) {}
BOBO_HOST_WEAK void halt() {}
BOBO_HOST_WEAK void radioOffNow() {}
BOBO_HOST_WEAK void logStatus() {}
BOBO_HOST_WEAK void prepare(GfxRenderer&) {}

namespace wifi {
BOBO_HOST_WEAK bool connected() { return host::link.load(); }
BOBO_HOST_WEAK Status status() { return host::link.load() ? kConnected : kDisconnected; }
BOBO_HOST_WEAK Mode mode() { return host::link.load() ? kSta : kOff; }
BOBO_HOST_WEAK bool mode(Mode) { return true; }
BOBO_HOST_WEAK int8_t rssi() { return -55; }
BOBO_HOST_WEAK void beginSelection() {}
BOBO_HOST_WEAK void endSelection() {}
BOBO_HOST_WEAK void disconnectStation() {}
BOBO_HOST_WEAK ConnectResult connect(const char*, const char*) {
  return host::link.load() ? ConnectResult::Connected : ConnectResult::Unavailable;
}
BOBO_HOST_WEAK bool setMode(GfxRenderer&, Mode) { return true; }
}  // namespace wifi

}  // namespace bobo::net
