#pragma once

#include <WiFi.h>

#include <atomic>
#include <cstdint>

class GfxRenderer;

// The radio is up only while something needs it. Every user of the network holds a
// WifiLease: a page while it is in front, a job or a transfer while it runs. When the
// last lease ends the radio lingers (30 s after a user's request, a few seconds after
// background work alone), then shuts down. Background jobs share windows: whatever
// brings the radio up, the jobs that are due soon run in it too (see due()). Every automatic
// radio change runs on the radio's own task (internal RAM, the Wi-Fi core): starting or
// stopping the driver blocks for 100+ ms, which must not stall the main loop, and its NVS
// access aborts on a PSRAM stack. Everyone else only asks and waits; the picker's explicit
// calls stay synchronous.
namespace NetworkStartup {

// Preserve render memory when PSRAM/internal SRAM headroom is healthy; otherwise
// release it before the Wi-Fi driver starts allocating.
void prepare(GfxRenderer& renderer);

// Sets the Wi-Fi mode for the picker; the file server and web setup's scan call WiFi.mode() themselves.
bool setMode(GfxRenderer& renderer, wifi_mode_t mode);

// Asks the radio's task to shut the radio down (once the leases and the picker let go):
// stop SNTP, set WIFI_OFF. Returns at once.
void shutdown(GfxRenderer& renderer);
void shutdown();
// Deep sleep is next (main loop): stops all radio work, so the caller may switch the radio
// off itself.
void halt();
// The radio off now, the station quiesced first (deep sleep; after halt()).
void radioOffNow();

enum class ConnectResult : uint8_t { Connected, Connecting, Started, Backoff, Unavailable, Failed };

// A user's request (a tap, a page that needs the network): resumes a paused search and
// joins the saved network at once (no backoff wait, on the radio's task) without blocking.
// The radio then lingers 30 s.
ConnectResult initWifi();
void noteUserRequest();
// No saved network answered for 10 minutes: background work stops bringing the radio
// up until a user's request.
bool autoReconnectPaused();
// Main loop, cheap: keeps the radio's task running while there is radio work. That task
// completes joins, starts those asked for, rejoins for held leases (15 s, 30 s, 1 min, then
// 5 min apart while no saved network answers) and shuts the idle radio down after its linger.
void tick();
// The picker owns scanning/manual joins until endSelection(). Background joins wait.
void beginSelection();
void endSelection();
void disconnectStation();
// Joins this network now (the picker, synchronous on the main loop). From another task the
// credentials must already be saved as the last network: the radio's task rejoins with them.
ConnectResult connect(const char* ssid, const char* password);

// Online mode: background work may bring the radio up (a network is saved, not paused, not 超省电模式).
bool backgroundAllowed();
// 设置 › 网络 › 连接时省电: the station's power save while joined and idle, as a wifi_ps_type_t value
// (0 none, 1 modem sleep on DTIM, 2 max modem sleep). 自动 = the board's (BOBO_NET_NO_MODEM_SLEEP: none).
// A change applies to a joined station on the radio's task within a pass (not during a transfer).
uint8_t idlePowerSave();
// 设置 › 显示与锁屏 › 超省电模式 (power/PowerSaver.h): no network - leases are held but never joined,
// background work is off, the radio and the 4G link go down. Only the Wi-Fi picker still drives the radio.
bool powerSaverOn();
// 临时允许 (PowerSaverPromptActivity, power/SaverPermit.h): until the device next locks or sleeps, or
// the setting changes, foreground requests and user leases join again; background work and
// 一直连接 stay off.
void allowWhileAwake();
// Main loop: true once per user request 超省电模式 refused (bobo::net::request, a user lease, the
// Wi-Fi picker opening), not within a minute of a 取消 (saverQuestionDismissed).
bool takeSaverQuestion(uint32_t now);
void saverQuestionDismissed(uint32_t now);
// The Wi-Fi picker opened: its join would end with it under 超省电模式, so ask as for a request.
void noteSaverRefusal();
// The setting changed (power/PowerSaver.cpp): a 临时允许 ends.
void saverSettingChanged();
// 设置 › 网络 › Wi-Fi 保持连接 › 一直连接 applies: Wi-Fi carries the network, one is saved, no 超省电模式.
// The main loop then holds a lease while the screen is on (in the reader only with 阅读时保持连接,
// SETTINGS.wifiKeepReading). With that lease held it never gives up on a network that does not answer.
bool keepJoinedWanted();
// A periodic job last done at lastMs (0 = never) is due: overdue, or, while the radio is
// up anyway, past half its interval, so it shares the window instead of opening one.
bool due(uint32_t lastMs, uint32_t intervalMs);
// Internal RAM for background network work (a check-in, a 画报 pull, a sync): its task's
// stack (0 when asked on that task), what bringing the radio up takes while it is off, and
// a reserve for foreground TLS and the driver.
bool backgroundHeapOk(size_t stack);
// One background network job at a time: two workers' stacks and TLS sessions side by side
// exhaust internal RAM. tryJob() takes the slot now (stack: the job's task stack, not yet
// allocated) or is false: another job runs, a voice chat has the radio, or internal RAM is
// short. endJob() when the job is done. keepWindow(): a job waiting behind another keeps
// the radio from idling off meanwhile (the main loop, every pass).
bool tryJob(size_t stack);
void endJob();
void keepWindow();
// Reader-first: opening a book or laying out a chapter needs the internal RAM a background
// TLS job would take, so no job starts for ms from now (extends a running window, never shortens).
void readerBusyFor(uint32_t ms);
// The reader showed its page, or is gone (closed, or the lock is next): jobs may start at once.
void readerDone();
bool readerBusy();
// The slot for a task that already runs: waits up to waitMs, keeping the window open.
class JobSlot {
 public:
  explicit JobSlot(uint32_t waitMs, const std::atomic<bool>* cancelled = nullptr);
  ~JobSlot();
  JobSlot(const JobSlot&) = delete;
  JobSlot& operator=(const JobSlot&) = delete;
  bool held() const { return held_; }

