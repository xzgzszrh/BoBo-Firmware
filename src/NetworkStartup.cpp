#include "NetworkStartup.h"

#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <Logging.h>
#include <TrustedTime.h>
#include <WiFi.h>

#include <cstring>
#include <mutex>
#include <string>

#if !defined(SIMULATOR)
#include <bobo/mem.h>
#include <esp_mac.h>
#include <esp_sntp.h>
#include <esp_wifi.h>
#if !defined(SIMULATOR)
#include <bobo/os.h>
#include <lwip/tcpip.h>
#endif
#include <sdkconfig.h>
#endif

#include "CrossPointSettings.h"
#include "SdCardFontSystem.h"
#include "WifiCredentialStore.h"
#include "activities/RenderLock.h"
#include "mcp/McpHttp.h"
#include "network/Cellular.h"
#include "network/WifiDiag.h"
#include "power/SaverPermit.h"
#include <bobo/time.h>
namespace {
// 超省电模式 and the user's 临时允许 (power/SaverPermit.h): every foreground check reads saverBlocks();
// backgroundAllowed() and keepJoinedWanted() stay off while the setting is on, allowed or not.
saver::Permit saverPermit;
bool saverBlocks() { return saverPermit.refuses(SETTINGS.powerSaver != 0); }
std::mutex wifiControl;
// One driver user at a time: the radio's task for each pass and the picker's explicit calls,
// both taking radioOps before wifiControl. The radio's task lets go of wifiControl while a
// driver call blocks, so requests and status reads never wait on the driver.
std::mutex radioOps;
std::unique_lock<std::mutex>* workLock = nullptr;  // the radio's task's wifiControl while it drives
std::atomic<bool> radioIsOn{false};  // lock-free: per-pass checks make no Wi-Fi API call
enum class StationState : uint8_t { Idle, Connecting, Connected, Backoff };
std::atomic<StationState> stationState{StationState::Idle};
uint32_t stateSince = 0;
constexpr uint32_t CONNECT_TIMEOUT_MS = 15000;
// A direct join starts on the remembered channel and takes any node of the network there
// (no full scan, about a second); not associated within wifidiag's directMs (5 s), or
// refused, the join scans all channels instead, on the same station (the driver stays).
// An associated station waiting for its address is no failed direct join.
// After the last lease: a user may want the network again soon, background work alone not.
// A user's linger is 设置 › 网络 › Wi-Fi 保持连接 (userLingerMs()); LINGER_MS is its shortest.
constexpr uint32_t LINGER_MS = 30000;
constexpr uint32_t QUIET_LINGER_MS = 5000;
uint32_t userLingerMs() {
  switch (SETTINGS.wifiKeep) {
    case CrossPointSettings::WIFI_KEEP_2MIN:
      return 2 * 60 * 1000;
    case CrossPointSettings::WIFI_KEEP_5MIN:
      return 5 * 60 * 1000;
    case CrossPointSettings::WIFI_KEEP_15MIN:
      return 15 * 60 * 1000;
    default:  // 30 秒, and 一直连接 once its lease is let go (the reader, 4G)
      return LINGER_MS;
  }
}
// While the user is at the device (input within the last 2 min), a user's session keeps the
// radio up to 2 min after its last need whatever the setting: the next page that needs the
// network (a second store or weather open) finds the link up instead of joining again.
constexpr uint32_t ACTIVE_LINGER_MS = 2 * 60 * 1000;
uint32_t sessionLingerMs() {
  const uint32_t setting = userLingerMs();
  if (setting >= ACTIVE_LINGER_MS) return setting;
  const uint32_t input = HalDisplay::lastInputAt();
  return input && bobo::time::millis() - input < ACTIVE_LINGER_MS ? ACTIVE_LINGER_MS : setting;
}
// Retries while no saved network answers: at once (a missed join usually works the second
// time), then 15 s, 30 s, 1 min, then every 5 min; 15 s apart in a user's session.
constexpr uint32_t RETRY_MS[] = {0, 15000, 30000, 60000, 300000};
// A user's session retries 15 s apart only this long without reaching a network, then on the
// background ladder above (一直连接 holds its session for good: away from home it was 15 s forever).
constexpr uint32_t USER_RETRY_WINDOW_MS = 2 * 60 * 1000;
// A link that dropped while a user's session lingers (no lease left) is rejoined this many times:
// the linger is the user's (设置 › 网络 › Wi-Fi 保持连接) - before, the radio just stayed off.
constexpr uint8_t LOST_LINK_REJOINS = 3;
// The radio's task: starting or stopping the driver blocks for 100+ ms (esp_wifi_start's
// calibration, Arduino's 100 ms disconnect wait and up to 1 s for the station to start),
// so every automatic radio change runs there: never on the main loop, never on a PSRAM
// stack (the driver reads NVS). Internal RAM, the Wi-Fi core; it is created when there is
// radio work and ends once the radio is settled (connected, or off with nothing due).
constexpr uint32_t NET_TASK_STACK = 6 * 1024;
constexpr uint32_t NET_TASK_POLL_MS = 100;
// Full CPU speed stays this long after a transfer, so a burst of requests does not flap it.
constexpr uint32_t BUSY_HOLD_MS = 2000;
// An exclusive session waits this long for a running background job to finish.
constexpr uint32_t EXCLUSIVE_WAIT_MS = 10000;
uint8_t failures = 0;
unsigned wifiUsers = 0;
bool selecting = false;
bool shutdownPending = false;
// A join was asked for since the radio came up: held leases keep the link.
bool wanted = false;
// A user's request is part of this radio session: the long linger, visible captions.
bool userSession = false;
bool directJoin = false;  // the attempt in progress targets the remembered access point
bool dhcpKicked = false;  // this attempt's DHCP was restarted once (wifidiag dhcpKickMs)
bool scanNext = false;    // the direct join failed: the next attempt scans
bool joinNow = false;     // a user asked for the network: the next join waits out no backoff
bool rejoin = false;      // connect() with new credentials from another task: restart the station
bool halted = false;      // deep sleep is next: no more radio work (halt())
bool psAwake = false;     // modem sleep is off for a transfer (the radio's task sets it)
bool lostLink = false;    // the joined link dropped in this session (cleared once joined, at shutdown)
uint8_t appliedSave = 0xFF;  // the 连接时省电 value the station runs with (0xFF: none yet)
uint32_t spawnRetryAt = 0;   // the radio's task could not start: millis() before which kickLocked() does not retry
uint32_t spawnFailures = 0;  // starts of the radio's task that failed in a row
#if !defined(SIMULATOR)
bobo::os::TaskHandle netTask = nullptr;  // the radio's task while it runs
#endif
uint32_t lastNeedMs = 0;  // a lease ended or a join was asked for; the linger counts from here
uint32_t radioOnAt = 0;   // 0 = off
uint32_t radioTotalMs = 0;
std::atomic<uint32_t> generation{0};
// An access point just reached, remembered outside the lock (an SD write).
bool hintPending = false;
std::string hintSsid;
uint8_t hintBssid[6] = {};
uint8_t hintChannel = 0;
// Automatic joins stop after this long without reaching a saved network; a user's request
// (picker, settings, a page or action that needs the network) restarts them.
constexpr uint32_t AUTO_GIVE_UP_MS = 10 * 60 * 1000;
uint32_t unreachableSince = 0;  // millis() of the first failed attempt in a row; 0 = none
bool autoPaused = false;

std::atomic<int> transfers{0};
std::atomic<uint32_t> transferEndMs{0};
// One background network job at a time (tryJob()), none while a session needs the radio
// alone (Exclusive: the voice chat).
std::atomic<bool> jobBusy{false};
std::atomic<int> exclusives{0};
std::atomic<uint32_t> readerBusyUntil{0};  // reader-first: no background job starts before this (millis)

const char* taskName() {
#if defined(SIMULATOR)
  return "main";
#else
  const char* name = bobo::os::current_task_name();
  return name ? name : "?";
#endif
}

// The main loop: its requests are a user's (a page, a tap, a serial command). It only asks,
// like every other task; the radio's task does the work (the picker excepted).
bool onUiTask() {
#if defined(SIMULATOR)
  return true;
#else
  return bobo::os::is_ui_task();
#endif
}

void noteUnreachableLocked() {
  if (!unreachableSince) unreachableSince = bobo::time::millis() | 1;
}

void clearAutoPauseLocked() {
  unreachableSince = 0;
  autoPaused = false;
}

// A user's request: resumes a paused search, the next join starts at once (no backoff
// wait), and the session gets the user's linger and captions.
void userRequestLocked() {
  clearAutoPauseLocked();
  userSession = true;
  joinNow = true;
  lastNeedMs = bobo::time::millis();
  spawnRetryAt = lastNeedMs;  // a person asked: try to start the radio's task now, not after the backoff
}

// The wait before the next attempt after `failures` in a row: the first at once.
uint32_t retryDelayLocked() {
  const unsigned i = failures ? failures - 1U : 0U;
  if (userSession && (!unreachableSince || bobo::time::millis() - unreachableSince < USER_RETRY_WINDOW_MS))
    return i ? RETRY_MS[1] : 0;
  return RETRY_MS[i < 4 ? i : 4];
}

// 设置 › 网络 › 连接时省电 changed while joined: applied on the next idle pass. Not while the file server
// runs the station (its own session: no modem sleep, Arduino's auto-reconnect on), nor during a transfer.
bool saveChangePendingLocked() {
  return SETTINGS.wifiSave != appliedSave && transfers.load() == 0 && !WiFi.getAutoReconnect();
}

#if FREEINK_DEVICE_METALIO_EINK4PLUS && !defined(SIMULATOR)
// Join with the S31's ACK workaround. Only try DTIM once a kept station has
// had an IP for five quiet seconds. An unexpected drop retires the trial for
// this boot; explicit settings and the file server retain their own policy.
bool idleDtim = false, dtimBlocked = false;
uint32_t joinedAt = 0;

bool wantIdleDtim() {
  if (dtimBlocked || !radioOnAt || stationState != StationState::Connected || selecting ||
      SETTINGS.wifiKeep != CrossPointSettings::WIFI_KEEP_ALWAYS || SETTINGS.wifiSave != CrossPointSettings::WIFI_SAVE_AUTO ||
      transfers.load() || WiFi.getAutoReconnect()) return false;
  const uint32_t now = bobo::time::millis();
  return now - joinedAt >= 5000 && now - transferEndMs.load() >= BUSY_HOLD_MS && wifidiag::knobs().ps < 0;
}

void updateIdleDtim() {
  const bool want = wantIdleDtim();
  if (want == idleDtim) return;
  idleDtim = false;
  if (!radioIsOn.load() || (WiFi.getMode() & WIFI_STA) == 0) return;
  const auto mode = want ? WIFI_PS_MIN_MODEM : transfers.load() ? WIFI_PS_NONE : WiFi.getSleep();
  const auto err = esp_wifi_set_ps(mode);
  if (err == ESP_OK) idleDtim = want;
  else dtimBlocked = true;
  LOG_INF("NET", "idle DTIM %s (result %d)", idleDtim ? "on" : "off", static_cast<int>(err));
}
#endif

// Modem sleep off while a transfer runs (Transfer only counts; the radio's task applies it); the
// user's 连接时省电 (NetworkStartup::idlePowerSave()) while the station is joined and idle.
void applyPsLocked() {
#if !defined(SIMULATOR)
  if (!radioIsOn.load() || (WiFi.getMode() & WIFI_STA) == 0) {
    psAwake = false;
    return;
  }
  const bool awake = transfers.load() > 0;
  if (!awake && saveChangePendingLocked()) {
    appliedSave = SETTINGS.wifiSave;
    WiFi.setSleep(static_cast<wifi_ps_type_t>(NetworkStartup::idlePowerSave()));  // applied to the station now
    psAwake = false;
    LOG_INF("NET", "Wi-Fi power save %d (setting %u)", static_cast<int>(WiFi.getSleep()),
            static_cast<unsigned>(appliedSave));
    return;
  }
  if (awake == psAwake) return;
  // Idle: WiFi.getSleep() - the 连接时省电 mode set before the join (beginLocked, shutdownLocked), or the
  // file server's none for its own session. 自动 on the S31 and SiFli is none (BOBO_NET_NO_MODEM_SLEEP:
  // upstream crosspoint #4279, the AP dropped the S31 for missing ACKs, 802.11 reason 34, and TCP stalled
  // after each join; SiFli's AIC module is polled over SDIO).
  esp_wifi_set_ps(awake ? WIFI_PS_NONE : WiFi.getSleep());
  psAwake = awake;
#endif
}

constexpr size_t MIN_FREE_PSRAM = 256 * 1024;
constexpr size_t MIN_FREE_INTERNAL = 64 * 1024;
constexpr size_t MIN_LARGEST_INTERNAL_BLOCK = 32 * 1024;
// Background network work (a check-in, a 画报 pull, a sync): bringing the radio up takes
// about 35 KB of internal RAM (driver buffers, lwIP) plus the radio's task, and after the
// job's stack this much stays for foreground TLS (it spills to PSRAM below 48 KB) and the
// driver's buffers.
constexpr size_t RADIO_INTERNAL = 42 * 1024;
constexpr size_t JOB_RESERVE = 28 * 1024;
constexpr size_t JOB_BLOCK = 4 * 1024;  // beyond the stack: the HTTP client's buffers, TLS objects

struct MemorySnapshot {
  size_t freePsram;
  size_t freeInternal;
  size_t largestInternalBlock;
};

constexpr bool shouldReleaseRenderMemory(const MemorySnapshot& memory) {
  return memory.freePsram < MIN_FREE_PSRAM || memory.freeInternal < MIN_FREE_INTERNAL ||
         memory.largestInternalBlock < MIN_LARGEST_INTERNAL_BLOCK;
}

static_assert(shouldReleaseRenderMemory({0, MIN_FREE_INTERNAL, MIN_LARGEST_INTERNAL_BLOCK}));
static_assert(shouldReleaseRenderMemory({MIN_FREE_PSRAM - 1, MIN_FREE_INTERNAL, MIN_LARGEST_INTERNAL_BLOCK}));
static_assert(shouldReleaseRenderMemory({MIN_FREE_PSRAM, MIN_FREE_INTERNAL - 1, MIN_LARGEST_INTERNAL_BLOCK}));
static_assert(shouldReleaseRenderMemory({MIN_FREE_PSRAM, MIN_FREE_INTERNAL, MIN_LARGEST_INTERNAL_BLOCK - 1}));
static_assert(!shouldReleaseRenderMemory({MIN_FREE_PSRAM, MIN_FREE_INTERNAL, MIN_LARGEST_INTERNAL_BLOCK}));

MemorySnapshot readMemorySnapshot() {
#if defined(SIMULATOR)
  return {MIN_FREE_PSRAM, MIN_FREE_INTERNAL, MIN_LARGEST_INTERNAL_BLOCK};
#elif defined(BOARD_HAS_PSRAM) && defined(CONFIG_SPIRAM_USE_MALLOC) && CONFIG_SPIRAM_USE_MALLOC
  constexpr uint32_t INTERNAL_CAPS = bobo::mem::Internal | bobo::mem::Byte;
  return {bobo::mem::free_size(bobo::mem::Psram), bobo::mem::free_size(INTERNAL_CAPS),
          bobo::mem::largest_free_block(INTERNAL_CAPS)};
#else
  return {};
#endif
}

bool hasAp() { return (WiFi.getMode() & WIFI_AP) != 0; }

// A driver call that may block: on the radio's task wifiControl is let go meanwhile
// (radioOps still keeps one driver user); the picker's calls keep it.
template <typename F>
auto blocking(F&& call) -> decltype(call()) {
#if !defined(SIMULATOR)
  if (workLock && bobo::os::current_task() == netTask) {
    struct Relock {
      std::unique_lock<std::mutex>* lock;
      ~Relock() { lock->lock(); }
    } relock{workLock};
    workLock->unlock();
    return call();
  }
#endif
  return call();
}

void radioUpLocked(const char* how) {
  lastNeedMs = bobo::time::millis();
  ++generation;           // connections kept from before are dead
  if (radioOnAt) return;  // the station restarted within this session (a new join)
  radioOnAt = bobo::time::millis() | 1;
  radioIsOn.store(true);
  LOG_INF("NET", "Radio on (%s, %s)", how, taskName());
}

void radioDownLocked(const char* why) {
#if FREEINK_DEVICE_METALIO_EINK4PLUS && !defined(SIMULATOR)
  idleDtim = false;
#endif
  if (!radioOnAt) return;
  const uint32_t on = bobo::time::millis() - radioOnAt;
  radioTotalMs += on;
  radioOnAt = 0;
  radioIsOn.store(false);
  LOG_INF("NET", "Radio off (%s) after %lu s; %lu s on since boot", why, static_cast<unsigned long>(on / 1000),
          static_cast<unsigned long>(radioTotalMs / 1000));
}

// Frames the station received are freed on tcpip_thread (core 0) through the STA netif's free
// hook. Destroying that netif (WiFi.mode(WIFI_OFF), on this core) clears the hook first and, with
// CONFIG_LWIP_TCPIP_CORE_LOCKING, does not queue behind those frames: one still queued then called
// address 0 (the r3c panic on the file transfer page). tcpip_callback() goes through the same
// mailbox, so once it has run every frame queued before it has been handled and freed.
void drainTcpip() {
#if !defined(SIMULATOR)
  static bobo::os::SemaphoreHandle done = bobo::os::sem_create_binary();  // never deleted: a late give is harmless
  if (!done) return;
  bobo::os::sem_take(done, bobo::os::kNoWait);  // drop a give left by an earlier timeout
  if (tcpip_callback([](void* s) { bobo::os::sem_give(static_cast<bobo::os::SemaphoreHandle>(s)); }, done) != ERR_OK) return;
  if (!bobo::os::sem_take(done, bobo::os::ms(2000))) LOG_ERR("NET", "tcpip drain timed out");
#endif
}

// Leaves the AP (no more frames), waits until Arduino sees it, then drains what already arrived.
// Never on tcpip_thread (NetworkStartup runs on loopTask and its own task).
void quiesceStation() {
  constexpr unsigned long kLeaveWaitMs = 1500;  // Arduino's default 100 ms was too short once (r3c)
  if (WiFi.status() != WL_STOPPED && !WiFi.disconnect(false, false, kLeaveWaitMs))
    LOG_ERR("NET", "STA leave slow: status=%d", static_cast<int>(WiFi.status()));
  drainTcpip();
}

// Leaves the access point (or stops a join) but keeps the driver and the station: the next
// attempt starts without the driver's restart (esp_wifi_init, calibration).
void leaveStationLocked() {
  WiFi.setAutoReconnect(false);
  if ((WiFi.getMode() & WIFI_STA) != 0) blocking([] { quiesceStation(); });
  stationState = StationState::Idle;
}

bool stopStationLocked() {
  WiFi.setAutoReconnect(false);
  if ((WiFi.getMode() & WIFI_STA) != 0) {
    blocking([] { quiesceStation(); });
    // Never configure a replacement while the previous STA may still be active.
    if (!blocking([] { return WiFi.mode(hasAp() ? WIFI_AP : WIFI_OFF); })) return false;
  }
  stationState = StationState::Idle;
  return true;
}

// The joined link dropped while a user's session lingers with no lease left: it is rejoined (a few
// times, on the user's backoff) instead of the radio going quiet before the linger the user chose.
bool lingerRejoinLocked() { return lostLink && userSession && failures <= LOST_LINK_REJOINS; }

// An attempt failed or the link dropped: wait 15 s, 30 s, 1 min, then 5 min before the next.
void failLocked() {
  stationState = StationState::Backoff;
  stateSince = bobo::time::millis();
  if (failures < 255) ++failures;
  noteUnreachableLocked();
}

void shutdownLocked(const char* why) {
  // A join still running when the radio goes down did not reach a network in time: it
  // counts toward the 10-minute pause like a failed attempt.
  if (stationState == StationState::Connecting) noteUnreachableLocked();
  shutdownPending = false;
  wanted = false;
  userSession = false;
  directJoin = scanNext = joinNow = rejoin = false;
  if (!cellular::selected()) blocking([] { cellular::stop(); });  // 4G stays up while it carries the network
  stationState = StationState::Idle;
  WiFi.setAutoReconnect(false);
  if (WiFi.getMode() == WIFI_MODE_NULL) {
    radioDownLocked(why);
    return;
  }
  blocking([] { mcp::closeIdle(); });
#if !defined(SIMULATOR)
  if (esp_sntp_enabled()) esp_sntp_stop();
#endif
  if ((WiFi.getMode() & WIFI_STA) != 0) blocking([] { quiesceStation(); });
  if (!blocking([] { return WiFi.mode(WIFI_OFF); })) {
    LOG_ERR("NET", "WiFi shutdown failed: status=%d", static_cast<int>(WiFi.status()));
    return;
  }
  // The next session starts with 连接时省电 (the file server turns it off for its own): Arduino's own
  // STA_START handler applies WiFi.getSleep(), so the next join starts in it (自动: modem sleep, none on the
  // S31 and SiFli - network/WifiDiag, <bobo/hal.h> BOBO_NET_NO_MODEM_SLEEP).
  WiFi.setSleep(static_cast<wifi_ps_type_t>(NetworkStartup::idlePowerSave()));
  appliedSave = SETTINGS.wifiSave;
  lostLink = false;
  radioDownLocked(why);
}

void rememberApLocked() {
#if !defined(SIMULATOR)
  wifi_ap_record_t ap{};
  if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK || !ap.primary) return;
  hintSsid = reinterpret_cast<const char*>(ap.ssid);
  memcpy(hintBssid, ap.bssid, sizeof(hintBssid));
  hintChannel = ap.primary;
  hintPending = true;
#endif
}

