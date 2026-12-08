#include <Arduino.h>
#include <bobo/time.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <BoardConfig.h>
#include <FontCacheManager.h>
#include <FontDecompressor.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalDisplay.h>
#include <HalFrontlight.h>
#include <bobo/input.h>
#include <bobo/ota.h>
#include <HalHaptics.h>
#include <HalMemory.h>
#include <HalPowerManager.h>
#include <bobo/power.h>
#include <bobo/storage.h>
#if FREEINK_SD_SDMMC
#include <SdmmcBlockDevice.h>
#endif
#include <HalSystem.h>
#include <HalTiltSensor.h>
#include <I18n.h>
#include <Logging.h>
#include <SPI.h>
#include <SdPaths.h>

#include "FontInstaller.h"
#include <TrustedTime.h>
#include <VectorFontSupport.h>
#include <WeReadStore.h>
#include <bobo/net_wifi.h>
#include <esp_wifi.h>
#include <bobo/os.h>
#include <cstring>
#include "BuiltinFonts.h"
#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "MappedInputManager.h"
#include <bobo/net.h>
#include "RecentBooksStore.h"
#include "SdCardFontSystem.h"
#include "WifiCredentialStore.h"
#include "activities/Activity.h"
#include "activities/ActivityManager.h"
#include "activities/RenderLock.h"
#include "activities/apps/AppsReinstallNoticeActivity.h"
#include "activities/onboarding/Onboarding.h"
#include "activities/settings/SystemFontActivity.h"
#include "activities/reader/WeReadStreamer.h"
#include "apps/WeReadInstall.h"
#include "activities/settings/SdFirmwareUpdateActivity.h"
#include "activities/settings/PowerSaverPromptActivity.h"
#include "activities/settings/UpdatePromptActivity.h"
#include "activities/ai/CapsuleAskNotice.h"
#include "activities/weread/WeReadSkillCloudActivity.h"
#include "activities/weread/WeReadDownloads.h"
#include "activities/weread/WeReadReadingSync.h"
#include "activities/weread/WeReadSession.h"
#include "ai/CapsuleQueue.h"
#include "ai/CapsuleRecorder.h"
#include "ai/PlaybackFocus.h"
#include "audio/LocalPlayback.h"
#include "media/CatalogCard.h"
#include "services/ReaderNavigation.h"
#include "apps/RecentApps.h"
#include "apps/InstallTaskRunner.h"
#include "camera/Camera.h"
#include "util/FactoryReset.h"
#include "app/SharedApp.h"
#include "components/SystemActivity.h"
#include "components/UITheme.h"
#include "debug/DevProtocol.h"
#include "debug/FontUsb.h"
#include "debug/SerialCommands.h"
#include "util/PanelBlackDepth.h"
#include "util/PlaybackButtonPrefs.h"
#include "diagnostics/Diagnostics.h"
#include "network/BoBoCloud.h"
#include "network/TlsMemory.h"
#include "network/WifiDiag.h"
#include "pet/PetBridge.h"
#include "planner/PlannerTable.h"
#include "platform/UsbSerialJtagHandoff.h"
#include "pomodoro/Pomodoro.h"
#include "pomodoro/PomodoroService.h"
#include "power/Power.h"
#include "power/LoopSleep.h"
#include "power/PowerSaver.h"
#include "audio/BluetoothAudio.h"
#include "poster/PosterStore.h"
#include "poster/PosterSync.h"
#include "reading/ReadingStats.h"
#include "setup/SerialLineBuffer.h"
#include "setup/WebSetupService.h"
#include "util/ButtonNavigator.h"
#include "util/DataDirMigration.h"
#include "util/ScreenshotUtil.h"
#include "util/Timezones.h"
#if BOBO_EVENT_LOOP
#include "util/LoopDeadline.h"
#endif
#include "fonts/FontDownloadTask.h"
#include <bobo/sys.h>
#if CROSSPOINT_VECTOR_FONTS
// Rendering (incl. FreeType TTF rasterization) runs on the Arduino loop task.
// The default 8 KB stack overflows inside FreeType's FT_Open_Face / variable-font
// parsing. This runtime override applies even with the prebuilt (dio_opi) core,
// where CONFIG_ARDUINO_LOOP_STACK_SIZE from sdkconfig is baked in and ignored.
// Vector-font boards only: without TTF the stock loop stack has always sufficed,
// and non-PSRAM boards need the 16KB back in DRAM.
#if defined(BOBO_LITE) && BOBO_LITE
// BoBoLite: on the E39P1 the loop task used 7.8 KB of the 24 KB through boot and the first screen
// (CMD:TASKS); 16 KB keeps twice that and gives 8 KB of internal RAM back.
SET_LOOP_TASK_STACK_SIZE(16 * 1024)
#else
SET_LOOP_TASK_STACK_SIZE(24 * 1024)
#endif
#endif

GfxRenderer renderer(display);
MappedInputManager mappedInputManager(bobo::input::device(), renderer);
ActivityManager activityManager(renderer, mappedInputManager);
FontDecompressor fontDecompressor;
SdCardFontSystem sdFontSystem;
FontCacheManager fontCacheManager(renderer.getFontMap(), renderer.getSdCardFonts(), renderer.getTtfFonts());
static unsigned long allowSleepAt = 0;

// The press that woke or powered on the device must never become an in-app
// power-button action.  Boot may continue while the button is held; swallow the
// one release that ends that press.
static bool wakePowerReleasePending = false;

// Definitions for SilentRestart.h. RTC_NOINIT survives ESP.restart() but not power loss.
RTC_NOINIT_ATTR uint32_t silentRebootMagic;
RTC_NOINIT_ATTR uint32_t silentRebootTarget;
RTC_NOINIT_ATTR uint32_t silentRebootPayload;
constexpr uint32_t SILENT_REBOOT_MAGIC = 0xC1EAB007;
constexpr uint32_t SILENT_REBOOT_TARGET_HOME = 0;
constexpr uint32_t SILENT_REBOOT_TARGET_READER = 1;
constexpr uint32_t SILENT_REBOOT_TARGET_APPS = 2;
constexpr uint32_t SILENT_REBOOT_TARGET_JOIN_NETWORK = 3;
constexpr uint32_t SILENT_REBOOT_TARGET_WEREAD = 4;
constexpr uint32_t SILENT_REBOOT_TARGET_GRANTED_READER = 5;
constexpr uint32_t SILENT_REBOOT_TARGET_MAX = SILENT_REBOOT_TARGET_GRANTED_READER;
// A routing hint, never an authority. A borrowed book does not use the global last-book path.
RTC_NOINIT_ATTR uint32_t grantedSleepHint;
constexpr uint32_t GRANTED_SLEEP_HINT = 0x52445731;
constexpr uint32_t SILENT_REBOOT_LIGHT_ON = 1U << 0;

