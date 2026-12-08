// bobo-hal: the Wi-Fi station and access point.
// For the pages that show or drive Wi-Fi itself: status lines (joined? which
// network, signal, address), the network picker (scan, join, forget), the file-transfer page (its own access
// point), web setup's scan. Everything else asks the network service, <bobo/net.h> (leases, online(), ...):
// only NetworkStartup and the picker join networks (test/planner_network checks "one Wi-Fi entry").
//
// Types and constants (from the backend, <bobo_backend/net_wifi.h>), untranslated:
//   Status      kIdle, kNoSsid, kScanCompleted, kConnected, kConnectFailed, kConnectionLost, kDisconnected,
//               kStopped, kNoShield                                   (ESP32: wl_status_t, WL_*)
//   Mode        kOff, kSta, kAp, kApSta - bit flags: (mode() & kSta) != 0  (ESP32: wifi_mode_t, WIFI_MODE_*)
//   Auth        kAuthOpen (a scanned network without a password)      (ESP32: wifi_auth_mode_t)
//   Event, EventInfo, kEventStaStart, kEventStaConnected, kEventStaDisconnected, kEventStaGotIp
//               (ESP32: arduino_event_id_t / arduino_event_info_t, ARDUINO_EVENT_WIFI_STA_*)
//   kScanRunning, kScanFailed (scanComplete() results); kJoinTimeoutMs, kAutoJoinTimeoutMs (picker's join timeouts)
//
// Functions (namespace bobo::net::wifi; ESP32: the Arduino WiFi call named in brackets, perfect-forwarded and
// always inlined, so a converted call is the call it was; values and return types are Arduino's)
//   station     connected() [status() == WL_CONNECTED]; status(); mode() [getMode]; ssid(); rssi(); psk();
//               bssid(uint8_t out[6]) [BSSID]; channel(); localIP(); gatewayIP(); macAddress(); hostByName(host, ip)
//               disconnect(radioOff = false, eraseAp = false, timeoutMs = 100); setAutoReconnect(on);
//               autoReconnect() [getAutoReconnect]; setSleep(on); sleepEnabled() [getSleep];
//               begin(ssid, password[, channel]) - the raw join; firmware joins only through NetworkStartup and the
//               picker's connect() below
//   driver mode mode(Mode) [mode(m)]: the raw switch the file server and web setup use for their own session
//   scan        scan(async = false) [scanNetworks]; scanComplete(); scanDelete(); scanStop() [esp_wifi_scan_stop];
//               ssid(i), rssi(i), encryptionType(i) of result i
//   access point startAp(ssid, password, channel, hidden, maxClients) [softAP]; stopAp(radioOff) [softAPdisconnect];
//               apIP() [softAPIP]; apClients() [softAPgetStationNum]
//   events      events().onEvent(handler) -> id [WiFi.onEvent: events() is an object, so a handler converted to
//               the backend's callback type lives until the end of the caller's statement]; removeEvent(id);
//               disconnectReasonName(reason)
//   the picker  (the network service's own Wi-Fi calls; ESP32: NetworkStartup) beginSelection(); endSelection();
//               connect(ssid, password) -> ConnectResult; disconnectStation(); setMode(renderer, Mode)
// Strings (ssid(), psk(), macAddress()) are Arduino String and addresses Arduino IPAddress on ESP32 for now
// (de-Arduino); a SiFli backend returns types with the same members the call sites use (c_str(), length(),
// toString(), operator[]).
//
// SiFli mapping (the platform's src/services/net/wlan_service.h over RT-Thread WLAN, wlan0 = STA "w0",
// wlan1 = AP "w1" at 192.168.169.1/24, no NAT; components/wlan for radio power):
//   | bobo::net::wifi        | SiFli                                                                          |
//   |------------------------|--------------------------------------------------------------------------------|
//   | status()/connected()   | rt_wlan_is_connected() + rt_wlan_is_ready() (address); kConnected = both       |
//   | ssid()/rssi()/bssid()  | rt_wlan_get_info(&info): ssid, rssi (rt_wlan_get_rssi), bssid, channel          |
//   | localIP()/gatewayIP()  | netdev_get_by_name("w0"): ip_addr / gw                                         |
//   | scan()/scanComplete()  | wlan_service_scan(); snapshot busy/operation/error and its network list         |
//   | scanStop()             | wlan_service_cancel_scan()                                                     |
//   | begin()/connect()      | wlan_service_connect_ssid(ssid, password) (async; the result arrives in        |
//   |                        | wlan_service_snapshot())                                                       |
//   | disconnect()           | rt_wlan_disconnect(); radioOff: wlan_service_suspend() (PA9 low)                |
//   | mode(Mode)             | rt_wlan_set_mode("wlan0", STATION) / ("wlan1", AP); kOff: suspend              |
//   | startAp()/stopAp()     | wlan_service_hotspot_start_security() / hotspot_stop(); SSID <= 31 B,           |
//   |                        | password 8..31 B or open (RT_WLAN_*_MAX_LENGTH = 32)                            |
//   | apClients()            | wlan_service_hotspot_clients()                                                 |
//   | setSleep(on)           | wlan_service_set_powersave(on ? 1 : 0) (1 = clock gating)                      |
//   | events().onEvent()     | rt_wlan_register_event_handler(RT_WLAN_EVT_STA_CONNECTED / _DISCONNECTED /      |
//   |                        | READY ...) - deliver on a worker, never in the WLAN thread                     |
//   | macAddress()           | rt_wlan_get_mac()                                                              |
// Saved credentials stay BoBo's (WifiCredentialStore on the card), not the platform's /flash/config/wlan.cfg;
// factory reset clears the RT-Thread WLAN saved config as ESP32 clears nvs.net80211.
#pragma once

#include <bobo/hal.h>
#include <bobo/net.h>

#include <bobo_backend/net_wifi.h>