void observeLocked() {
  // Mode changes are synchronous, but the Arduino status event can lag them.
  if ((WiFi.getMode() & WIFI_STA) == 0) {
    if (stationState != StationState::Backoff) stationState = StationState::Idle;
    return;
  }
  const auto status = WiFi.status();
  if (status == WL_CONNECTED) {
    if (stationState != StationState::Connected) {
      LOG_INF("NET", "STA connected in %lu ms (%s join, channel %d, %d dBm)",
              static_cast<unsigned long>(bobo::time::millis() - stateSince), directJoin ? "direct" : "scan",
              static_cast<int>(WiFi.channel()), static_cast<int>(WiFi.RSSI()));
#if FREEINK_DEVICE_METALIO_EINK4PLUS && !defined(SIMULATOR)
      joinedAt = bobo::time::millis();
#endif
      rememberApLocked();
      // Every join resyncs the clock (it was only the picker's first join and 立即同步时钟).
      trustedtime::startSync();
    }
    clearAutoPauseLocked();
    failures = 0;
    lostLink = false;
    directJoin = scanNext = false;
    stationState = StationState::Connected;
    return;
  }
  // Left alone: an AP session, the picker's own joins (it times them out itself), and a
  // station someone else reconnects (the file server sets Arduino's autoReconnect).
  if (hasAp() || selecting || WiFi.getAutoReconnect()) return;
  if (stationState == StationState::Connected) {
#if FREEINK_DEVICE_METALIO_EINK4PLUS && !defined(SIMULATOR)
    if (idleDtim) {
      dtimBlocked = true;
      idleDtim = false;
      LOG_INF("NET", "kept link lost under DTIM; rejoin without auto modem sleep");
    }
#endif
    // The radio rests until the rejoin: a station without an access point cannot modem-sleep.
    stopStationLocked();
    failLocked();
    // A user's lingering session rejoins it too (driveLocked), not only held leases.
    lostLink = true;
    LOG_INF("NET", "STA disconnected: status=%d (leases=%u, session=%u)", static_cast<int>(status), wifiUsers,
            userSession ? 1U : 0U);
  } else if (stationState == StationState::Connecting) {
    const uint32_t waited = bobo::time::millis() - stateSince;
    const auto knobs = wifidiag::knobs();
    const uint32_t associatedMs = wifidiag::associatedForMs();
    if (directJoin && ((waited >= static_cast<uint32_t>(knobs.directMs) && !associatedMs) ||
                       status == WL_NO_SSID_AVAIL || status == WL_CONNECT_FAILED)) {
      // Nothing of the network answered on the remembered channel: scan on the same station.
      if (knobs.keep)
        leaveStationLocked();
      else
        stopStationLocked();
      directJoin = false;
      scanNext = true;
      LOG_INF("NET", "Direct join failed after %lu ms (status=%d): scanning", static_cast<unsigned long>(waited),
              static_cast<int>(status));
    } else if (knobs.dhcpKickMs > 0 && !dhcpKicked && associatedMs >= static_cast<uint32_t>(knobs.dhcpKickMs)) {
      dhcpKicked = true;
      blocking([] { wifidiag::kickDhcp(); });
    } else if (waited >= CONNECT_TIMEOUT_MS) {
      // Arduino may retry the first disconnect internally, even with auto-reconnect
      // disabled. Stop STA before any subsequent configuration is permitted.
      stopStationLocked();
      failLocked();
      LOG_ERR("NET", "STA attempt expired: status=%d", static_cast<int>(status));
    }
  }
}

