// bobo-hal host backend for <bobo/net_wifi.h> (PC unit tests): the portable part - status, mode, signal -
// declared here with the ESP32 (Arduino) values, defined weakly in bobo_hal_host.cpp (a joined station); a test
// that fakes the radio defines them itself. The picker's service calls (beginSelection/endSelection/
// disconnectStation/connect/setMode) come from <bobo_backend/net.h>: forwarded to the test's NetworkStartup in
// the bridge mode, declared there otherwise. The Arduino-typed calls (ssid(), localIP(), scan results, the access
// point, events) are ESP32-only while they use Arduino types and have no host form; a test that compiles a page using them
// supplies its own.
#pragma once

#include <bobo_backend/net.h>

#include <cstdint>

namespace bobo::net::wifi {

enum Status : uint8_t {
  kIdle = 0,
  kNoSsid = 1,
  kScanCompleted = 2,
  kConnected = 3,
  kConnectFailed = 4,
  kConnectionLost = 5,
  kDisconnected = 6,
  kStopped = 254,
  kNoShield = 255,
};
enum Mode : int { kOff = 0, kSta = 1, kAp = 2, kApSta = 3 };
enum Auth : int { kAuthOpen = 0 };
inline constexpr int kScanRunning = -1;
inline constexpr int kScanFailed = -2;

// The Wi-Fi picker's join timeouts (as ESP32).
inline constexpr unsigned long kJoinTimeoutMs = 15000;
inline constexpr unsigned long kAutoJoinTimeoutMs = 7000;

bool connected();
Status status();
Mode mode();
bool mode(Mode m);
int8_t rssi();

#if !BOBO_NET_HOST_BRIDGE
void beginSelection();
void endSelection();
void disconnectStation();
::bobo::net::ConnectResult connect(const char* ssid, const char* password);
bool setMode(GfxRenderer& renderer, Mode m);
#endif

}  // namespace bobo::net::wifi