 private:
  bool held_ = false;
};
// A session that must not share the radio with background TLS (the voice chat): no job
// starts meanwhile, a running one finishes first (up to 10 s), nothing is kept alive.
class Exclusive {
 public:
  explicit Exclusive(const std::atomic<bool>* cancelled = nullptr);
  ~Exclusive();
  Exclusive(const Exclusive&) = delete;
  Exclusive& operator=(const Exclusive&) = delete;
};
bool exclusive();
// A join a user asked for is in progress (status captions; background joins stay quiet).
bool userConnecting();
// Changes whenever the radio comes up: connections cached in an earlier session are dead.
uint32_t radioGeneration();
// A radio is up, Wi-Fi or the 4G link (lock-free, no Wi-Fi API call: the CPU guard asks it every idle pass).
bool radioOn();
// The internet is reachable: Wi-Fi joined, or the 4G link up (network/Cellular). No radio API call.
bool online();
// One status line (serial NETWORK_STATUS): leases, idle time, CPU MHz, modem sleep, on-time.
void logStatus();

// A need for the network. Holding keeps the radio from going down; connect() and wait()
// also bring it up. Released by release() or the destructor. user: a feature the user
// started (a chat, an app, the open book's chapters): like a tap it waits out no backoff,
// resumes a paused search and gets the user's linger. Loop-task leases always are.
class WifiLease {
 public:
  explicit WifiLease(bool hold = true, bool user = false);
  ~WifiLease();
  WifiLease(const WifiLease&) = delete;
  WifiLease& operator=(const WifiLease&) = delete;
  void hold();
  void release();
  bool held() const { return held_; }
  // Holds and asks for the saved network; never blocks: the radio's task joins (Started).
  ConnectResult connect();
  // Worker tasks: connect and wait up to timeoutMs. True once connected.
  bool wait(uint32_t timeoutMs, const std::atomic<bool>* cancelled = nullptr);

 private:
  bool held_ = false;
  bool user_ = false;
};

// A transfer in progress: full CPU speed and no modem sleep (every round trip would
// otherwise wait for a beacon). An idle association keeps modem sleep and lets the CPU
// drop to 80 MHz (HalPowerManager asks busy()).
class Transfer {
 public:
  Transfer();
  ~Transfer();
  Transfer(const Transfer&) = delete;
  Transfer& operator=(const Transfer&) = delete;
};
// A join or a transfer is in progress, or one ended less than 2 s ago (a burst of requests
// keeps full CPU speed instead of flapping).
bool busy();

}  // namespace NetworkStartup