NetworkStartup::ConnectResult beginLocked(const char* ssid, const char* password) {
  using Result = NetworkStartup::ConnectResult;
  if (!ssid || !ssid[0]) return Result::Unavailable;
  joinNow = false;  // the join a user asked for starts now
  WiFi.persistent(false);
  WiFi.setAutoReconnect(false);  // This controller, not two competing retry loops, owns retry.
#if !defined(SIMULATOR)
  uint8_t mac[6] = {};
  char hostname[32];
  if (esp_read_mac(mac, ESP_MAC_WIFI_STA) == ESP_OK) {
    snprintf(hostname, sizeof(hostname), "BoBo-Reader-%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3], mac[4],
             mac[5]);
    WiFi.setHostname(hostname);
  }
#endif
  // 连接时省电 for this session: Arduino's STA_START applies WiFi.getSleep(); a station already up takes it now.
  WiFi.setSleep(static_cast<wifi_ps_type_t>(NetworkStartup::idlePowerSave()));
  appliedSave = SETTINGS.wifiSave;
  psAwake = false;
#if FREEINK_DEVICE_METALIO_EINK4PLUS && !defined(SIMULATOR)
  idleDtim = false;
  joinedAt = bobo::time::millis();
#endif
  const bool wasOff = WiFi.getMode() == WIFI_MODE_NULL;
  if (!blocking([] { return WiFi.mode(WIFI_STA); })) {
    failLocked();
    LOG_ERR("NET", "STA mode failed: status=%d", static_cast<int>(WiFi.status()));
    return Result::Failed;
  }
  if (wasOff) radioUpLocked("join");
  // The Plus's station settings before the join starts (network/WifiDiag.h).
  if (wifidiag::knobs().sync) blocking([] { wifidiag::applyStation("join"); });
  uint8_t bssid[6] = {};
  uint8_t channel = 0;
  directJoin = !scanNext && !selecting && WIFI_STORE.lastAccessPoint(ssid, bssid, channel);
  scanNext = false;
  dhcpKicked = false;
  WiFi.setScanMethod(directJoin ? WIFI_FAST_SCAN : WIFI_ALL_CHANNEL_SCAN);
  WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
  wifidiag::markJoin(directJoin ? "direct" : (selecting ? "picker scan" : "scan"));
  const char* pass = password ? password : "";
  const wl_status_t result =
      blocking([&] { return directJoin ? WiFi.begin(ssid, pass, channel) : WiFi.begin(ssid, pass); });
  stateSince = bobo::time::millis();
  if (result == WL_CONNECT_FAILED || result == WL_NO_SSID_AVAIL) {
    stopStationLocked();
    failLocked();
    LOG_ERR("NET", "STA begin rejected: status=%d", static_cast<int>(result));
    return Result::Failed;
  }
  stationState = result == WL_CONNECTED ? StationState::Connected : StationState::Connecting;
  LOG_INF("NET", "STA join started (%s)", directJoin ? "direct" : "scan");
  return result == WL_CONNECTED ? Result::Connected : Result::Started;
}

