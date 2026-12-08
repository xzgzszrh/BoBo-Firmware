#pragma once

#include <cstdint>
#include <string>

// The station's radio settings and its event timeline (4.7" Plus, ESP32-S31).
// A per-platform module: this header is the contract NetworkStartup uses (knobs(),
// associatedForMs(), kickDhcp(), applyStation(), markJoin()); WifiDiag.cpp is the ESP32 implementation, another
// platform links its own (SiFli: bobo-sifli app/net, directMs 8 s - RT-WLAN scans before it joins).
//
// applyStation() puts the Plus's settings on a started station: no modem sleep, 802.11b/g/n
// only and a 15 dBm TX cap (upstream crosspoint #4279). NetworkStartup calls it after
// WiFi.mode(WIFI_STA) and BEFORE WiFi.begin(); the STA_START hook (other paths: the file
// server, AP mode) calls it too. It only changes what differs, under one lock, so no setting
// lands on a station that is already joining (esp_wifi_set_protocol() during a join stopped
// it: every direct join failed, status 6, nothing associated).
//
// The timeline: "[WDIAG] +<ms since the join started> <event> ..." for the station's start,
// scan end, association, disconnect (802.11 reason code, RSSI) and address, plus what
// esp_wifi_init() got (buffers, internal RAM).
//
// Knobs (RAM only, serial WIFI_KNOB:...) override settings for measurements; defaults are
// the shipped behaviour.
namespace wifidiag {

struct Knobs {
  int txCap;         // esp_wifi_set_max_tx_power() units (0.25 dBm); 0 = the driver's default
  int proto;         // 1 = 802.11b/g/n only, 0 = everything the chip has
  int ps;            // -1 = adaptive once joined, 0 = no modem sleep, 1 = minimum modem sleep
  int staticRx;      // esp_wifi_init() static RX buffers; -1 = as configured (Arduino: 4)
  int ampduRx;       // -1 = as configured, 0/1
  int rxBaWin;       // -1 = as configured
  int directMs;      // a direct join that has not associated by then scans instead
  int dhcpKickMs;    // associated without an address this long: restart DHCP once; 0 = never
  int probeWaitMs;   // NET_PROBE's wait for the network
  int hook;          // 1 = the STA_START hook applies the settings too
  int sync;          // 1 = NetworkStartup applies them right before WiFi.begin()
  int keep;          // 1 = a failed direct join scans on the same station (0: the driver restarts)
};

Knobs knobs();
void setKnobs(const Knobs& k);
std::string describe();

// Once, before the first WiFi.mode(): the STA_START hook and the event timeline.
void begin();
// The settings above on the started station (any task; no-op off the Plus).
void applyStation(const char* from);
// A join starts now: the timeline's zero.
void markJoin(const char* how);
// Milliseconds since the station associated (0 = not associated now).
uint32_t associatedForMs();
// Restarts the station's DHCP client (a fresh DISCOVER now instead of lwIP's next retry).
void kickDhcp();

}  // namespace wifidiag
