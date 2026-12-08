#pragma once

#include <cstdint>
#include <string>

#include "NetworkStartup.h"

class GfxRenderer;

// The optional 4G module (NT26) of the Metalio E-Ink 4, on UART1 (lib/Cellular). Wi-Fi or 4G
// carries the network (SETTINGS.netTransport); while 4G does, NetworkStartup sends every request
// here and Wi-Fi stays off. The link runs only while 4G is in use: the first request starts it,
// it stays up while the device is awake (the module sleeps between transfers), and it stops for
// a lock or power-off (NetworkStartup::halt), when the user switches away, and around a cut of
// the rail it shares with the Bluetooth audio module (railOff/railOn). A small task polls SIM,
// registration and signal while it runs; status() only reads what it found. Boards without
// the module: never present, nothing runs.
namespace cellular {

// The module answered AT: one probe at the first boot of this firmware build, kept in NVS.
bool present();
// The probe has an answer (present() is not a guess).
bool known();
// Main loop (NetworkStartup::tick): the first call reads the stored answer, and the probe runs
// when this build has none. Cheap afterwards.
void probeOnce();
// The user picked 4G while the answer is unknown: probe again.
void probe();

// 4G carries the network now: picked, online mode, and the module not known to be missing.
bool selected();

enum class State : uint8_t { Off, Starting, Registering, Online, NoSim, NoService, NoModule, Failed };
struct Status {
  State state = State::Off;
  uint8_t bars = 0;  // 0-4, while online
  bool probing = false;
};
Status status();

// Brings the link up; returns at once (status() follows). False when it cannot start.
bool start();
// AT+CFUN=0, then tasks, DMA, UART and netif down: its internal RAM is free again.
void stop();
// A link is up or coming up (lock-free; the CPU guard asks it).
bool running();
// Registered with an address: sockets work.
bool online();

// The SIM card the link uses (SETTINGS.cellSimSlot: 自动, 外置卡, 内置卡). Auto takes the card in
// the tray when it answers, else the built-in one, and skips a tray it found empty for the rest of
// this boot (until retry()).
enum class Sim : uint8_t { Unknown, Tray, BuiltIn };
// The slot the running link (or the last one) uses.
Sim activeSim();
// The SIM setting changed, or the user asked again (设置 › 4G 状态): the tray counts again, and a
// running link restarts with the setting.
void retry();

// A request while selected(): the link's state, starting it when it is off.
NetworkStartup::ConnectResult request();

// MAIN_PWR is about to go down (Bluetooth power cycle, sleep): the link stops (AT+CFUN=0 first)
// and nothing starts until railOn(), which brings it back if it was up.
void railOff();
void railOn();

// The 4G glyph: four signal bars, then "4G". kGlyphW x kGlyphH px at scale 1, top-left at (x, y).
constexpr int kGlyphW = 24;
constexpr int kGlyphH = 13;
void drawGlyph(const GfxRenderer& renderer, int x, int y, int scale, bool black);

// One status line (serial NETWORK_STATUS, after NetworkStartup's).
void logStatus();

// Serial CELL:AT:<command> (debugging): one AT command through the running link, and the reply
// on one line ("ERR ..." when there is no link).
std::string debugAt(const char* command);

}  // namespace cellular