// Joins the saved network unless a join runs; the radio's task only. now: a user's request,
// which waits out no backoff and meets no paused search.
NetworkStartup::ConnectResult savedLocked(const bool now) {
  using Result = NetworkStartup::ConnectResult;
  observeLocked();
  if ((WiFi.getMode() & WIFI_STA) != 0 && WiFi.status() == WL_CONNECTED) return Result::Connected;
  if (selecting || hasAp() || WiFi.scanComplete() == WIFI_SCAN_RUNNING) return Result::Unavailable;
  if (stationState == StationState::Connecting) return Result::Connecting;
  if (!now) {
    // Retries: the first at once; then 15 s apart in a user's session, else 15 s, 30 s, 1 min, 5 min.
    if (stationState == StationState::Backoff && bobo::time::millis() - stateSince < retryDelayLocked()) return Result::Backoff;
    // 一直连接 with its lease held (the screen on) never gives up: away from home it keeps trying on the
    // background ladder (every 5 min at most) and is back on its own once the network is - before, it paused
    // for good after 10 minutes until something asked again (a router restart looked like a lost Wi-Fi).
    const bool keepTrying = SETTINGS.wifiKeep == CrossPointSettings::WIFI_KEEP_ALWAYS && wifiUsers > 0;
    if (!keepTrying && unreachableSince &&
        static_cast<int32_t>(bobo::time::millis() - unreachableSince) >= static_cast<int32_t>(AUTO_GIVE_UP_MS)) {
      autoPaused = true;
      LOG_INF("NET", "No saved network reachable for %lu min: background Wi-Fi paused until Wi-Fi is used",
              static_cast<unsigned long>(AUTO_GIVE_UP_MS / 60000));
      return Result::Unavailable;
    }
  }
  blocking([] { WIFI_STORE.loadFromFile(); });  // an SD read
  if (selecting || hasAp()) return Result::Unavailable;  // the picker opened meanwhile
  auto cred = WIFI_STORE.findCredential(WIFI_STORE.getLastConnectedSsid());
  if (!cred) cred = WIFI_STORE.getCredentialAt(0);
  if (!cred) {
    // No saved network (forgotten): nothing to join until the picker saves one. Without this
    // the radio's task read the card every 100 ms for the whole linger.
    joinNow = scanNext = false;
    return Result::Unavailable;
  }
  if (stationState == StationState::Backoff && !stopStationLocked()) return Result::Failed;
  return beginLocked(cred->ssid.c_str(), cred->password.c_str());
}

