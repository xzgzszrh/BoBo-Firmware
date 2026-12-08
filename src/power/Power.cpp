#include "Power.h"

#include <Arduino.h>
#include <BatteryMonitor.h>
#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <HalCharger.h>
#include <HalDisplay.h>
#include <bobo/input.h>
#include <HalPowerManager.h>
#include <I18n.h>
#include <Logging.h>
#if !(defined(BOBO_PLATFORM_SIFLI) && BOBO_PLATFORM_SIFLI)
#include <PowerManager.h>  // freeink::PowerManager (FreeInk SDK, ESP32 boards): PWR:STAT's shared-INT counter
#endif
#include <bobo/net_wifi.h>
#include <bobo/mem.h>
#include <esp_sleep.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "activities/Activity.h"
#include "activities/boot_sleep/SleepActivity.h"
#include "activities/ActivityManager.h"
#include "activities/RenderLock.h"
#include "activities/reader/ReaderUtils.h"
#include "audio/BluetoothAudio.h"
#include "components/ButtonDevice.h"
#include "components/UITheme.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include <bobo/time.h>
namespace power {
namespace {

// SiFli shares Plus UI paths, not its ESP standby HAL or its serial diagnostics.
#if FREEINK_DEVICE_METALIO_EINK4PLUS && !(defined(BOBO_PLATFORM_SIFLI) && BOBO_PLATFORM_SIFLI)
#define BOBO_ESP_METALIO_PLUS 1
#else
#define BOBO_ESP_METALIO_PLUS 0
#endif

// --- Power key -----------------------------------------------------------------
// The vendor's kPowerLongPressMs (power_policy.h): well below a forced cut-off
// in the power switch itself.
constexpr unsigned long kOffHoldMs = 3000;
constexpr unsigned long kPromptMs = 1000;
#if BOBO_BUTTON_UI
constexpr unsigned long kClickMaxMs = 450;
#endif
// Metalio shares the button-board hold UI, not its short-click action.
// SiFli too: the same card (bar, seconds left, 松开：息屏).
#if BOBO_BUTTON_UI || FREEINK_DEVICE_METALIO_EINK4 || FREEINK_DEVICE_METALIO_EINK4PLUS || \
    (defined(BOBO_PLATFORM_SIFLI) && BOBO_PLATFORM_SIFLI)
#define BOBO_POWER_HOLD_CARD 1
#else
#define BOBO_POWER_HOLD_CARD 0
#endif
#if BOBO_POWER_HOLD_CARD
constexpr unsigned long kHoldCardTickMs = 400;
unsigned long lastPromptDrawMs = 0;
unsigned long lastCardCostMs = 0;  // how long the last card took to reach the glass (its refresh is synchronous)
#endif
// On USB the deep-sleep fallback of a PWR:KEY test wakes again by itself.
constexpr uint8_t kTestWakeSeconds = 10;

bool prompted = false;
unsigned long simStart = 0;  // PWR:KEY:<ms> stands in for a physical hold
unsigned long simMs = 0;

#if BOBO_POWER_HOLD_CARD
// The button-board card (e6-power-device.png): refresh only the glass, never the retained Quick Resume frame.
void drawHoldCard(GfxRenderer& renderer, const unsigned long held) {
  RenderLock lock;
  const GfxRenderer::Orientation savedOri = renderer.getOrientation();
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  const int cardW = std::min(w - ui::px(80), ui::px(440));
  // Only a button board has the extra click-action footer.
  const int cardH = ui::px(32 + 22 + 16 + 12 + 22 + 24) + renderer.getLineHeight(UI_12_FONT_ID) +
                    renderer.getLineHeight(SMALL_FONT_ID) + renderer.getLineHeight(UI_10_FONT_ID) +
                    (buttonui::kEnabled ? ui::px(20 + 16) + renderer.getLineHeight(SMALL_FONT_ID) : 0);
  const int cardX = (w - cardW) / 2;
  const int cardY = (h - cardH) / 2 - ui::px(16);
  const size_t bytes = renderer.getRegionByteSize(0, cardY, w, cardH);
  auto* saved = static_cast<uint8_t*>(bobo::mem::alloc(bytes, bobo::mem::Psram));
  if (!saved || !renderer.copyRegionToBuffer(0, cardY, w, cardH, saved, bytes)) {
    bobo::mem::free(saved);
    renderer.setOrientation(savedOri);
    return;  // Skip this tick rather than leave a card in the reader's saved page.
  }
  const int border = ui::px(3);
  const int radius = ui::px(18);
  renderer.fillRoundedRect(cardX, cardY, cardW, cardH, radius, Color::Black);
  renderer.fillRoundedRect(cardX + border, cardY + border, cardW - border * 2, cardH - border * 2,
                           std::max(1, radius - border), Color::White);

  int y = cardY + ui::px(32);
  renderer.drawCenteredText(UI_12_FONT_ID, y, tr(STR_PWR_HOLD_OFF), true, EpdFontFamily::BOLD);
  y += renderer.getLineHeight(UI_12_FONT_ID) + ui::px(22);

  const int barW = std::min(cardW - ui::px(64), ui::px(280));
  const int barH = ui::px(16);
  const int barX = (w - barW) / 2;
  const int barBorder = ui::px(2);
  renderer.fillRoundedRect(barX, y, barW, barH, barH / 2, Color::Black);
  renderer.fillRoundedRect(barX + barBorder, y + barBorder, barW - barBorder * 2, barH - barBorder * 2,
                           std::max(1, barH / 2 - barBorder), Color::White);
  const unsigned long span = kOffHoldMs - kPromptMs;
  const unsigned long elapsed = held > kPromptMs ? std::min(held - kPromptMs, span) : 0;
  const int fillW = static_cast<int>(static_cast<uint64_t>(barW - barBorder * 2) * elapsed / span);
  if (fillW > 0) {
    renderer.fillRoundedRect(barX + barBorder, y + barBorder, fillW, barH - barBorder * 2,
                             std::max(1, barH / 2 - barBorder), Color::Black);
  }
  y += barH + ui::px(12);

  const unsigned long remainMs = held < kOffHoldMs ? (kOffHoldMs - held) : 0;
  const int remainSec = std::max(1, static_cast<int>((remainMs + 999) / 1000));
  char secBuf[32];
  snprintf(secBuf, sizeof(secBuf), tr(STR_PWR_HOLD_SEC_FMT), remainSec);
  renderer.drawCenteredText(SMALL_FONT_ID, y, secBuf, true);
  y += renderer.getLineHeight(SMALL_FONT_ID) + ui::px(22);

  // A release before the 3 s locks on every board with this card (Metalio too: pollKey()).
  renderer.drawCenteredText(UI_10_FONT_ID, y, tr(STR_PWR_RELEASE_SLEEP), true, EpdFontFamily::BOLD);
#if BOBO_BUTTON_UI
  y += renderer.getLineHeight(UI_10_FONT_ID) + ui::px(20);

  renderer.fillRect(cardX + ui::px(20), y, cardW - ui::px(40), ui::px(1), true);
  y += ui::px(16);
#if defined(BOBO_LITE) && BOBO_LITE
  // BoBoLite: the click records a 闪念胶囊 (ActivityManager::openPetFromPowerKey); a voice chat does not fit.
  renderer.drawCenteredText(SMALL_FONT_ID, y, tr(STR_PWR_CLICK_CAPSULE), true);
#else
  renderer.drawCenteredText(SMALL_FONT_ID, y, tr(STR_PWR_CLICK_PET), true);
#endif
#endif

  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
  renderer.copyBufferToRegion(0, cardY, w, cardH, saved, bytes);
  bobo::mem::free(saved);
  renderer.setOrientation(savedOri);
}
#else

// The prompt goes on the glass only: the frame under it is put back right
// after, so a lock screen that keeps the frame (Quick Resume) shows no popup
// and any later paint clears it.
void drawHoldPrompt(GfxRenderer& renderer) {
  RenderLock lock;
  // In the reader the popup follows the page orientation (as SleepActivity's).
  const bool reader = activityManager.isReaderActivity();
  if (reader) ReaderUtils::applyOrientation(renderer, SETTINGS.orientation);
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  const size_t bytes = static_cast<size_t>(w) * h / 8;
  auto* saved = static_cast<uint8_t*>(bobo::mem::alloc(bytes, bobo::mem::Psram));
  const bool kept = saved && renderer.readFramebufferRegion(0, 0, w, h, saved, bytes) > 0;
  GUI.drawPopup(renderer, tr(STR_PWR_HOLD_HINT));
  if (kept) renderer.writeFramebufferRegion(0, 0, w, h, saved);
  bobo::mem::free(saved);
  if (reader) renderer.setOrientation(GfxRenderer::Orientation::Portrait);
}
#endif

bool offShown = false;

// 已关机: plain black on white in one full refresh, so an off device can't be
// taken for a locked one (whose lock screen stays up too).
class PowerOffActivity final : public Activity {
 public:
  PowerOffActivity(GfxRenderer& renderer, MappedInputManager& input) : Activity("PowerOff", renderer, input) {}
  void onEnter() override {
    Activity::onEnter();
    // As goToSleep(): the render task stays out while this frame is drawn, and
    // a frame it still has on the glass ends first.
    RenderLock lock;
    display.waitRefreshComplete();
#if FREEINK_DEVICE_METALIO_EINK4 || FREEINK_DEVICE_METALIO_EINK4PLUS
    SleepActivity::drawBoBoWallpaper(renderer, false);
#else
    display.setInverted(false);
    renderer.setOrientation(GfxRenderer::Orientation::Portrait);
    renderer.clearScreen();
    const int mid = renderer.getScreenHeight() / 2;
    renderer.drawCenteredText(UI_12_FONT_ID, mid - renderer.getLineHeight(UI_12_FONT_ID), tr(STR_PWR_OFF), true,
                              EpdFontFamily::BOLD);
    renderer.drawCenteredText(UI_10_FONT_ID, mid + 12, tr(STR_PWR_OFF_HINT));
    renderer.displayBuffer(HalDisplay::FULL_REFRESH);
#endif
    display.waitRefreshComplete();
    offShown = true;
  }
};

// --- PWR:STAT ------------------------------------------------------------------
void printStat() {
  static const BatteryMonitor monitor;
  uint16_t soc = 0;
  const int socRaw = monitor.readPercentageChecked(soc) ? soc : -1;
  logSerial.printf("PWR:STAT battery mv=%u ma=%d ma60=%d soc_raw=%d pct=%u charging=%d\n",
                   powerManager.batteryMillivolts(), powerManager.batteryCurrentMa(), powerManager.batteryAverageMa(),
                   socRaw, powerManager.getBatteryPercentage(), powerManager.isCharging() ? 1 : 0);
  charger::Status chg;
  if (charger::read(chg)) {
    const charger::Status& was = charger::atBoot();
    logSerial.printf(
        "PWR:STAT charger vreg=%u ichg=%u iindpm=%u iterm=%u stat=%s en_term=%d en_chg=%d hiz=%d wdt=%d "
        "(boot: vreg=%u ichg=%u iindpm=%u iterm=%u wdt=%d)\n",
        chg.vregMv, chg.ichgMa, chg.iindpmMa, chg.itermMa, charger::statName(chg.chgStat), (chg.ctrl0 >> 2) & 1,
        (chg.ctrl1 >> 5) & 1, (chg.ctrl1 >> 4) & 1, chg.ctrl1 & 3, was.vregMv, was.ichgMa, was.iindpmMa, was.itermMa,
        was.ctrl1 & 3);
  } else {
    logSerial.println("PWR:STAT charger none");
  }
  int mainPwr = -1, screenPwr = -1, expanderInt = -1;
#if FREEINK_DEVICE_METALIO_EINK4
  uint16_t latch = 0;
  if (freeink::metalio::readRegister(2, latch)) {
    mainPwr = (latch >> freeink::metalio::PIN_MAIN_POWER) & 1;
    screenPwr = (latch >> freeink::metalio::PIN_SCREEN_SD_POWER) & 1;
  }
  expanderInt = digitalRead(freeink::metalio::EXPANDER_INT_GPIO);
#endif
#if BOBO_ESP_METALIO_PLUS
  expanderInt = mplus_shared_int_level();  // GPIO2: the expander INT wired-AND with the SC7A20H's INT1
#endif
  logSerial.printf("PWR:STAT system cpu=%u wifi_mode=%d wifi_status=%d main_pwr=%d screen_pwr=%d bt_task=%d int=%d\n",
                   static_cast<unsigned>(getCpuFrequencyMhz()), static_cast<int>(bobo::net::wifi::mode()),
                   static_cast<int>(bobo::net::wifi::status()), mainPwr, screenPwr, bt::serviceRunning() ? 1 : 0, expanderInt);
  logSerial.printf("PWR:STAT boot reset=%s wake=%d uptime=%lus\n", HalPowerManager::resetReason(),
                   static_cast<int>(esp_sleep_get_wakeup_cause()), bobo::time::millis() / 1000);
#if !(defined(BOBO_PLATFORM_SIFLI) && BOBO_PLATFORM_SIFLI)
  // Since the last cold boot (RTC memory): wakes sent back to sleep with no verified key press (held_low:
  // the Plus's wake line still low), re-arm wakes, and sleeps that found the Plus's line low. ESP32 deep sleep
  // only; SiFli's sleep and wake counters are on its console (bobo_power).
  const HalPowerManager::WakeStats ws = powerManager.wakeStats();
  logSerial.printf("PWR:STAT sleep armed=%s false_wakes=%u held_low=%u rearm=%u int_low_sleeps=%u\n",
                   HalPowerManager::lastSleepArmName(), static_cast<unsigned>(ws.falseWakes),
                   static_cast<unsigned>(ws.heldLow), static_cast<unsigned>(ws.rearmWakes),
                   static_cast<unsigned>(freeink::PowerManager::sharedIntLowSleeps()));
#endif
#if BOBO_ESP_METALIO_PLUS
  // The standby window a lock runs in before the power IC cuts the battery (left=-1: none running).
  logSerial.printf("PWR:STAT standby window=%lus left=%lds\n", static_cast<unsigned long>(powerManager.standbySeconds()),
                   static_cast<long>(powerManager.standbyLeftSeconds()));
#endif
}

}  // namespace

KeyAction pollKey(GfxRenderer& renderer, const unsigned long lockMs) {
  const unsigned long now = bobo::time::millis();
  const bool simulated = simMs != 0;
  const bool pressed = simulated ? now - simStart < simMs : bobo::input::isPressed(bobo::input::BTN_POWER);
  const unsigned long held = simulated ? std::min(now - simStart, simMs) : bobo::input::getPowerButtonHeldTime();
  if (pressed) {
    if (held >= kOffHoldMs) {
      prompted = false;
      simMs = 0;
      LOG_INF("PWR", "power key held %lums: power off", held);
      return KeyAction::Off;
    }
#if BOBO_POWER_HOLD_CARD
    // Again every kHoldCardTickMs, unless that refresh would still run at the power-off (a slow one: a grey page's
    // GL16 overlay on SiFli takes ~1.8 s) - the 3 s do not wait for a card.
    if (held >= kPromptMs &&
        (!prompted || (held - lastPromptDrawMs >= kHoldCardTickMs && held + lastCardCostMs < kOffHoldMs))) {
      prompted = true;
      lastPromptDrawMs = held;
      const unsigned long drawStart = bobo::time::millis();
      drawHoldCard(renderer, held);
      lastCardCostMs = bobo::time::millis() - drawStart;
    }
#else
    if (!prompted && held >= kPromptMs) {
      prompted = true;
      drawHoldPrompt(renderer);
    }
#endif
    return KeyAction::None;
  }
  const bool wasPrompted = prompted;
  prompted = false;
  const bool released = simulated || bobo::input::wasReleased(bobo::input::BTN_POWER);
  simMs = 0;
  if (!released) {
    if (wasPrompted) activityManager.requestUpdate();
    return KeyAction::None;
  }
#if BOBO_BUTTON_UI
  (void)lockMs;
  if (wasPrompted || held >= kPromptMs) return KeyAction::Lock;
  return held < kClickMaxMs ? KeyAction::Click : KeyAction::None;
#else
#if BOBO_POWER_HOLD_CARD
  // Metalio: released between the card (1 s) and the power-off (3 s) it locks, as a shorter press does.
  // It used to cancel, which left a device its user believed locked awake until the auto-sleep. The lock
  // screen replaces the card (drawn on the glass only).
  if (wasPrompted || held >= kPromptMs) return KeyAction::Lock;
#endif
  if (held >= lockMs) return KeyAction::Lock;
  if (wasPrompted) activityManager.requestUpdate();
  return KeyAction::None;
#endif
}

void showOffScreen(GfxRenderer& renderer, MappedInputManager& input) {
  offShown = false;
  activityManager.replaceActivity(std::make_unique<PowerOffActivity>(renderer, input));
  // The switch waits while a paint holds the render lock (ActivityManager::loop());
  // the caller powers off right after, so retry until the frame is up (3 s at most).
  for (int i = 0; i < 150 && !offShown; ++i) {
    activityManager.loop();
    if (!offShown) bobo::time::delay(20);
  }
}

void serialCommand(const char* arg, GfxRenderer& renderer, MappedInputManager& input) {
  if (!strcmp(arg, "STAT")) {
    printStat();
  } else if (!strncmp(arg, "KEY:", 4)) {
    simMs = strtoul(arg + 4, nullptr, 10);
    simStart = bobo::time::millis();
    powerManager.setTestWake(kTestWakeSeconds);
    logSerial.printf("PWR:KEY %lums\n", simMs);
  } else if (!strcmp(arg, "OFFSCREEN")) {
    activityManager.replaceActivity(std::make_unique<PowerOffActivity>(renderer, input));
    logSerial.println("PWR:OFFSCREEN");
#if BOBO_ESP_METALIO_PLUS
  } else if (!strncmp(arg, "STANDBY:", 8)) {
    // The Plus's standby window for the next locks, until a cold boot (0: the 30 min default; a window
    // set here that ends on USB wakes up once, so the bench sees it end).
    powerManager.setStandbySeconds(strtoul(arg + 8, nullptr, 10));
    logSerial.printf("PWR:STANDBY %lus\n", static_cast<unsigned long>(powerManager.standbySeconds()));
  } else if (!strcmp(arg, "LOCK")) {
    // A 600 ms press with no test wake: the lock sleeps until the key or its standby window ends.
    simMs = 600;
    simStart = bobo::time::millis();
    logSerial.println("PWR:LOCK");
#endif
  } else {
#if BOBO_ESP_METALIO_PLUS
    logSerial.println("PWR_ERR:STAT|KEY:<ms>|OFFSCREEN|STANDBY:<s>|LOCK");
#else
    logSerial.println("PWR_ERR:STAT|KEY:<ms>|OFFSCREEN");
#endif
  }
}

}  // namespace power
