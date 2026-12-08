// bobo-hal ESP32 backend for <bobo/net.h>: every function is the NetworkStartup call it stands for
// (src/NetworkStartup.cpp: the radio's task, the leases, the linger, the retry backoff, the job slot), always
// inlined, so a converted call site compiles to the call it replaced. Included at the end of <bobo/net.h>.
// The functions are defined here only (the interface documents them; see <bobo/net.h>).
#pragma once

#include <type_traits>

// src/network/Cellular.h's two state reads active() needs, declared here so that <bobo/net.h> adds no header a
// converted file did not include before (that header's other declarations are the 4G module's own).
namespace cellular {
bool selected();
bool online();
}  // namespace cellular

namespace bobo::net {

// Not used by the firmware yet (no call site, so no code): the 4G link when 4G carries the network, else
// Wi-Fi when the station is joined. Neither reads more than a cached state.
BOBO_INLINE Link active() {
  if (::cellular::selected()) return ::cellular::online() ? Link::Cellular : Link::None;
  return ::WiFi.status() == WL_CONNECTED ? Link::Wifi : Link::None;
}
BOBO_INLINE bool online() { return ::NetworkStartup::online(); }
BOBO_INLINE bool radioOn() { return ::NetworkStartup::radioOn(); }
BOBO_INLINE bool busy() { return ::NetworkStartup::busy(); }
BOBO_INLINE uint32_t radioGeneration() { return ::NetworkStartup::radioGeneration(); }
BOBO_INLINE bool userConnecting() { return ::NetworkStartup::userConnecting(); }
BOBO_INLINE bool autoReconnectPaused() { return ::NetworkStartup::autoReconnectPaused(); }
BOBO_INLINE bool backgroundAllowed() { return ::NetworkStartup::backgroundAllowed(); }
BOBO_INLINE bool keepJoinedWanted() { return ::NetworkStartup::keepJoinedWanted(); }

BOBO_INLINE ConnectResult request() { return ::NetworkStartup::initWifi(); }
BOBO_INLINE void noteUserRequest() { ::NetworkStartup::noteUserRequest(); }
BOBO_INLINE bool due(const uint32_t lastMs, const uint32_t intervalMs) {
  return ::NetworkStartup::due(lastMs, intervalMs);
}

BOBO_INLINE bool backgroundHeapOk(const size_t stack) { return ::NetworkStartup::backgroundHeapOk(stack); }
BOBO_INLINE bool tryJob(const size_t stack) { return ::NetworkStartup::tryJob(stack); }
BOBO_INLINE void endJob() { ::NetworkStartup::endJob(); }
BOBO_INLINE void keepWindow() { ::NetworkStartup::keepWindow(); }
BOBO_INLINE bool exclusive() { return ::NetworkStartup::exclusive(); }
BOBO_INLINE void readerBusyFor(const uint32_t ms) { ::NetworkStartup::readerBusyFor(ms); }
BOBO_INLINE void readerDone() { ::NetworkStartup::readerDone(); }
BOBO_INLINE bool readerBusy() { return ::NetworkStartup::readerBusy(); }

BOBO_INLINE void tick() { ::NetworkStartup::tick(); }
BOBO_INLINE void shutdown() { ::NetworkStartup::shutdown(); }
BOBO_INLINE void shutdown(GfxRenderer& renderer) { ::NetworkStartup::shutdown(renderer); }
BOBO_INLINE void halt() { ::NetworkStartup::halt(); }
BOBO_INLINE void radioOffNow() { ::NetworkStartup::radioOffNow(); }
BOBO_INLINE void logStatus() { ::NetworkStartup::logStatus(); }
BOBO_INLINE void prepare(GfxRenderer& renderer) { ::NetworkStartup::prepare(renderer); }

}  // namespace bobo::net

// Compile-time proof that the types are NetworkStartup's own (no code or data is emitted).
static_assert(std::is_same_v<bobo::net::Lease, NetworkStartup::WifiLease>, "Lease is NetworkStartup::WifiLease");
static_assert(std::is_same_v<bobo::net::ConnectResult, NetworkStartup::ConnectResult>, "ConnectResult is NetworkStartup's");
static_assert(!std::is_copy_constructible_v<bobo::net::Lease> && !std::is_copy_constructible_v<bobo::net::Transfer>,
              "leases and transfers are not copyable");