// What a request finds, from any task; the radio's task does the radio work.
NetworkStartup::ConnectResult requestedLocked() {
  using Result = NetworkStartup::ConnectResult;
  if (saverBlocks()) return Result::Unavailable;  // 超省电模式: no network until turned off or 临时允许
  if (cellular::selected()) return cellular::request();  // 4G carries the network: Wi-Fi stays off
  if (WiFi.status() == WL_CONNECTED) return Result::Connected;  // Arduino's cached state, no API call
  if (selecting || autoPaused || WIFI_STORE.getCredentialCount() == 0) return Result::Unavailable;
  if (stationState == StationState::Connecting) return Result::Connecting;
  if (stationState == StationState::Backoff && !joinNow) return Result::Backoff;
  return Result::Started;  // on the radio's task's next pass
}

// The radio work, on the radio's task only: completes joins, starts those asked for (a
// user's at once, a scan right after a failed direct join, rejoins for held leases on the
// backoff) and shuts the radio down when the last need ended (at once after shutdown(),
// else after the linger).
void driveLocked() {
  if (rejoin) {
    rejoin = false;
    if (!selecting && !hasAp() && stopStationLocked()) savedLocked(true);
  }
  // 4G no longer carries the network (switched to Wi-Fi, or offline): its link goes down now.
  // shutdownLocked() would stop it too, but switching the transport calls initWifi() right
  // after shutdown(), which cancels that pending shutdown (r3test: 4G stayed up ~31 s).
  if (cellular::running() && !cellular::selected()) blocking([] { cellular::stop(); });
  observeLocked();
  const bool on = WiFi.getMode() != WIFI_MODE_NULL;
  if (on && !radioOnAt) radioUpLocked("external");  // someone called WiFi.mode() itself
  // Off without shutdownLocked(): a failed join stopped the station (it rests until the
  // next attempt), or someone called WiFi.mode() itself.
  if (!on) radioDownLocked(wanted ? "no network" : "external");
  if (selecting || hasAp()) return;
  // 超省电模式: no radio whatever holds a lease (the picker and the file server's own session excepted).
  if (saverBlocks() && !WiFi.getAutoReconnect()) {
    if (cellular::running()) blocking([] { cellular::stop(); });  // 4G too, also when it carries the network
    if (on || wanted || userSession || shutdownPending) shutdownLocked("power saver");
    return;
  }
  // In 4G mode the leases are 4G's: Wi-Fi (on for a scan, or before the switch) goes down regardless.
  if ((!wifiUsers || cellular::selected()) && (shutdownPending || bobo::time::millis() - lastNeedMs >= (userSession ? sessionLingerMs() : QUIET_LINGER_MS))) {
    if (on || wanted || userSession || shutdownPending) shutdownLocked(shutdownPending ? "off" : "idle");
  } else if (wanted && (on || wifiUsers || scanNext || joinNow || lingerRejoinLocked()) && !autoPaused &&
             !WiFi.getAutoReconnect() && stationState != StationState::Connected &&
             stationState != StationState::Connecting) {
    savedLocked(joinNow);
  }
}

// The radio's task is needed: a transition is due or under way, or bookkeeping waits. Asked
// on every main-loop pass (no Wi-Fi API call); a connected, settled radio needs no task.
bool needsTaskLocked() {
#if FREEINK_DEVICE_METALIO_EINK4PLUS && !defined(SIMULATOR)
  if (wantIdleDtim() != idleDtim) return true;
#endif
  if (cellular::running() && !cellular::selected()) return true;  // a 4G link to take down
  if (rejoin || hintPending || (shutdownPending && !wifiUsers)) return true;
  // 超省电模式: a radio, a session or a 4G link to take down (the picker drives the radio itself).
  if (saverBlocks() && !selecting && !WiFi.getAutoReconnect() &&
      (radioOnAt || wanted || userSession || cellular::running()))
    return true;
  if (radioOnAt && (transfers.load() > 0) != psAwake) return true;  // modem sleep to switch
  if (radioOnAt && stationState == StationState::Connected && saveChangePendingLocked()) return true;  // 连接时省电
  if (stationState == StationState::Connecting) return true;         // a join to watch
  if (selecting) return false;                                        // the picker drives the radio
  if (!wifiUsers && bobo::time::millis() - lastNeedMs >= (userSession ? sessionLingerMs() : QUIET_LINGER_MS))
    return radioOnAt || wanted || userSession;  // shut down, end the session
  if (radioOnAt && stationState == StationState::Connected) return WiFi.status() != WL_CONNECTED;
  // Not connected: a join or a retry for a need, once its backoff is over.
  if (!wanted || autoPaused || !(radioOnAt || wifiUsers || scanNext || joinNow || lingerRejoinLocked())) return false;
  return stationState != StationState::Backoff || bobo::time::millis() - stateSince >= retryDelayLocked();
}