// How the device is coming back to life, resolved once at boot. Both resume
// flows suppress the splash and leave the panel holding its pre-boot frame; a
// plain boot shows the splash. See setup() for the resolution.
enum class BootResume : uint8_t {
  Splash,          // cold boot, flash, panic, or plain reboot
  Silent,          // heap-defrag ESP.restart() (RTC flag; lost on power loss)
  SplashlessWake,  // wake from deep sleep with the splash suppressed by the SD flag
};

// Latched true once enterDeepSleep() commits to sleeping, before it tears down
// the current activity. WiFi activities call silentRestart() in onExit() to
// clear heap fragmentation on the way out, but deep sleep is a full chip reset
// on wake and already clears the heap, so rebooting here would just power the
// device back up against the user's sleep gesture. Never cleared:
// startDeepSleep() does not return, so a set latch only ends at the wakeup reset.
static bool deepSleepInProgress = false;

// A silent restart is internal maintenance, so the light must come back exactly
// as the user left it. SETTINGS.frontlightOn is the saved preference and
// legitimately diverges from the live state (a wake with Restore Light on Wake
// off leaves the light off while the saved "was on" preference is kept), so
// carry the live state across the reboot instead of re-deriving it from
// settings. Cleared with the magic in setup().
static void armSilentReboot(const uint32_t target) {
  silentRebootTarget = target;
  silentRebootPayload = Frontlight.isOn() ? SILENT_REBOOT_LIGHT_ON : 0;
  silentRebootMagic = SILENT_REBOOT_MAGIC;
}

// Returns instead of rebooting when sleep supersedes the reboot; callers keep
// running in that case.
static void silentRestartTo(const uint32_t target, const char* targetName) {
  if (deepSleepInProgress) return;  // sleeping supersedes the heap-defrag reboot
  if (!playbackButtonPrefs::flush()) LOG_ERR("MAIN", "Volume preference not saved before restart");
  armSilentReboot(target);
  LOG_DBG("MAIN", "Silent restart (target=%s)", targetName);
  // E-ink retains the previous frame until the target's first paint lands
  // (~2-3s). Without an overlay, users don't see the reboot and fire input
  // through to the new activity. On Home, Select on the default
  // selectorIndex=0 opens the most-recent book, looking like a trampoline back
  // to the reader they just exited.
  // Reader routes already put their book-opening message on glass before touching the card.
  if (target != SILENT_REBOOT_TARGET_READER && target != SILENT_REBOOT_TARGET_GRANTED_READER)
    GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
  bobo::time::delay(50);
  bobo::net::halt();  // net: ESP.restart() stops Wi-Fi itself; no radio work may race it
  bobo::sys::restart();
}

void silentRestart() { silentRestartTo(SILENT_REBOOT_TARGET_HOME, "home"); }

void silentRestartToReader() { silentRestartTo(SILENT_REBOOT_TARGET_READER, "reader"); }

void silentRestartToApps() { silentRestartTo(SILENT_REBOOT_TARGET_APPS, "apps"); }

void silentRestartToWeRead() { silentRestartTo(SILENT_REBOOT_TARGET_WEREAD, "weread"); }

void silentRestartToJoinNetwork() {
#if FREEINK_CAP_TOUCH
  // A software reset would cycle touch/frontlight rails; those boards proceed
  // into Join Network without the fresh-heap reboot (return, don't stop WiFi —
  // this runs on the way *in*, unlike the exit-time silentRestart()).
  if (bobo::input::boardHasTouch()) return;
#endif
  silentRestartTo(SILENT_REBOOT_TARGET_JOIN_NETWORK, "join-network");
}

void restartToHomeAfterStorageHandoff() {
  if (deepSleepInProgress) return;  // sleeping supersedes the storage handoff reboot
  armSilentReboot(SILENT_REBOOT_TARGET_HOME);
  LOG_DBG("MAIN", "Restart after storage handoff (target=home)");
  GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
  bobo::time::delay(50);
  handoffUsbOtgToSerialJtag();
  bobo::sys::restart();
}

void toggleFrontlight() {
  if (!Frontlight.present()) return;
  const bool lightOn = !Frontlight.isOn();
  Frontlight.setOn(lightOn);
  SETTINGS.frontlightOn = lightOn ? 1 : 0;
  SETTINGS.saveToFile();
  LOG_INF("LIGHT", "Frontlight toggled %s", lightOn ? "on" : "off");
}

constexpr const char* SLEEP_FRAME_FILE = sdpaths::kSleepFrameFile;

static void saveSleepFrameBuffer() {
  bobo::storage::File file;
  if (!bobo::storage::openFileForWrite("SLP", SLEEP_FRAME_FILE, file)) return;
  file.write(renderer.getFrameBuffer(), renderer.getBufferSize());
  file.close();
}

static bool loadSleepFrameBuffer() {
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("SLP", SLEEP_FRAME_FILE, file)) return false;
  const size_t bufferSize = display.getBufferSize();
  const size_t bytesRead = file.read(display.getFrameBuffer(), bufferSize);
  file.close();
  bobo::storage::remove(SLEEP_FRAME_FILE);  // one-shot, whether or not it was complete
  return bytesRead == bufferSize;
}

