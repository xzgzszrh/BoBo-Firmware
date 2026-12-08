// test/bobo_net_host: no 4G module - Wi-Fi carries the network (the 3.97" and every board without the NT26).
#pragma once

#include <NetworkStartup.h>

namespace cellular {
inline bool selected() { return false; }
inline bool running() { return false; }
inline bool online() { return false; }
inline void stop() {}
inline void probeOnce() {}
inline void railOff() {}
inline void logStatus() {}
inline NetworkStartup::ConnectResult request() { return NetworkStartup::ConnectResult::Unavailable; }
}  // namespace cellular