#if !defined(SIMULATOR)
void netTaskMain(void*) {
  for (;;) {
    bool remember = false, idle = false;
    std::string ssid;
    uint8_t bssid[6];
    uint8_t channel = 0;
    {
      std::lock_guard<std::mutex> ops(radioOps);
      std::unique_lock<std::mutex> lock(wifiControl);
      if (!halted) {
        workLock = &lock;
        driveLocked();
        workLock = nullptr;
        applyPsLocked();
#if FREEINK_DEVICE_METALIO_EINK4PLUS
        updateIdleDtim();
#endif
        if (hintPending) {
          hintPending = false;
          remember = true;
          ssid = hintSsid;
          memcpy(bssid, hintBssid, sizeof(bssid));
          channel = hintChannel;
        }
      }
      // No radio work left: the task ends; the next request or tick() starts it again.
      if (!remember && (halted || !needsTaskLocked())) {
        netTask = nullptr;
        idle = true;
      }
    }
    if (idle) bobo::os::task_exit();
    if (remember) WIFI_STORE.setLastAccessPoint(ssid, bssid, channel);
    mcp::trimIdle();  // the kept-alive connection, once too old to reuse or internal RAM runs short
    bobo::os::notify_take(true, bobo::os::ms(NET_TASK_POLL_MS));
  }
}
#endif

// Wakes the radio's task, or starts it. A task that cannot start (its stack is internal RAM: on SiFli 24 KB free in
// pieces of at most 5.8 KB was seen with a book open) is retried 2, 4, 8 s later, then every 30 s - before, tick()
// asked again on every main-loop pass (every 10 ms while the reader built ahead) and logged each failure. A user's
// request (userRequestLocked) tries again at once.
void kickLocked() {
#if defined(SIMULATOR)
  driveLocked();
#else
  if (halted) return;
  if (netTask) {
    bobo::os::notify_give(netTask);
    return;
  }
  const uint32_t now = bobo::time::millis();
  if (spawnFailures && static_cast<int32_t>(now - spawnRetryAt) < 0) return;  // backing off
  if (!bobo::os::spawn({"net", NET_TASK_STACK, 1, bobo::os::Core::Background}, netTaskMain, nullptr, &netTask)) {
    netTask = nullptr;
    ++spawnFailures;
    const uint32_t backoff = spawnFailures < 4 ? 1000u << spawnFailures : 30000u;
    spawnRetryAt = now + backoff;
    if (spawnFailures <= 3 || spawnFailures % 20 == 0)
      LOG_ERR("NET", "radio task: out of memory (%lu in a row, next try in %lu s)",
              static_cast<unsigned long>(spawnFailures), static_cast<unsigned long>(backoff / 1000));
  } else if (spawnFailures) {
    LOG_INF("NET", "radio task started after %lu failed tries", static_cast<unsigned long>(spawnFailures));
    spawnFailures = 0;
  }
#endif
}

// The radio is off and all that is left is ending the session (its linger is over, or 超省电模式): done here on the
// caller, without starting the radio's task for it. Before, a task that could not start left wanted / userSession set
// for good, so needsTaskLocked() stayed true and the main loop retried the start on every pass.
#if !defined(SIMULATOR)
void settleOffLocked() {
  if (radioOnAt || wifiUsers || selecting || rejoin || hintPending || stationState == StationState::Connecting) return;
  if (!(wanted || userSession || shutdownPending)) return;
  if (!saverBlocks() && !shutdownPending &&
      bobo::time::millis() - lastNeedMs < (userSession ? sessionLingerMs() : QUIET_LINGER_MS))
    return;
  if (cellular::running() || WiFi.getMode() != WIFI_MODE_NULL) return;  // driver work: the task's
  shutdownPending = false;
  wanted = false;
  userSession = false;
  lostLink = false;
  directJoin = scanNext = joinNow = false;
  stationState = StationState::Idle;
}
#endif

}  // namespace