// Enter deep sleep mode: the lock screen and a deep sleep a short press ends,
// or with powerOff (a long press of the power key) the 已关机 screen, the power
// switched off and a next start with the splash (HalPowerManager::startDeepSleep).
void enterDeepSleep(bool fromTimeout = false, bool powerOff = false) {
  bobo::power::Constraint powerLock("enterDeepSleep");  // Ensure we are at normal CPU frequency for sleep preparation
  // A camera live view gives the USB port back and the boost off first: a power-off
  // never runs the photo page's onExit(), and the charger keeps the boost on.
  camera::liveStop();
  grantedSleepHint = !powerOff && activityManager.hasReaderContinuation() ? GRANTED_SLEEP_HINT : 0;
  // The media catalog's card use, the volume preference, the audible bookmark, the reader flag, 微信读书's position,
  // the clock floor (shared with SiFli: app/SharedApp.h). An ESP32 deep sleep ends the run.
  bobo::app::beforeLockScreen(true);

  // The lock screen: the app in front when it has one, else a poster, else the
  // setting. 画报 are pulled in the network windows (PosterSync), so locking never
  // waits for Wi-Fi (net).
  // power: a power-off draws no lock screen.
  const bool isQuickResumeSleep =
      !powerOff && poster::planSleep(activityManager.lockScreen(), fromTimeout).quickResume;
  // Every sleep mode leaves a complete retained frame on the e-ink panel. Keep
  // it visible until the first useful reader or home paint replaces it. After
  // a power-off the next start is a plain boot with the splash.
  APP_STATE.showBootScreen = powerOff;

  APP_STATE.saveToFile();

  // Commit to sleeping before goToSleep() runs the outgoing activity's onExit():
  // a WiFi activity would otherwise silentRestart() here and reboot instead.
  deepSleepInProgress = true;
  if (powerOff) {
    activityManager.abandonReaderContinuation();
#if FREEINK_DEVICE_METALIO_EINK4 || FREEINK_DEVICE_METALIO_EINK4PLUS
    activityManager.goToSleep(false, true);
#else
    power::showOffScreen(renderer, mappedInputManager);
#endif
  } else {
    activityManager.goToSleep(fromTimeout);
  }

  if (isQuickResumeSleep) {
    saveSleepFrameBuffer();
  } else if (bobo::storage::exists(SLEEP_FRAME_FILE)) {
    // A stale Quick Resume frame must not replace the selected sleep screen during wake.
    bobo::storage::remove(SLEEP_FRAME_FILE);
  }

  // The capsule's recording and upload, reading stats, 微信读书's upload behind the lock screen (shared with SiFli).
  bobo::app::afterLockScreen();
  // The audio module back to its local mode (drops a headset; one still connected reconnects after the wake).
  bt::shutdown();
  bobo::net::halt();  // net: no radio work from here on (its task would race the teardown)
  // Tear down WiFi so the modem power domain isn't held alive across deep sleep.
  // Wake from deep sleep is effectively a chip reset, so no state needs to survive.
  bobo::net::radioOffNow();  // leaves the AP and drains the IP stack before the netif goes

  halTiltSensor.deepSleep();
  // Upstream's drivers finish the panel here: the Plus redraws the sleep image
  // from white and drops its rails; the 3.97" parks the border, powers down and
  // enters deep sleep. settleBeforeSleep() no longer waits (settle 0).
  display.settleBeforeSleep();
  display.deepSleep();
  bobo::storage::prepareForDeepSleep();
  LOG_DBG("MAIN", "Entering deep sleep");

  powerManager.startDeepSleep(bobo::input::device(), powerOff      ? HalPowerManager::Shutdown::Off
                                    : fromTimeout ? HalPowerManager::Shutdown::Timeout
                                                  : HalPowerManager::Shutdown::Lock);
}

#if defined(BOBO_LITE) && BOBO_LITE
#include "debug/LiteMallocTrace.h"
// BoBoLite (no PSRAM) bring-up: the internal heap after each boot stage, to see where it goes.
static void liteMemMark(const char* stage) {
  constexpr uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  LOG_INF("LITEMEM", "%-14s free=%u largest=%u min=%u mt=%u", stage, (unsigned)heap_caps_get_free_size(caps),
          (unsigned)heap_caps_get_largest_free_block(caps), (unsigned)heap_caps_get_minimum_free_size(caps),
          (unsigned)litetrace::count());
}
#define LITE_MEM_MARK(stage) liteMemMark(stage)
#else
#define LITE_MEM_MARK(stage) ((void)0)
#endif

void setupDisplayAndFonts(bool seamless = false) {
  LITE_MEM_MARK("pre-display");
  display.begin(seamless);
  LITE_MEM_MARK("display");
  // 4.7" 黑色深度 (util/PanelBlackDepth.h): the saved VCOM preset from the first frame on.
  panelvcom::applySaved();
  renderer.begin();
  activityManager.begin();
  LOG_DBG("MAIN", "Display initialized");
  LITE_MEM_MARK("renderer+act");

  // Initialize font decompressor for compressed reader fonts
  if (!fontDecompressor.init()) {
    LOG_ERR("MAIN", "Font decompressor init failed");
  }
  fontCacheManager.setFontDecompressor(&fontDecompressor);
  renderer.setFontCacheManager(&fontCacheManager);
  registerBuiltinFonts(renderer);
  LITE_MEM_MARK("builtin-fonts");

  // Discover and load SD card fonts
  sdFontSystem.begin(renderer);
  LITE_MEM_MARK("sd-fonts");

  LOG_DBG("MAIN", "Fonts setup");
}

// From upstream crosspoint 5058eb43 (#4362, MIT): screens that block auto-sleep
// can hold one static image for as long as they run. Once input stops, power the
// panel down as sleep does; the next paint wakes it.
constexpr unsigned long kIdleAfterMs = 30000;  // also the park deadline of the event-driven loop (BOBO_EVENT_LOOP)
static void idleDisplayWhileAwake() {
  if (!activityManager.preventAutoSleep() || bobo::time::millis() - HalDisplay::lastInputAt() < kIdleAfterMs) return;
  RenderLock lock(RenderLock::Mode::Try);
  if (lock.ownsLock()) display.parkIfIdle();
}

// How long after the last input something other than the user may hold the auto-sleep off (loop()):
// a Bluetooth connect or scan (the module may page a headset that is not there for as long as it
// likes), and the other background holds (a screen or app that never lets go, a transfer: 60 min,
// app/SharedApp.cpp awakeHold). Past these the sleep timeout runs. Playback, USB power and a running
// pomodoro phase are exempt.
constexpr unsigned long kBtHoldMaxMs = 2UL * 60 * 1000;

