#pragma once

#include <cstddef>
#include <cstdint>

class GfxRenderer;

// Bluetooth headsets through the board's Bluetooth audio module: a separate
// chip on UART2 (AT commands) and the I2S bus (the module clocks it). The
// ESP32-S3's own radio is BLE only and is not involved. The module runs one of
// three modes (vendor README §12.1):
//   1 local codec: the device speaker and mic (voice chat; the boot default)
//   2 transmitter: audio goes to a paired headset (A2DP; SCO for its mic)
//   3 receiver: the device is a Bluetooth speaker for a phone
// This service owns the UART and the mode. Requests from the UI never block:
// a small task runs the AT sequences and parses what the module reports.
namespace bt {

// --- Stable for other modules (the music app shows the output route) ------
// A headset is connected and takes the audio of a playback session.
bool headsetConnected();
// The connected headset's name ("" when none).
const char* headsetName();

// ---------------------------------------------------------------------------
enum class Mode : uint8_t { Unknown = 0, Local = 1, Headset = 2, Speaker = 3 };
enum class Link : uint8_t { Idle, Scanning, Connecting, Connected };

constexpr size_t kAddrLen = 12;  // hex digits, no separators
constexpr size_t kNameLen = 40;
constexpr int kMaxRemembered = 3;
constexpr int kMaxFound = 12;

struct Device {
  char addr[kAddrLen + 1] = {};
  char name[kNameLen + 1] = {};
};

// The board has the module (Metalio boards).
bool supported();

Mode mode();
Link link();
// Bumped on every state change the UI shows (mode, link, scan list, list of
// remembered headsets); screens poll it in loop().
uint32_t revision();
// The address being connected or connected now ("" when idle).
void currentDevice(Device& out);

// Requests, run on the service task. connect() switches to mode 2 first and
// remembers the headset once it connects; disconnect() and exitSpeaker()
// return the module to mode 1.
void connect(const Device& device);
bool connectLast();  // false when no headset is remembered
void disconnect();
void startScan();
void stopScan();
void enterSpeaker();
void exitSpeaker();
void playPause();

bool scanning();
int foundCount();
bool found(int index, Device& out);

int rememberedCount();
bool remembered(int index, Device& out);  // most recent first
void forget(const char* addr);
bool rememberedHas(const char* addr);

// Mode 3: a phone is connected (as far as the module reports it).
bool phoneConnected();
// The name phones list for the device in mode 3 ("" while unknown).
const char* speakerName();

// --- Audio sessions (voice::VoiceAudio) ------------------------------------
// Where a session's audio goes. Local is mode 1; Headset plays to the
// connected headset (mode 2); HeadsetMic also records from it (SCO).
enum class Route : uint8_t { Local, Headset, HeadsetMic };
// Starts what the session's route needs without waiting (the module takes
// ~0.7 s to switch modes; callers overlap it with their own setup).
void prepareSession(bool wantsMic);
// Finishes it, blocking up to a few seconds on the caller's (audio) task, and
// returns the route the session got.
Route startSession(bool wantsMic);
// The session is over: a chat that had to leave the headset brings it back.
void endSession();
// The route a session would get now, and the I2S frame rate on it.
Route sessionRoute(bool wantsMic);
uint32_t sampleRate(Route route);
// Sends one AT command (CR LF appended). Any task.
void sendAt(const char* cmd);

// --- Main loop -------------------------------------------------------------
// Toasts, saving the remembered headsets, the reconnect after boot, repaints
// on connect/disconnect. Returns true while the device should stay awake.
bool service(GfxRenderer& renderer);
// Before deep sleep: hand the module back to mode 1 (drops the headset).
void shutdown();
// The service task runs (it reads the module's UART every 20 ms) (PWR:STAT).
bool serviceRunning();
// CMD:BT:<...> (debug/SerialCommands.cpp).
void serialCommand(const char* arg);

}  // namespace bt