namespace NetworkStartup {

void prepare(GfxRenderer& renderer) {
  const MemorySnapshot before = readMemorySnapshot();
  if (!shouldReleaseRenderMemory(before)) return;

  {
    RenderLock lock;
    if (auto* fontCache = renderer.getFontCacheManager()) fontCache->clearCache();
  }
}

bool setMode(GfxRenderer& renderer, const wifi_mode_t mode) {
  prepare(renderer);
  std::lock_guard<std::mutex> ops(radioOps);  // the picker drives the radio itself
  std::lock_guard<std::mutex> lock(wifiControl);
  if (mode == WIFI_OFF) {
    if (wifiUsers || selecting)
      shutdownPending = true;
    else
      shutdownLocked("off");
    return !wifiUsers && !selecting;
  }
  shutdownPending = false;
  lastNeedMs = bobo::time::millis();
  if (WiFi.getMode() == mode) return true;
  const bool wasOff = WiFi.getMode() == WIFI_MODE_NULL;
  if (!stopStationLocked()) return false;
  const bool ok = WiFi.mode(mode);
  if (!ok)
    LOG_ERR("NET", "WiFi mode rejected: mode=%d", static_cast<int>(mode));
  else if (wasOff)
    radioUpLocked("mode");
  return ok;
}

void shutdown(GfxRenderer&) { shutdown(); }

void shutdown() {
  std::lock_guard<std::mutex> lock(wifiControl);
  shutdownPending = true;  // the radio's task, once the leases and the picker let go
  kickLocked();
}

void halt() {
  saverPermit.expire();  // 临时允许 lasts one wake
  std::lock_guard<std::mutex> ops(radioOps);  // waits out the radio's task's current pass
  std::lock_guard<std::mutex> lock(wifiControl);
  halted = true;
  cellular::railOff();  // AT+CFUN=0 before sleep cuts MAIN_PWR (or the restart); no 4G start from here on
}

void radioOffNow() {
  // Deep sleep's teardown, after halt(): leave the AP and drain the IP stack before the netif goes.
  saverPermit.expire();  // also the lock that keeps the stack: 临时允许 lasts one wake
  if (WiFi.getMode() == WIFI_MODE_NULL) return;
  if ((WiFi.getMode() & WIFI_STA) != 0) quiesceStation();
  WiFi.mode(WIFI_OFF);
}

void noteUserRequest() {
  std::lock_guard<std::mutex> lock(wifiControl);
  userRequestLocked();
}

bool autoReconnectPaused() {
  std::lock_guard<std::mutex> lock(wifiControl);
  return autoPaused;
}

ConnectResult initWifi() {
  if (saverBlocks()) {
    saverPermit.refused(true);  // 超省电模式: a user's request, asked about (PowerSaverPromptActivity)
    return ConnectResult::Unavailable;
  }
  if (cellular::selected()) return cellular::request();  // a user's request in 4G mode
  std::lock_guard<std::mutex> lock(wifiControl);
  userRequestLocked();
  shutdownPending = false;
  wanted = true;
  kickLocked();
  return requestedLocked();
}

void tick() {
  cellular::probeOnce();  // the 4G module's stored answer (first pass), or its probe
  {
    std::lock_guard<std::mutex> lock(wifiControl);
    // 超省电模式 just turned off, or 临时允许: the leases held meanwhile were never joined (connect() refused them):
    // join for them now, as a user's request (pages that need the network are in front, the keep lease is the main
    // loop's).
    static bool saverWas = false;
    const bool saverNow = saverBlocks();
    if (saverWas && !saverNow && wifiUsers) {
      if (cellular::selected()) {
        cellular::request();
      } else if (WIFI_STORE.getCredentialCount() > 0) {
        userRequestLocked();
        wanted = true;
        shutdownPending = false;
        kickLocked();
      }
    }
    saverWas = saverNow;
    static bool reconnectsOwned = false;
    if (!reconnectsOwned) {
      // Arduino retries a lost station itself unless told not to (its default is on); this
      // module owns retries, and the file server turns it back on for its own session.
      WiFi.setAutoReconnect(false);
      reconnectsOwned = true;
    }
    // Cheap: the radio's task runs only while a transition or bookkeeping needs it; a
    // connected, settled radio (a voice chat, the 微信读书 pages) keeps no task (6 KB of RAM).
#if defined(SIMULATOR)
    driveLocked();
#else
    if (!netTask && !halted) settleOffLocked();  // bookkeeping with the radio off needs no task
    if (!netTask && !halted && needsTaskLocked()) kickLocked();
#endif
  }
  // The kept-alive connection, once too old to reuse or internal RAM runs short.
  static uint32_t lastTrim = 0;
  if (bobo::time::millis() - lastTrim >= 1000) {
    lastTrim = bobo::time::millis();
    mcp::trimIdle();
  }
}

void beginSelection() {
  std::lock_guard<std::mutex> ops(radioOps);  // the radio's task stands down after its current pass
  std::lock_guard<std::mutex> lock(wifiControl);
  selecting = true;
  clearAutoPauseLocked();
  shutdownPending = false;
  userSession = true;
}

void endSelection() {
  std::lock_guard<std::mutex> lock(wifiControl);
  selecting = false;
  lastNeedMs = bobo::time::millis();
  kickLocked();  // the radio's task picks up: a pending shutdown, a join for a lease
}

void disconnectStation() {
  std::lock_guard<std::mutex> ops(radioOps);  // the picker drives the radio itself
  std::lock_guard<std::mutex> lock(wifiControl);
  stopStationLocked();
}

ConnectResult connect(const char* ssid, const char* password) {
  // The picker's join drives the radio itself (one driver user at a time); another task's
  // request is carried out by the radio's task.
  std::unique_lock<std::mutex> ops(radioOps, std::defer_lock);
  if (onUiTask()) ops.lock();
  std::lock_guard<std::mutex> lock(wifiControl);
  if (hasAp()) return ConnectResult::Unavailable;
  if (cellular::selected()) return cellular::request();  // 4G mode: the credentials wait for Wi-Fi
  userRequestLocked();
  shutdownPending = false;
  wanted = true;
  // Already joined to this network (a background lease joined it while the page opened): keep the
  // association instead of tearing a live station down and up again.
  if (ssid && WiFi.status() == WL_CONNECTED && WiFi.SSID() == ssid && WiFi.psk() == (password ? password : "")) {
    stationState = StationState::Connected;
    return ConnectResult::Connected;
  }
  if (!ops.owns_lock()) {
    // Another task (web setup) saved these credentials as the last network first: the
    // radio's task stops the old station and joins it.
    rejoin = true;
    kickLocked();
    return ConnectResult::Started;
  }
  // Explicit selection, including changed credentials, stops the old attempt
  // before configuring STA again.
  if (!stopStationLocked()) return ConnectResult::Failed;
  return beginLocked(ssid, password);
}

// wifi_ps_type_t's values (ESP-IDF, and SiFli's shim/m6/WiFi.h in the same order): the simulator has none.
constexpr uint8_t kPsNone = 0, kPsMinModem = 1, kPsMaxModem = 2;
#if !defined(SIMULATOR)
static_assert(kPsNone == WIFI_PS_NONE && kPsMinModem == WIFI_PS_MIN_MODEM && kPsMaxModem == WIFI_PS_MAX_MODEM);
#endif

uint8_t idlePowerSave() {
  switch (SETTINGS.wifiSave) {
    case CrossPointSettings::WIFI_SAVE_OFF:
      return kPsNone;
    case CrossPointSettings::WIFI_SAVE_DTIM:
      return kPsMinModem;
    case CrossPointSettings::WIFI_SAVE_MAX:
      return kPsMaxModem;
    default:  // 自动: the board's
#if BOBO_NET_NO_MODEM_SLEEP
      return kPsNone;
#else
      return kPsMinModem;
#endif
  }
}

bool powerSaverOn() { return SETTINGS.powerSaver != 0; }

void allowWhileAwake() { saverPermit.allow(); }

bool takeSaverQuestion(const uint32_t now) { return SETTINGS.powerSaver && saverPermit.takeQuestion(now); }

void saverQuestionDismissed(const uint32_t now) { saverPermit.dismissed(now); }

void noteSaverRefusal() {
  if (saverBlocks()) saverPermit.refused(true);
}

void saverSettingChanged() { saverPermit.expire(); }

bool backgroundAllowed() {
  if (SETTINGS.powerSaver) return false;  // 超省电模式: no background network at all
  if (SETTINGS.wereadNetworkMode != CrossPointSettings::WEREAD_NETWORK_ONLINE) return false;
  {
    std::lock_guard<std::mutex> lock(wifiControl);
    if (autoPaused && !cellular::selected()) return false;
  }
  return cellular::selected() || WIFI_STORE.getCredentialCount() > 0;
}

bool keepJoinedWanted() {
  return SETTINGS.wifiKeep == CrossPointSettings::WIFI_KEEP_ALWAYS && !SETTINGS.powerSaver && !cellular::selected() &&
         WIFI_STORE.getCredentialCount() > 0;
}

bool due(const uint32_t lastMs, const uint32_t intervalMs) {
  if (!lastMs) return true;
  const uint32_t age = bobo::time::millis() - lastMs;
  return age >= intervalMs || (age >= intervalMs / 2 && online());
}

bool userConnecting() {
  std::lock_guard<std::mutex> lock(wifiControl);
  return userSession && stationState == StationState::Connecting;
}

uint32_t radioGeneration() { return generation.load(); }

bool radioOn() { return radioIsOn.load() || cellular::running(); }
bool online() { return WiFi.status() == WL_CONNECTED || cellular::online(); }

void readerBusyFor(const uint32_t ms) {
  const uint32_t until = bobo::time::millis() + ms;
  if (static_cast<int32_t>(until - readerBusyUntil.load()) > 0) readerBusyUntil.store(until);
}

void readerDone() { readerBusyUntil.store(bobo::time::millis()); }

bool readerBusy() { return static_cast<int32_t>(readerBusyUntil.load() - bobo::time::millis()) > 0; }

bool tryJob(const size_t stack) {
  if (exclusives.load() > 0 || readerBusy() || !backgroundHeapOk(stack)) return false;
  bool expected = false;
  return jobBusy.compare_exchange_strong(expected, true);
}

void endJob() { jobBusy.store(false); }

void keepWindow() {
  if (!jobBusy.load()) return;  // only behind another job, which ends
  std::lock_guard<std::mutex> lock(wifiControl);
  if (radioOnAt) lastNeedMs = bobo::time::millis();
}

JobSlot::JobSlot(const uint32_t waitMs, const std::atomic<bool>* cancelled) {
  const uint32_t began = bobo::time::millis();
  while (!(held_ = tryJob(0))) {
    if ((cancelled && cancelled->load()) || bobo::time::millis() - began >= waitMs) return;
    keepWindow();
    bobo::time::delay(100);
  }
}

JobSlot::~JobSlot() {
  if (held_) endJob();
}

Exclusive::Exclusive(const std::atomic<bool>* cancelled) {
  exclusives.fetch_add(1);  // no background job starts from here on
  // One already running finishes first: its TLS session must not overlap this one.
  const uint32_t began = bobo::time::millis();
  while (jobBusy.load() && bobo::time::millis() - began < EXCLUSIVE_WAIT_MS && !(cancelled && cancelled->load())) bobo::time::delay(50);
}

Exclusive::~Exclusive() { exclusives.fetch_sub(1); }

bool exclusive() { return exclusives.load() > 0; }

bool backgroundHeapOk(const size_t stack) {
#if defined(SIMULATOR)
  (void)stack;
  return true;
#else
  if (exclusives.load() > 0) return false;  // a voice chat has the radio (and the RAM) to itself
  constexpr uint32_t caps = bobo::mem::Internal | bobo::mem::Byte;
  const size_t radio = radioIsOn.load() ? 0 : RADIO_INTERNAL;
  return bobo::mem::largest_free_block(caps) >= stack + JOB_BLOCK &&
         bobo::mem::free_size(caps) >= stack + JOB_RESERVE + radio;
#endif
}

void logStatus() {
  std::lock_guard<std::mutex> lock(wifiControl);
  int ps = -1;
#if !defined(SIMULATOR)
  wifi_ps_type_t current = WIFI_PS_NONE;
  if (WiFi.getMode() != WIFI_MODE_NULL && esp_wifi_get_ps(&current) == ESP_OK) ps = current;
#endif
#if defined(SIMULATOR)
  const unsigned taskRunning = 0;
#else
  const unsigned taskRunning = netTask ? 1U : 0U;
#endif
  LOG_INF("NET",
          "mode=%u radio=%u connected=%u leases=%u idle=%lus user=%u paused=%u transfers=%d ps=%d cpu=%luMHz "
          "on=%lus job=%u alone=%d task=%u",
          SETTINGS.wereadNetworkMode, static_cast<unsigned>(WiFi.getMode()), WiFi.status() == WL_CONNECTED ? 1U : 0U,
          wifiUsers, static_cast<unsigned long>((bobo::time::millis() - lastNeedMs) / 1000), userSession ? 1U : 0U,
          autoPaused ? 1U : 0U, transfers.load(), ps,
          static_cast<unsigned long>(getCpuFrequencyMhz()),
          static_cast<unsigned long>((radioTotalMs + (radioOnAt ? bobo::time::millis() - radioOnAt : 0)) / 1000),
          jobBusy.load() ? 1U : 0U, exclusives.load(), taskRunning);
  cellular::logStatus();
}

WifiLease::WifiLease(const bool hold, const bool user) : user_(user) {
  if (hold) this->hold();
}

WifiLease::~WifiLease() { release(); }

void WifiLease::hold() {
  if (held_) return;
  std::lock_guard<std::mutex> lock(wifiControl);
  ++wifiUsers;
  held_ = true;
}

void WifiLease::release() {
  if (!held_) return;
  std::lock_guard<std::mutex> lock(wifiControl);
  held_ = false;
  lastNeedMs = bobo::time::millis();
  if (--wifiUsers == 0 && shutdownPending) kickLocked();  // a shutdown waited for the leases
}

ConnectResult WifiLease::connect() {
  hold();
  if (saverBlocks()) {
    // 超省电模式: held, never joined; a user's lease asks (PowerSaverPromptActivity), background work does not.
    saverPermit.refused(user_ || onUiTask());
    return ConnectResult::Unavailable;
  }
  if (cellular::selected()) return cellular::request();  // 4G carries the network: no Wi-Fi join
  std::lock_guard<std::mutex> lock(wifiControl);
  if (user_ || onUiTask()) {
    userRequestLocked();
  } else if (autoPaused) {
    // Background jobs never restart a paused search; they wait for a user's request.
    return ConnectResult::Unavailable;
  }
  wanted = true;
  shutdownPending = false;  // a new need cancels a pending shutdown
  lastNeedMs = bobo::time::millis();
  kickLocked();  // the radio's task joins: no task asking ever blocks on the driver
  return requestedLocked();
}

bool WifiLease::wait(const uint32_t timeoutMs, const std::atomic<bool>* cancelled) {
  const uint32_t began = bobo::time::millis();
  ConnectResult result = connect();
  while (result != ConnectResult::Connected) {
    if (result == ConnectResult::Unavailable || (cancelled && cancelled->load()) || bobo::time::millis() - began >= timeoutMs)
      return false;
    bobo::time::delay(100);
    std::lock_guard<std::mutex> lock(wifiControl);
    result = requestedLocked();
  }
  return true;
}

// Only counts (any task, PSRAM stacks included): the radio's task switches modem sleep, and
// full CPU speed follows on the main loop's next pass, where HalPowerManager asks busy().
Transfer::Transfer() {
  if (transfers.fetch_add(1) != 0) return;
  std::lock_guard<std::mutex> lock(wifiControl);
  kickLocked();
}

Transfer::~Transfer() {
  if (transfers.fetch_sub(1) != 1) return;
  transferEndMs.store(bobo::time::millis() | 1);
  std::lock_guard<std::mutex> lock(wifiControl);
  kickLocked();
}

bool busy() {
  if (transfers.load() > 0 || stationState == StationState::Connecting) return true;
  const uint32_t end = transferEndMs.load();
  return end && bobo::time::millis() - end < BUSY_HOLD_MS;
}

}  // namespace NetworkStartup