void setup() {
  BoardConfig::holdPowerRails();
#if CONFIG_SPIRAM_USE_MALLOC && CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL > 256
  // The S3's prebuilt Arduino libraries keep every malloc() up to 4 KB in internal RAM: a
  // chapter's layout, its CSS and the apps' small buffers took the internal RAM the Wi-Fi
  // driver, task stacks and DMA need (4 KB left while reading online). From 256 bytes up,
  // blocks go to PSRAM first (S31's sdkconfig: from 16 bytes).
  heap_caps_malloc_extmem_enable(256);
#endif

#ifdef ENABLE_SERIAL_LOG
#ifdef CROSSPOINT_WAIT_FOR_USB_SERIAL
  // Development builds preserve reliable early CDC logs; release builds let
  // enumeration proceed asynchronously so users do not pay this startup cost.
  delay(250);
#endif
  Serial.begin(115200);
#if LOG_SERIAL_HAS_TX_TIMEOUT
  logSerial.setTxTimeoutMs(1);  // This is a load-bearing 1. Do not modify.
#endif
#endif

  HalSystem::begin();
  // Before anything opens a TLS connection (boot check-in, OTA, apps).
  useExternalTlsMemory();
  LITE_MEM_MARK("sys");
  // checkPanic() clears the watchdog capture marker after a successful SD
  // dump, so retain the boot classification for the later activity route.
  const bool rebootedFromPanic = HalSystem::isRebootFromPanic();

  // Read-and-clear so a panic later in setup() doesn't loop into silent reboot.
  // Bound the target range too — RTC_NOINIT memory is uninitialized on cold boot.
  const bool isSilentReboot = (silentRebootMagic == SILENT_REBOOT_MAGIC);
  const uint32_t snapshotTarget =
      (isSilentReboot && silentRebootTarget <= SILENT_REBOOT_TARGET_MAX) ? silentRebootTarget : 0;
  const bool silentRebootLightOn = isSilentReboot && (silentRebootPayload & SILENT_REBOOT_LIGHT_ON) != 0;
  silentRebootMagic = 0;
  silentRebootTarget = 0;
  silentRebootPayload = 0;

  bobo::input::begin();
  mappedInputManager.configureAppLending(bobo::input::caps());  // API 8: the keys apps may borrow
  LITE_MEM_MARK("input");
  powerManager.begin();
  LITE_MEM_MARK("power");

#if FREEINK_DEVICE_METALIO_EINK4PLUS
  // From upstream crosspoint feat-metalio-eink4plus (#4279, MIT): the AP dropped
  // the S31 for missing ACKs (802.11 reason 34) seconds after joining and NTP
  // replies went missing. A 15 dBm TX cap (the cap stock V1.0.3 applies), no
  // modem sleep from station start, and 802.11b/g/n only (the S31's 11ax runs on
  // a pre-release driver). The TX cap can only be set once Wi-Fi has started.
  // network/WifiDiag applies all three on a started station: NetworkStartup right
  // before WiFi.begin() (applied from this STA_START hook alone they raced the
  // join: esp_wifi_set_protocol() landed on a station already joining), the hook
  // for every other station start; an AP start gets the TX cap.
#endif
  wifidiag::begin();
  LITE_MEM_MARK("wifidiag");

  // The Plus: the timer of a lock's standby window (HalPowerManager::standbyWake(), the vendor's 30 min).
  // At its end the power IC cuts the battery, as the vendor's standby ends; a wake before it (the RC
  // slow clock running fast) sleeps out the rest. Before the card, the panel or Wi-Fi start; the lock
  // screen stays on the glass.
  switch (powerManager.standbyWake()) {
    case HalPowerManager::StandbyWake::Expired:
      LOG_INF("MAIN", "Standby window over: power off");
      powerManager.standbyPowerOff(bobo::input::device());
      break;
    case HalPowerManager::StandbyWake::Early:
      LOG_INF("MAIN", "Standby timer before the window's end: sleeping again");
      powerManager.startDeepSleep(bobo::input::device());
      break;
    case HalPowerManager::StandbyWake::None:
      break;
  }

  // A wake whose sleep was armed only to try again (the Plus's wake line was held low, or the power key
  // was still held when sleep began: see freeink::PowerManager) with the key up now: no press, so straight
  // back to sleep - before the card, the panel or Wi-Fi start.
  if (bobo::input::device().isRearmWake()) {
    LOG_INF("MAIN", "Re-arm wake, power key up: sleeping again");
    powerManager.noteRearmWake();
    powerManager.startDeepSleep(bobo::input::device());
  }

  const auto wakeupReason = bobo::input::getWakeupReason();
  // Sample the wake hold now — a click wake is released within milliseconds of
  // boot — but defer the sleep-or-boot decision until SETTINGS is loaded below:
  // click-to-wake is a setting, and an X4 battery power-off cuts all power, so
  // only SD state survives to the next boot.
  const bool wakeHoldVerified = wakeupReason != bobo::input::WakeupReason::PowerButton || bobo::input::verifyPowerButtonWakeup();
  // The Plus's wake line still held low with its key up: no press, whatever the settings say - back to
  // sleep before the card, the panel or Wi-Fi start (its sleep then arms the line or its retry timer).
  if (!wakeHoldVerified && bobo::input::device().wakeLineHeldLow()) {
    LOG_INF("MAIN", "Wake with the power key up and the wake line held low: sleeping again");
    powerManager.noteFalseWake(true);
    powerManager.startDeepSleep(bobo::input::device());
  }

  const bool recoveryFirmwareMode = wakeupReason == bobo::input::WakeupReason::PowerButton &&
                                    mappedInputManager.isPressed(MappedInputManager::Button::Up);

  halTiltSensor.begin();
  halClock.begin();
  LITE_MEM_MARK("sensors");

  LOG_INF("MAIN", "Device: %s", BoardConfig::ACTIVE.name);

  // SD Card Initialization
  // We need 6 open files concurrently when parsing a new chapter
#if FREEINK_SD_SDMMC
  // An idle clock below 80 MHz (BoBoLite: 10 MHz) stops the SDMMC host: hold full speed per transfer.
  if (HalPowerManager::LOW_POWER_FREQ < 80) {
    freeink::SdmmcBlockDevice::setBusHook(
        [](bool active) { active ? powerManager.holdFullSpeed() : powerManager.releaseFullSpeed(); });
  }
#endif
  bobo::storage::begin();
#if (defined(FREEINK_DEVICE_E39P1) && FREEINK_DEVICE_E39P1) || (defined(FREEINK_DEVICE_E39P1_42) && FREEINK_DEVICE_E39P1_42)
  // E39P1: the vendor measured cards that answer ACMD41 only well after power-on
  // (ai-reader-main main.cpp): keep trying for up to 20 s before giving up.
  for (int attempt = 0; !bobo::storage::ready() && attempt < 40; ++attempt) {
    bobo::time::delay(500);
    bobo::storage::begin();
  }
  if (bobo::storage::ready()) LOG_INF("MAIN", "SD card ready");
#endif
  // 恢复出厂状态 / 格式化 SD 卡, asked for before this restart (or cut short by a
  // power loss): nothing has a file open yet, and a format mends a card that would
  // not mount (util/FactoryReset).
  bobo::app::runPendingCardJobs();
  if (!bobo::storage::ready()) {
    LOG_ERR("MAIN", "SD card initialization failed");
    powerManager.endStandby();  // up in the UI (the error screen): the next lock starts a window
    setupDisplayAndFonts(isSilentReboot);
    activityManager.goToFullScreenMessage("SD card error", EpdFontFamily::BOLD);
    return;
  }

  // The data folder moves to its BoBo OS name once (util/DataDirMigration.h), before
  // the first store below reads it.
  datadir::runOnCard();
  FontInstaller::settleInterruptedInstalls();  // leftovers of cut-short font installs (before the registry scans)
  LITE_MEM_MARK("sd");

  HalSystem::checkPanic();

  APP_STATE.loadFromFile();
  const bool isSleepWake = wakeupReason == bobo::input::WakeupReason::PowerButton;
  const bool isPersistedSleepWake = isSleepWake && !APP_STATE.showBootScreen;

  if (recoveryFirmwareMode) LOG_INF("MAIN", "Recovery firmware mode (UP + POWER held at boot)");

  SETTINGS.loadFromFile();
  // Push the saved timezone's POSIX rule into the clock (migrating the legacy
  // UTC-offset setting on first boot after the update).
  timezones::applyToClock();
  RECENT_BOOKS.loadFromFile();
  I18N.setLanguage(static_cast<Language>(SETTINGS.language));
  WIFI_STORE.loadFromFile();
  LITE_MEM_MARK("settings");
  ButtonNavigator::setMappedInputManager(mappedInputManager);
  // 微信读书's install state and account, the trusted clock and its RTC seed (shared with SiFli: app/SharedApp.h).
  bobo::app::afterStoresLoaded();

  // Brightness and warmth are always restored. A normal wake starts with the
  // light off unless Restore Light on Wake is enabled; silent maintenance
  // reboots replay the live state captured at restart, so they neither go dark
  // nor light up against the user's wake preference.
  const bool restoreLightOn =
      isSilentReboot ? silentRebootLightOn : (SETTINGS.frontlightOn != 0 && SETTINGS.frontlightRestoreOnWake != 0);
  Frontlight.begin(SETTINGS.frontlightBrightness, SETTINGS.frontlightWarmth, restoreLightOn);

  switch (wakeupReason) {
    case bobo::input::WakeupReason::PowerButton:
      // With Short Power Button Press = Sleep, a single click wakes on any
      // device; otherwise the button must still be held (ghost-wake debounce).
      // The Plus too (HalGPIO::verifyPowerButtonWakeup); it used to boot on any low of its wake line.
      if (!wakeHoldVerified && SETTINGS.shortPwrBtn != CrossPointSettings::SHORT_PWRBTN::SLEEP) {
        LOG_INF("MAIN", "Power-button wake not held through verification, sleeping");
        powerManager.noteFalseWake(false);
        bobo::storage::prepareForDeepSleep();
        powerManager.startDeepSleep(bobo::input::device());
      }
      wakePowerReleasePending = true;
      break;
    case bobo::input::WakeupReason::AfterUSBPower:
      // Stay awake: native USB must stay available after a USB-powered boot,
      // and sleeping here would strand the device in a USB-replug boot loop.
      LOG_DBG("MAIN", "Wakeup reason: After USB Power");
      break;
    case bobo::input::WakeupReason::AfterFlash:
      // After flashing, just proceed to boot
    case bobo::input::WakeupReason::Other:
    default:
      break;
  }
  // Every way back to sleep without a press is behind: this boot goes on into the UI, so the Plus's
  // standby window is over and the next lock starts a new one.
  powerManager.endStandby();

  LOG_DBG("MAIN", "Starting BoBo version " CROSSPOINT_VERSION);

  // Resolve the single boot-presentation decision. Skipping the splash also
  // skips the panel-clearing pass and the X3 initial-full-sync arming (see
  // HalDisplay::begin), so the first paint is FAST_REFRESH (~500ms) over the
  // retained frame and input dispatches against a visible UI.
  // Only a verified deep-sleep wake may use the one-shot persisted flag.
  // Otherwise a stale flag could suppress the splash on a cold boot.
  const BootResume resume = isSilentReboot         ? BootResume::Silent
                            : isPersistedSleepWake ? BootResume::SplashlessWake
                                                   : BootResume::Splash;
  bool allowFastInitialReaderRefresh = false;
  bool needsWakeRefresh = false;

  const bool wakeGranted = grantedSleepHint == GRANTED_SLEEP_HINT && esp_reset_reason() == ESP_RST_DEEPSLEEP &&
                           resume == BootResume::SplashlessWake;
  grantedSleepHint = 0;
  activityManager.setGrantedReaderRestart([] { silentRestartTo(SILENT_REBOOT_TARGET_GRANTED_READER, "app-reader"); });
  setupDisplayAndFonts(resume != BootResume::Splash);
  LITE_MEM_MARK("fonts-done");

  switch (resume) {
    case BootResume::Silent:
      // Splash skipped: the routing block below picks the target activity; the
      // panel keeps showing the pre-reboot popup until that first paint lands.
      break;
    case BootResume::SplashlessWake:
      // One-shot flag: re-arm the splash for the next ordinary boot. Save
      // before any painting so a hang in the blocking paint path can't strand
      // us in a splashless-with-no-frame loop on the next boot.
      APP_STATE.showBootScreen = true;
      APP_STATE.saveToFile();
      if (bobo::storage::exists(SLEEP_FRAME_FILE) && loadSleepFrameBuffer()) {
#if FREEINK_DRIVER_EPDIY
        // The parallel panel keeps no frame of its own: seed the driver's
        // baseline with what the glass still shows, without refreshing it, so
        // the first reader paint can be a differential one.
        renderer.cleanupGrayscaleWithFrameBuffer();
        allowFastInitialReaderRefresh = true;
#endif
      } else {
        // Clean the retained sleep image as part of the first Home paint.
        needsWakeRefresh = true;
      }
      break;
    case BootResume::Splash:
      activityManager.goToBoot();
      break;
  }

  bobo::app::beforeFirstScreen();

  // Output polarity is resolved per render by ActivityManager (night mode
  // inverts only the reading surfaces), so nothing to restore here.

  if (recoveryFirmwareMode) {
    // Skip normal home/reader routing: jump straight into the SD firmware picker.
    activityManager.replaceActivity(
        std::make_unique<SdFirmwareUpdateActivity>(renderer, mappedInputManager, /*recoveryMode=*/true));
  } else if (rebootedFromPanic) {
    // If we rebooted from a panic, go to crash report screen to show the panic info
    activityManager.goToCrashReport();
  } else if (resume == BootResume::Silent && snapshotTarget == SILENT_REBOOT_TARGET_GRANTED_READER) {
    if (esp_reset_reason() != ESP_RST_SW ||
        activityManager.restoreReader(bobo::svc::ReaderWake::SilentReader) != bobo::svc::Result::Ok)
      activityManager.goHome();
  } else if (resume == BootResume::Silent && snapshotTarget == SILENT_REBOOT_TARGET_READER &&
             !APP_STATE.openEpubPath.empty()) {
    bobo::net::readerBusyFor(15000);  // reader-first: the boot check-in waits for the book
    activityManager.goToReader(APP_STATE.openEpubPath, false, ActivityManager::ReaderEntry::KeepFrame);
  } else if (resume == BootResume::Silent && snapshotTarget == SILENT_REBOOT_TARGET_JOIN_NETWORK) {
    // Rebooted on the way *into* File Transfer > Join Network for a fresh heap;
    // resume that flow directly instead of landing on home.
    activityManager.goToJoinNetwork();
  } else if (resume == BootResume::Silent && snapshotTarget == SILENT_REBOOT_TARGET_WEREAD && weread::installed()) {
    // Opened the 微信读书 app on a fragmented heap: it starts here on a fresh one.
    activityManager.goToWeRead(WeReadTab::Shelf);
  } else if (resume == BootResume::Silent && snapshotTarget == SILENT_REBOOT_TARGET_APPS) {
    // Left 文件传输 with Back: land on the 应用 tab it was opened from.
    activityManager.goToApps();
  } else if (resume == BootResume::Silent) {
    // target == home (or reader with no open book): land on home — don't fall
    // through to the sleep-wake "resume reader" logic, which fires on stale
    // openEpubPath + lastSleepFromReader from a prior session.
    activityManager.goHome();
  } else {
    // The first-boot guide, the system-font gate, the book that was open, else Home (shared with SiFli:
    // app/SharedApp.h routeFirstScreen).
    bobo::app::FirstScreen first;
    first.wakeRefresh = needsWakeRefresh;
    first.fastReader = allowFastInitialReaderRefresh;
    first.keepFrame = resume == BootResume::SplashlessWake && !needsWakeRefresh;
    first.readerGranted = wakeGranted;
    bobo::app::routeFirstScreen(mappedInputManager, renderer, first);
  }

  if (resume == BootResume::Silent) {
    // Block until the first paint physically completes. refreshDisplay()
    // waits on the panel BUSY pin so when this returns the user can see the
    // new activity. Without the wait, an edge captured by gpio.update()
    // during boot dispatches against an invisible Home and the default
    // selectorIndex=0 opens the most-recent book.
    activityManager.requestUpdateAndWait();
    // Absorb any button held at this point into currentState as a non-edge:
    // two gpio.update() calls separated by > InputManager's 5ms debounce
    // transition the held bit through lastDebounceTime into currentState
    // without setting pressedEvents, so the first loop()'s own gpio.update()
    // sees state == currentState and emits nothing.
    bobo::input::update();
    bobo::time::delay(10);
    bobo::input::update();
  }

  // Wi-Fi stays off here: the first check-in (bobocloud::tick) opens the boot's network window.

  // A power key still down here is the press that woke the device or powered
  // it on: loop() swallows its release. No gpio.update() has run on a cold
  // boot, so the key state is brought up to date first, as above (two updates
  // more than the debounce apart, leaving no press edge for loop()).
  bobo::input::update();
  bobo::time::delay(10);
  bobo::input::update();
  if (bobo::input::isPressed(bobo::input::BTN_POWER)) wakePowerReleasePending = true;

  allowSleepAt = bobo::time::millis() + 2000;
#if BOBO_PM_LIGHT_SLEEP
  // Off by default (BOBO_PM_LIGHT_SLEEP): esp_pm auto light sleep between passes.
  if (!bobo::input::armLightSleep()) LOG_ERR("MAIN", "auto light sleep not armed");
#endif
  // The image came up: end its trial boot - the one place it happens (<bobo/ota.h>; SiFli: PENDING -> VALID.
  // ESP32: no code - initArduino() confirmed it before setup() on the S3, the S31 has no rollback).
  bobo::ota::confirmRunning();
}

