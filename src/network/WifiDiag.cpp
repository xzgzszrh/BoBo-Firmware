#include "WifiDiag.h"

#include <Logging.h>

#include <atomic>
#include <cstdio>
#include <mutex>
#include <bobo/time.h>
#if !defined(SIMULATOR)
#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <WiFi.h>
#include <bobo/mem.h>
#include <esp_netif.h>
#include <esp_wifi.h>

#include "CrossPointSettings.h"
#include "NetworkStartup.h"
#endif

namespace wifidiag {
namespace {
std::mutex knobLock;
#if FREEINK_DEVICE_METALIO_EINK4PLUS
// txCap 60 = 15 dBm, b/g/n only, no modem sleep: upstream crosspoint #4279 for the S31.
Knobs current = {60, 1, -1, -1, -1, -1, 5000, 0, 15000, 1, 1, 1};
#else
Knobs current = {0, 0, -1, -1, -1, -1, 5000, 0, 15000, 1, 1, 1};
#endif
std::mutex applyLock;  // one station configuration at a time (the radio's task, the event task)
std::atomic<uint32_t> joinAt{0};
std::atomic<uint32_t> assocAt{0};  // 0 = not associated
char lastInit[160] = "not started";

uint32_t sinceJoin() {
  const uint32_t t = joinAt.load();
  return t ? bobo::time::millis() - t : 0;
}

#if !defined(SIMULATOR)
void onEvent(arduino_event_id_t id, arduino_event_info_t info) {
  switch (id) {
    case ARDUINO_EVENT_WIFI_STA_START:
      if (knobs().hook) applyStation("start");
      break;
    case ARDUINO_EVENT_WIFI_SCAN_DONE:
      LOG_INF("WDIAG", "+%lums scan_done status=%u found=%u", static_cast<unsigned long>(sinceJoin()),
              static_cast<unsigned>(info.wifi_scan_done.status), static_cast<unsigned>(info.wifi_scan_done.number));
      break;
    case ARDUINO_EVENT_WIFI_STA_CONNECTED: {
      assocAt.store(bobo::time::millis() | 1);
      wifi_ap_record_t ap{};
      const int rssi = esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? ap.rssi : 0;
      uint8_t proto = 0;
      esp_wifi_get_protocol(WIFI_IF_STA, &proto);
      LOG_INF("WDIAG", "+%lums assoc ch=%u rssi=%d aid=%u auth=%u proto=0x%02x phy=%s%s%s%s",
              static_cast<unsigned long>(sinceJoin()), static_cast<unsigned>(info.wifi_sta_connected.channel), rssi,
              static_cast<unsigned>(info.wifi_sta_connected.aid), static_cast<unsigned>(info.wifi_sta_connected.authmode),
              proto, ap.phy_11b ? "b" : "", ap.phy_11g ? "g" : "", ap.phy_11n ? "n" : "", ap.phy_11ax ? "ax" : "");
      break;
    }
    case ARDUINO_EVENT_WIFI_STA_DISCONNECTED: {
      const uint32_t was = assocAt.exchange(0);
      const auto& d = info.wifi_sta_disconnected;
      LOG_INF("WDIAG", "+%lums disc reason=%u (%s) rssi=%d after %lums associated",
              static_cast<unsigned long>(sinceJoin()), static_cast<unsigned>(d.reason),
              WiFi.disconnectReasonName(static_cast<wifi_err_reason_t>(d.reason)), static_cast<int>(d.rssi),
              static_cast<unsigned long>(was ? bobo::time::millis() - was : 0));
      break;
    }
    case ARDUINO_EVENT_WIFI_STA_GOT_IP: {
      const uint32_t a = assocAt.load();
      constexpr uint32_t caps = bobo::mem::Internal | bobo::mem::Byte;
      const auto& ip = info.got_ip.ip_info;
      char text[48];
      snprintf(text, sizeof(text), IPSTR " gw " IPSTR, IP2STR(&ip.ip), IP2STR(&ip.gw));
      LOG_INF("WDIAG", "+%lums got_ip %s (%lums after assoc) internal free=%u largest=%u",
              static_cast<unsigned long>(sinceJoin()), text, static_cast<unsigned long>(a ? bobo::time::millis() - a : 0),
              static_cast<unsigned>(bobo::mem::free_size(caps)),
              static_cast<unsigned>(bobo::mem::largest_free_block(caps)));
      break;
    }
    case ARDUINO_EVENT_WIFI_STA_LOST_IP:
      LOG_INF("WDIAG", "+%lums lost_ip", static_cast<unsigned long>(sinceJoin()));
      break;
    case ARDUINO_EVENT_WIFI_STA_STOP:
      assocAt.store(0);
      break;
    default:
      break;
  }
}
#endif
}  // namespace

Knobs knobs() {
  std::lock_guard<std::mutex> lock(knobLock);
  return current;
}

void setKnobs(const Knobs& k) {
  std::lock_guard<std::mutex> lock(knobLock);
  current = k;
}

std::string describe() {
  const Knobs k = knobs();
  char text[340];
  snprintf(text, sizeof(text),
           "tx=%d proto=%s ps=%d rx=%d ampdu=%d win=%d direct=%d dhcpkick=%d wait=%d hook=%d sync=%d keep=%d "
           "init=[%s]",
           k.txCap, k.proto ? "n" : "ax", k.ps, k.staticRx, k.ampduRx, k.rxBaWin, k.directMs, k.dhcpKickMs,
           k.probeWaitMs, k.hook, k.sync, k.keep, lastInit);
  return text;
}

#if defined(SIMULATOR)
void begin() {}
void applyStation(const char*) {}
void markJoin(const char*) {}
uint32_t associatedForMs() { return 0; }
void kickDhcp() {}
#else
void begin() {
  static bool done = false;
  if (done) return;
  done = true;
#if FREEINK_DEVICE_METALIO_EINK4PLUS
  // Arduino's own STA_START handler applies WiFi.getSleep() (default: modem sleep) on every
  // station start, while the join may already run; no modem sleep on the S31 from the start.
  if (knobs().ps <= 0) WiFi.setSleep(false);
#endif
  for (const auto id : {ARDUINO_EVENT_WIFI_STA_START, ARDUINO_EVENT_WIFI_SCAN_DONE, ARDUINO_EVENT_WIFI_STA_CONNECTED,
                        ARDUINO_EVENT_WIFI_STA_DISCONNECTED, ARDUINO_EVENT_WIFI_STA_GOT_IP,
                        ARDUINO_EVENT_WIFI_STA_LOST_IP, ARDUINO_EVENT_WIFI_STA_STOP})
    WiFi.onEvent(onEvent, id);
#if FREEINK_DEVICE_METALIO_EINK4PLUS
  // The TX cap on an access point too (the file server's own network).
  WiFi.onEvent(
      [](arduino_event_id_t, arduino_event_info_t) {
        const int cap = knobs().txCap;
        if (cap > 0) esp_wifi_set_max_tx_power(static_cast<int8_t>(cap));
      },
      ARDUINO_EVENT_WIFI_AP_START);
#endif
}

void applyStation(const char* from) {
#if FREEINK_DEVICE_METALIO_EINK4PLUS
  std::lock_guard<std::mutex> lock(applyLock);
  wifi_mode_t mode = WIFI_MODE_NULL;
  if (esp_wifi_get_mode(&mode) != ESP_OK || (mode & WIFI_MODE_STA) == 0) return;
  const Knobs k = knobs();
  bool changed = false;
  // 设置 › 网络 › 连接时省电 when the user chose one; 自动 = the knob (S31: none, reason 34).
  const wifi_ps_type_t wantPs = SETTINGS.wifiSave != CrossPointSettings::WIFI_SAVE_AUTO
                                    ? static_cast<wifi_ps_type_t>(NetworkStartup::idlePowerSave())
                                    : (k.ps > 0 ? WIFI_PS_MIN_MODEM : WIFI_PS_NONE);
  wifi_ps_type_t ps = WIFI_PS_NONE;
  if (esp_wifi_get_ps(&ps) == ESP_OK && ps != wantPs) {
    esp_wifi_set_ps(wantPs);
    changed = true;
  }
  uint8_t wantProto = WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N;
#ifdef WIFI_PROTOCOL_11AX
  if (!k.proto) wantProto |= WIFI_PROTOCOL_11AX;
#endif
  uint8_t proto = 0;
  if (esp_wifi_get_protocol(WIFI_IF_STA, &proto) == ESP_OK && proto != wantProto) {
    const esp_err_t err = esp_wifi_set_protocol(WIFI_IF_STA, wantProto);
    if (err != ESP_OK) LOG_ERR("WDIAG", "set_protocol 0x%02x failed: %d", wantProto, err);
    changed = true;
  }
  int8_t power = 0;
  if (k.txCap > 0 && esp_wifi_get_max_tx_power(&power) == ESP_OK && power != k.txCap) {
    const esp_err_t err = esp_wifi_set_max_tx_power(static_cast<int8_t>(k.txCap));
    if (err != ESP_OK) LOG_ERR("WDIAG", "TX cap %d failed: %d", k.txCap, err);
    changed = true;
  }
  if (changed)
    LOG_INF("WDIAG", "+%lums station settings (%s): ps=%d proto=0x%02x tx_cap=%d (was ps=%d proto=0x%02x tx=%d)",
            static_cast<unsigned long>(sinceJoin()), from, static_cast<int>(wantPs), wantProto, k.txCap,
            static_cast<int>(ps), proto, power);
#else
  (void)from;
#endif
}

void markJoin(const char* how) {
  joinAt.store(bobo::time::millis() | 1);
  LOG_INF("WDIAG", "+0ms join %s", how);
}

uint32_t associatedForMs() {
  const uint32_t a = assocAt.load();
  return a ? bobo::time::millis() - a : 0;
}

void kickDhcp() {
  esp_netif_t* netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  if (!netif) return;
  esp_netif_dhcpc_stop(netif);
  const esp_err_t err = esp_netif_dhcpc_start(netif);
  LOG_INF("WDIAG", "+%lums dhcp restarted (%lums associated): %d", static_cast<unsigned long>(sinceJoin()),
          static_cast<unsigned long>(associatedForMs()), static_cast<int>(err));
}
#endif

}  // namespace wifidiag

