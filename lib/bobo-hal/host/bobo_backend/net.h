// bobo-hal host backend for <bobo/net.h> (PC unit tests); the two modes are described in net_types.h.
//   bridge  every bobo::net function forwards to the NetworkStartup function of the same meaning. The forwarders
//           are templates whose call is resolved only when a test uses it (the storage backend's rule), so a
//           stand-in NetworkStartup needs only the functions its code under test calls.
//   own     plain declarations; bobo_hal_host.cpp has weak defaults, a test may define its own.
#pragma once

#include <bobo_backend/net_types.h>

#include <utility>

class GfxRenderer;

#if BOBO_NET_HOST_BRIDGE

// The call inside each forwarder is unqualified and depends on the forwarded arguments, so it is looked up when
// the forwarder is instantiated. This namespace sits outside bobo:: and nominates NetworkStartup, so that lookup
// finds the NetworkStartup function and never the bobo::net forwarder of the same name.
namespace bobo_net_host_bridge {
using namespace ::NetworkStartup;
#define BOBO_NET_HOST_BRIDGE_CALL(name, target)            \
  template <class... A>                                     \
  inline decltype(auto) name(A&&... a) {                    \
    return target(std::forward<A>(a)...);                   \
  }
BOBO_NET_HOST_BRIDGE_CALL(call_online, online)
BOBO_NET_HOST_BRIDGE_CALL(call_radioOn, radioOn)
BOBO_NET_HOST_BRIDGE_CALL(call_busy, busy)
BOBO_NET_HOST_BRIDGE_CALL(call_radioGeneration, radioGeneration)
BOBO_NET_HOST_BRIDGE_CALL(call_userConnecting, userConnecting)
BOBO_NET_HOST_BRIDGE_CALL(call_autoReconnectPaused, autoReconnectPaused)
BOBO_NET_HOST_BRIDGE_CALL(call_backgroundAllowed, backgroundAllowed)
BOBO_NET_HOST_BRIDGE_CALL(call_keepJoinedWanted, keepJoinedWanted)
BOBO_NET_HOST_BRIDGE_CALL(call_request, initWifi)
BOBO_NET_HOST_BRIDGE_CALL(call_noteUserRequest, noteUserRequest)
BOBO_NET_HOST_BRIDGE_CALL(call_due, due)
BOBO_NET_HOST_BRIDGE_CALL(call_backgroundHeapOk, backgroundHeapOk)
BOBO_NET_HOST_BRIDGE_CALL(call_tryJob, tryJob)
BOBO_NET_HOST_BRIDGE_CALL(call_endJob, endJob)
BOBO_NET_HOST_BRIDGE_CALL(call_keepWindow, keepWindow)
BOBO_NET_HOST_BRIDGE_CALL(call_exclusive, exclusive)
BOBO_NET_HOST_BRIDGE_CALL(call_readerBusyFor, readerBusyFor)
BOBO_NET_HOST_BRIDGE_CALL(call_readerDone, readerDone)
BOBO_NET_HOST_BRIDGE_CALL(call_readerBusy, readerBusy)
BOBO_NET_HOST_BRIDGE_CALL(call_tick, tick)
BOBO_NET_HOST_BRIDGE_CALL(call_shutdown, shutdown)
BOBO_NET_HOST_BRIDGE_CALL(call_halt, halt)
BOBO_NET_HOST_BRIDGE_CALL(call_radioOffNow, radioOffNow)
BOBO_NET_HOST_BRIDGE_CALL(call_logStatus, logStatus)
BOBO_NET_HOST_BRIDGE_CALL(call_prepare, prepare)
// the picker's calls (<bobo/net_wifi.h>)
BOBO_NET_HOST_BRIDGE_CALL(call_beginSelection, beginSelection)
BOBO_NET_HOST_BRIDGE_CALL(call_endSelection, endSelection)
BOBO_NET_HOST_BRIDGE_CALL(call_disconnectStation, disconnectStation)
BOBO_NET_HOST_BRIDGE_CALL(call_connect, connect)
BOBO_NET_HOST_BRIDGE_CALL(call_setMode, setMode)
#undef BOBO_NET_HOST_BRIDGE_CALL
}  // namespace bobo_net_host_bridge

namespace bobo::net {
#define BOBO_NET_HOST_FORWARD(name)                                         \
  template <class... A>                                                     \
  inline decltype(auto) name(A&&... a) {                                    \
    return ::bobo_net_host_bridge::call_##name(std::forward<A>(a)...);      \
  }
BOBO_NET_HOST_FORWARD(online)
BOBO_NET_HOST_FORWARD(radioOn)
BOBO_NET_HOST_FORWARD(busy)
BOBO_NET_HOST_FORWARD(radioGeneration)
BOBO_NET_HOST_FORWARD(userConnecting)
BOBO_NET_HOST_FORWARD(autoReconnectPaused)
BOBO_NET_HOST_FORWARD(backgroundAllowed)
BOBO_NET_HOST_FORWARD(keepJoinedWanted)
BOBO_NET_HOST_FORWARD(request)
BOBO_NET_HOST_FORWARD(noteUserRequest)
BOBO_NET_HOST_FORWARD(due)
BOBO_NET_HOST_FORWARD(backgroundHeapOk)
BOBO_NET_HOST_FORWARD(tryJob)
BOBO_NET_HOST_FORWARD(endJob)
BOBO_NET_HOST_FORWARD(keepWindow)
BOBO_NET_HOST_FORWARD(exclusive)
BOBO_NET_HOST_FORWARD(readerBusyFor)
BOBO_NET_HOST_FORWARD(readerDone)
BOBO_NET_HOST_FORWARD(readerBusy)
BOBO_NET_HOST_FORWARD(tick)
BOBO_NET_HOST_FORWARD(shutdown)
BOBO_NET_HOST_FORWARD(halt)
BOBO_NET_HOST_FORWARD(radioOffNow)
BOBO_NET_HOST_FORWARD(logStatus)
BOBO_NET_HOST_FORWARD(prepare)
// The 4G module has no stand-in in the host tests: active() reports Wi-Fi from online().
template <class... A>
inline Link active(A&&... a) {
  static_assert(sizeof...(A) == 0, "active() takes no arguments");
  return online(std::forward<A>(a)...) ? Link::Wifi : Link::None;
}
namespace wifi {
BOBO_NET_HOST_FORWARD(beginSelection)
BOBO_NET_HOST_FORWARD(endSelection)
BOBO_NET_HOST_FORWARD(disconnectStation)
BOBO_NET_HOST_FORWARD(connect)
BOBO_NET_HOST_FORWARD(setMode)
}  // namespace wifi
#undef BOBO_NET_HOST_FORWARD
}  // namespace bobo::net

#else

namespace bobo::net {

Link active();
bool online();
bool radioOn();
bool busy();
uint32_t radioGeneration();
bool userConnecting();
bool autoReconnectPaused();
bool backgroundAllowed();
bool keepJoinedWanted();
ConnectResult request();
void noteUserRequest();
bool due(uint32_t lastMs, uint32_t intervalMs);
bool backgroundHeapOk(size_t stack);
bool tryJob(size_t stack);
void endJob();
void keepWindow();
bool exclusive();
void readerBusyFor(uint32_t ms);
void readerDone();
bool readerBusy();
void tick();
void shutdown();
void shutdown(GfxRenderer& renderer);
void halt();
void radioOffNow();
void logStatus();
void prepare(GfxRenderer& renderer);

}  // namespace bobo::net

#endif