void loop() {
  static unsigned long maxLoopDuration = 0;
  const unsigned long loopStartTime = bobo::time::millis();

  bobo::input::setSharedConfirmPowerShortPressEmitsPower(SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::SLEEP);
  const auto ticket = bobo::audio::playback::backgroundSession();
  const bool priority = wakePowerReleasePending || activityManager.reservesPlaybackButtons();
  const auto step = mappedInputManager.updateWithPlaybackButtons(ticket, priority);
  idleDisplayWhileAwake();

  if (activityManager.requiresExclusiveStorageLoop()) {
    support::stopUsb();
    // USB Drive handed the raw SD card to the host. Do not run screenshots,
    // sleep, shortcuts, or normal navigation while its filesystem is detached.
    activityManager.loop();
    // Full speed for the whole session, waiting for the host included: the host
    // enumerates and starts reading whenever it likes, and on the ESP32-S31 a
    // CPU clock switch (80 <-> 320 MHz) under a live high-speed session dropped
    // it (the host reset the device ~0.6 s after SET_CONFIGURATION). The board is
    // on USB power here anyway. The activity still times the handoff out.
    powerManager.setPowerSaving(false);
    bobo::time::delay(activityManager.preventAutoSleep() ? 10 : 50);
    return;
  }

  if (step && bobo::audio::playback::backgroundVolumeKey(ticket, 5 * step)) playbackButtonPrefs::changed();
  playbackButtonPrefs::tick();
  bobo::app::tickMedia();

  // The clock's automatic zone (util/Timezones): a newly reported account zone, or a
  // language change while no zone was ever chosen.
  timezones::tick();
  // Font downloads run on a worker (fonts/FontDownloadTask): their install step, and the
  // system font's Bold in the background after its Regular. Not while the website imports
  // fonts over USB (debug/FontUsb): font.begin waits for downloads, and none starts meanwhile.
  if (!fontusb::sessionOpen()) fontdl::tick(renderer);

  // Wi-Fi on demand: 超省电模式, the radio, 微信读书's pages lease, 一直连接 (shared with SiFli: app/SharedApp.h).
  bobo::app::tickNetwork();

  halTiltSensor.update(SETTINGS.tiltPageTurn, SETTINGS.orientation, activityManager.isReaderActivity());

#if LOG_LEVEL >= 2
  // Debug builds only (power): the heap every 10 s. Release builds answer CMD:MEM.
  // The ROM console does not depend on Arduino USB CDC's connection state.
  static unsigned long lastMemPrint = 0;
  if ((Serial || FREEINK_LOG_TRANSPORT == FREEINK_LOG_TRANSPORT_ROM_PRINTF) && bobo::time::millis() - lastMemPrint >= 10000) {
    const auto heap = HalMemory::getInternal8BitHeap();
    LOG_DBG("MEM", "Internal8: free=%zu total=%zu largest=%zu region_min_sum=%zu loop_stack_hwm=%u", heap.freeBytes,
            heap.totalBytes, heap.largestBlockBytes, heap.minFreeBytes,
            static_cast<unsigned>(bobo::os::stack_low_water(nullptr)));
#ifdef BOARD_HAS_PSRAM
    const auto psram = HalMemory::getPsramHeap();
    LOG_DBG("MEM", "PSRAM: free=%zu total=%zu largest=%zu region_min_sum=%zu", psram.freeBytes, psram.totalBytes,
            psram.largestBlockBytes, psram.minFreeBytes);
#endif
    // Motor cutoff/callback lateness; returns without logging while playback is active.
    HalHaptics::reportDiagnostics();
    lastMemPrint = bobo::time::millis();
  }
#endif

  bool syntheticUserActivity = false;
  // Handle incoming serial commands,
  // nb: we use logSerial from logging to avoid deprecation warnings
  support::pumpUsb();
  static SerialLineBuffer serialInput;
  bool receivedLine = false;
  // While a dev-protocol host (app-sdk/tools/bobo.py) is talking, take whole
  // request lines: they arrive in 64-byte USB packets and HWCDC queues only
  // 256 bytes, so wait a moment for the rest of a line instead of a loop pass.
  const bool devHost = devproto::hostActive();
  for (unsigned i = 0, waited = 0; i < (devHost ? 1100u : 256u);) {
    if (logSerial.available() <= 0) {
      if (!devHost || !serialInput.pending() || waited >= 40) break;
      bobo::time::delay(1);
      ++waited;
      continue;
    }
    ++i;
    if (serialInput.feed(static_cast<char>(logSerial.read()))) {
      receivedLine = true;
      break;
    }
  }
  if (receivedLine) {
    const char* line = serialInput.line();
    // USB automation is never consent. While support (including its keyboard
    // and account children) is open, accept only the read-only diagnostic verb.
    if (strcmp(line, "BOBO_DIAG") == 0 || strcmp(line, "CMD:BOBO_DIAG") == 0) {
      support::requestUsbSnapshot();
    } else if (!support::uiActive()) {
      if (strncmp(line, "BOBO:", 5) == 0) {
        // The dev protocol's commands (sys.*, app.*, ...), else the website's setup ones.
        if (!devproto::handle(line + 5, renderer, mappedInputManager, syntheticUserActivity))
          WebSetupService::handle(line + 5, logSerial, renderer, mappedInputManager);
      } else if (strncmp(line, "CMD:", 4) == 0) {
        syntheticUserActivity = serialcommands::handle(line + 4, renderer, mappedInputManager);
      }
    }
    serialInput.clear();
  }

  // Check for any user activity (button press or release) or active background work
  static unsigned long lastActivityTime = bobo::time::millis();
  const bool userInput =
      bobo::input::wasAnyPressed() || bobo::input::wasAnyReleased() || bobo::input::wasTouchActivity() || syntheticUserActivity;
  if (userInput) {
    WeReadStreamer::notifyInteraction();
    HalDisplay::noteInput();  // Home's clock waits for a pause in input
  }
  // Holds that are not the user's own postpone the auto-sleep only until 60 min after the last input (on USB power
  // without a limit); playback holds (shared with SiFli: app/SharedApp.h awakeHold). A running pomodoro phase
  // (bounded by the phase) keeps holding; so does Never as the sleep timeout.
  static unsigned long lastInputAt = bobo::time::millis();
  if (userInput || halTiltSensor.hadActivity()) lastInputAt = bobo::time::millis();
  const bobo::app::AwakeHold hold = bobo::app::awakeHold(bobo::time::millis() - lastInputAt);
  if (hold.keep || userInput || halTiltSensor.hadActivity()) {
    lastActivityTime = bobo::time::millis();         // Reset inactivity timer
    powerManager.setPowerSaving(false);  // Restore normal CPU frequency on user activity
  } else if (hold.background) {
    powerManager.setPowerSaving(false);  // past its cap: full speed still, but the timeout runs
  }

  // 番茄钟 and 最近应用 (shared with SiFli: app/SharedApp.h). A 番茄钟 phase that just ended keeps the device up a
  // full timeout after it.
  if (bobo::app::tickServices(renderer)) {
    lastActivityTime = bobo::time::millis();
    powerManager.setPowerSaving(false);
  }
  // Bluetooth headsets: toasts, the reconnect after boot, the header glyph. A connect or a scan in
  // progress holds the auto-sleep, for at most kBtHoldMaxMs after the last input: a module paging a
  // headset that is not there must not keep the device up.
  if (bt::service(renderer) && bobo::time::millis() - lastInputAt < kBtHoldMaxMs)
    lastActivityTime = bobo::time::millis();

  // Sleep: the wake / power-on release, the screenshot chord, auto-sleep, the power key, the home key and
  // FORCE_REFRESH refresh, the USB repaint (power/LoopSleep.h, shared with the other entry points).
  if (!power::serviceLoopSleep({lastActivityTime, allowSleepAt, wakePowerReleasePending}, renderer, mappedInputManager,
                               [](bool fromTimeout, bool powerOff) { enterDeepSleep(fromTimeout, powerOff); },
                               [] { toggleFrontlight(); })) {
    return;
  }

  WebSetupService::loop();
  devproto::loop(renderer, mappedInputManager);
  // The background work before the activity, and the notices and prompts over the page in front (shared with
  // SiFli: app/SharedApp.h). A capsule question keeps the device up.
  if (bobo::app::tickBeforeActivity(renderer, mappedInputManager)) lastActivityTime = bobo::time::millis();
  const unsigned long activityStartTime = bobo::time::millis();
  activityManager.loop();
  // onEnter() may have handed off the card during this very loop pass.
  if (activityManager.requiresExclusiveStorageLoop()) return;
  // 微信读书, 阅读统计, the install task, the status caption (shared with SiFli: app/SharedApp.h).
  bobo::app::tickAfterActivity(renderer, userInput);
  const unsigned long activityDuration = bobo::time::millis() - activityStartTime;

  const unsigned long loopDuration = bobo::time::millis() - loopStartTime;
  if (loopDuration > maxLoopDuration) {
    maxLoopDuration = loopDuration;
    if (maxLoopDuration > 50) {
      LOG_DBG("LOOP", "New max loop duration: %lu ms (activity: %lu ms)", maxLoopDuration, activityDuration);
    }
  } else if (loopDuration > 300) {
    // Every long pass, not only a new maximum: a screen whose loop() waits out a
    // frame shows up on each redraw, not just the first.
    LOG_DBG("LOOP", "Slow pass: %lu ms (activity: %lu ms)", loopDuration, activityDuration);
  }

  bool skipLoopDelay = false;
  {
    RenderLock lock(RenderLock::Mode::Try);
    if (!lock.ownsLock()) {
      // Let rendering advance without treating lock contention as idle.
      bobo::time::delay(10);
      return;
    }
    skipLoopDelay = activityManager.skipLoopDelay();
  }

#if BOBO_EVENT_LOOP
  // Event-driven pass end (BOBO_EVENT_LOOP): instead of a fixed delay(10) or five
  // 10 ms idle slices, wait in bobo::input::poll() until the nearest deadline of this pass or until an input
  // line moves. The wait never exceeds today's delay (10 ms; 50 ms once idle), so every module ticked above is
  // polled at least as often as before. Deadline-driven here: the power-saving entry, auto-sleep, the display
  // park (idleDisplayWhileAwake), the debug MEM line, the sync caption poll and its display; the input backend
  // adds its own through nextSampleMs() (a contact settling, a key or touch held).
  if (skipLoopDelay) {
    powerManager.setPowerSaving(false);  // as below: full speed while an activity asks for a busy loop
    bobo::time::delay(1);  // block for a tick so the idle task can run
    return;
  }
  const bool idle = bobo::time::millis() - lastActivityTime >= HalPowerManager::IDLE_POWER_SAVING_MS;
  if (idle) powerManager.setPowerSaving(true);  // Lower CPU frequency after extended inactivity
  loopdeadline::Deadline next(static_cast<uint32_t>(loopStartTime));
  if (!idle) next.at(static_cast<uint32_t>(lastActivityTime + HalPowerManager::IDLE_POWER_SAVING_MS));
  const unsigned long sleepTimeoutMs = SETTINGS.getSleepTimeoutMs();
  if (sleepTimeoutMs > 0 && !pomodoro::preventsSleep()) next.at(static_cast<uint32_t>(lastActivityTime + sleepTimeoutMs));
  if (activityManager.preventAutoSleep()) next.at(static_cast<uint32_t>(HalDisplay::lastInputAt() + kIdleAfterMs));
#if LOG_LEVEL >= 2
  next.every(static_cast<uint32_t>(lastMemPrint), 10000);
#endif
  bobo::app::addCaptionDeadlines(next);  // the sync caption's poll and its display (app/SharedApp.h)
  uint32_t capMs = idle ? 50 : 10;
  const uint32_t sampleMs = bobo::input::nextSampleMs();
  if (sampleMs < capMs) capMs = sampleMs;
  // An event-queue backend (SiFli, host) hands over the event that ended the wait: it goes to the frame layer,
  // which the next pass's update() latches with the rest of the queue. ESP32: a Wake, dispatch() is empty.
  bobo::input::Event event;
  if (bobo::input::poll(event, next.waitMs(static_cast<uint32_t>(bobo::time::millis()), capMs))) bobo::input::dispatch(event);
#else
  // Add delay at the end of the loop to prevent tight spinning
  // When an activity requests skip loop delay (e.g., webserver running), use yield() for faster response
  // Otherwise, use longer delay to save power
  if (skipLoopDelay) {
    powerManager.setPowerSaving(false);  // Make sure we're at full performance when skipLoopDelay is requested
    yield();                             // Give FreeRTOS a chance to run tasks, but return immediately
  } else {
    if (bobo::time::millis() - lastActivityTime >= HalPowerManager::IDLE_POWER_SAVING_MS) {
      // If we've been inactive for a while, increase the delay to save power
      powerManager.setPowerSaving(true);  // Lower CPU frequency after extended inactivity
      // Sleep in short slices and wake the poll as soon as a button contact closes.
      // InputManager commits a press only when two consecutive polls agree, so a
      // press shorter than one 50 ms sleep could land in a single sample and be lost.
      const unsigned long idleStart = bobo::time::millis();
      while (bobo::time::millis() - idleStart < 50) {
        bobo::time::delay(10);
        if (bobo::input::rawInputActive()) break;
      }
    } else {
      // Short delay to prevent tight loop while still being responsive
      bobo::time::delay(10);
    }
  }
#endif
}