#if !defined(SIMULATOR) && FREEINK_DEVICE_METALIO_EINK4PLUS
extern "C" esp_err_t __real_esp_wifi_init(const wifi_init_config_t* config);

// Every start of the driver (Arduino's wifiLowLevelInit(), after each WiFi.mode(WIFI_OFF)):
// what it got, and the knobs' buffer overrides. Linked with -Wl,--wrap=esp_wifi_init (s31).
extern "C" esp_err_t __wrap_esp_wifi_init(const wifi_init_config_t* config) {
  if (!config) return __real_esp_wifi_init(config);
  wifi_init_config_t cfg = *config;
  const wifidiag::Knobs k = wifidiag::knobs();
  if (k.staticRx >= 2) cfg.static_rx_buf_num = k.staticRx;
  if (k.ampduRx >= 0) cfg.ampdu_rx_enable = k.ampduRx ? 1 : 0;
  if (k.rxBaWin >= 2) cfg.rx_ba_win = k.rxBaWin;
  constexpr uint32_t caps = bobo::mem::Internal | bobo::mem::Byte;
  const size_t before = bobo::mem::free_size(caps);
  const size_t largest = bobo::mem::largest_free_block(caps);
  const esp_err_t err = __real_esp_wifi_init(&cfg);
  const size_t after = bobo::mem::free_size(caps);
  snprintf(wifidiag::lastInit, sizeof(wifidiag::lastInit),
           "static_rx=%d dynamic_rx=%d tx=%s static_tx=%d dynamic_tx=%d ampdu_rx=%d rx_ba_win=%d ampdu_tx=%d",
           cfg.static_rx_buf_num, cfg.dynamic_rx_buf_num, cfg.tx_buf_type == 0 ? "static" : "dynamic",
           cfg.static_tx_buf_num, cfg.dynamic_tx_buf_num, cfg.ampdu_rx_enable, cfg.rx_ba_win, cfg.ampdu_tx_enable);
  LOG_INF("WDIAG", "esp_wifi_init: %s; internal free %u -> %u (largest before %u), err=%d", wifidiag::lastInit,
          static_cast<unsigned>(before), static_cast<unsigned>(after), static_cast<unsigned>(largest),
          static_cast<int>(err));
  return err;
}
#endif
