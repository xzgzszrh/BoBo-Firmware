// test/bobo_net_host: the firmware headers NetworkStartup.cpp includes, as small stand-ins (one file; the
// per-header files next to it only include this one). Counters let the tests see what the service did.
#pragma once

#include <cstdint>
#include <cstring>
#include <optional>
#include <string>

#include "Runtime.h"

#define LOG_ERR(tag, ...) testLog(__VA_ARGS__)
#define LOG_INF(tag, ...) testLog(__VA_ARGS__)
#define LOG_DBG(tag, ...) testLog(__VA_ARGS__)

struct HalDisplay {
  static inline uint32_t inputAt = 0;  // millis() of the last key/touch; 0 = none
  static uint32_t lastInputAt() { return inputAt; }
};

struct CrossPointSettings {
  enum WEREAD_NETWORK_MODE { WEREAD_NETWORK_OFFLINE = 0, WEREAD_NETWORK_ONLINE = 1 };
  enum WIFI_KEEP { WIFI_KEEP_30S = 0, WIFI_KEEP_2MIN, WIFI_KEEP_5MIN, WIFI_KEEP_15MIN, WIFI_KEEP_ALWAYS };
  uint8_t wereadNetworkMode = WEREAD_NETWORK_ONLINE;
  uint8_t wifiKeep = WIFI_KEEP_30S;
};
inline CrossPointSettings testSettings;
#define SETTINGS testSettings

struct WifiCredential {
  std::string ssid, password;
};
struct TestCredentialStore {
  bool saved = true;
  WifiCredential credential{"home-test", "home-secret"};
  int loads = 0;
  void loadFromFile() { ++loads; }
  std::string getLastConnectedSsid() const { return saved ? credential.ssid : std::string(); }
  std::optional<WifiCredential> findCredential(const std::string& ssid) const {
    if (saved && ssid == credential.ssid) return credential;
    return std::nullopt;
  }
  std::optional<WifiCredential> getCredentialAt(size_t) const {
    if (saved) return credential;
    return std::nullopt;
  }
  size_t getCredentialCount() const { return saved ? 1 : 0; }
  bool lastAccessPoint(const std::string&, uint8_t[6], uint8_t&) const { return false; }
  void setLastAccessPoint(const std::string&, const uint8_t[6], uint8_t) {}
};
inline TestCredentialStore testStore;
#define WIFI_STORE testStore

struct FontCacheManager {
  void clearCache() {}
};
struct GfxRenderer {
  FontCacheManager* getFontCacheManager() { return nullptr; }
};
struct RenderLock {};

namespace trustedtime {
inline int syncs = 0;
inline void startSync() { ++syncs; }
}  // namespace trustedtime

namespace mcp {
inline int closes = 0;
inline void closeIdle() { ++closes; }
inline void trimIdle(bool = false) {}
}  // namespace mcp

namespace wifidiag {
struct Knobs {
  int directMs = 5000;
  int dhcpKickMs = 0;
  int sync = 0;
  int keep = 1;
};
inline Knobs knobs() { return {}; }
inline uint32_t associatedForMs() { return 0; }
inline void kickDhcp() {}
inline void markJoin(const char*) {}
inline void applyStation(const char*) {}
}  // namespace wifidiag
