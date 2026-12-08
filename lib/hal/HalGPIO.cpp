#include <BoardConfig.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <HalStatusLed.h>
#include <Logging.h>
#include <PowerManager.h>
#include <esp_sleep.h>

// Global HalGPIO instance
HalGPIO gpio;

void HalGPIO::begin() { inputMgr.begin(); }

#if !defined(BOBO_DEV_TOOLS) || BOBO_DEV_TOOLS
#define BOBO_DEV_KEY(mask, index) (((mask) >> (index)) & 1u)
void HalGPIO::devPress(const uint8_t buttonIndex, const uint32_t holdMs) {
  if (buttonIndex >= 8) return;
  devDown |= static_cast<uint8_t>(1u << buttonIndex);
  devReleaseAt = millis() + holdMs;
}
#else
#define BOBO_DEV_KEY(mask, index) 0
#endif

void HalGPIO::update() {
  inputMgr.update();
#if !defined(BOBO_DEV_TOOLS) || BOBO_DEV_TOOLS
  if (devDown && static_cast<long>(millis() - devReleaseAt) >= 0) devDown = 0;
  devPressedEdges = devDown & ~devPrev;
  devReleasedEdges = devPrev & ~devDown;
  if (devPressedEdges) devPressedAt = millis();
  if (devReleasedEdges) devHeldMs = millis() - devPressedAt;
  devPrev = devDown;
#endif
  const uint8_t pageButtons = inputMgr.capacitivePageButtonMask();
  capacitivePagePressed = (pageButtons & ~previousCapacitivePageButtons) != 0;
  previousCapacitivePageButtons = pageButtons;
  powerManager.update();  // the ~1 s battery sample that isUsbConnected() reads
  const bool connected = isUsbConnected();
  usbStateChanged = (connected != lastUsbConnected);
  lastUsbConnected = connected;
  statusled::update(connected);  // the board's RGB status LED (JianShu Y1); a no-op elsewhere
}

bool HalGPIO::wasUsbStateChanged() const { return usbStateChanged; }

InputManager::SourceFrame HalGPIO::buttonSources() const { return inputMgr.buttonSources(); }

bool HalGPIO::isPressed(uint8_t buttonIndex) const {
  return inputMgr.isPressed(buttonIndex) || BOBO_DEV_KEY(devDown, buttonIndex);
}

bool HalGPIO::wasPressed(uint8_t buttonIndex) const {
  return inputMgr.wasPressed(buttonIndex) || BOBO_DEV_KEY(devPressedEdges, buttonIndex);
}

bool HalGPIO::wasAnyPressed() const {
#if !defined(BOBO_DEV_TOOLS) || BOBO_DEV_TOOLS
  if (devPressedEdges) return true;
#endif
  return inputMgr.wasAnyPressed();
}

bool HalGPIO::wasReleased(uint8_t buttonIndex) const {
  return inputMgr.wasReleased(buttonIndex) || BOBO_DEV_KEY(devReleasedEdges, buttonIndex);
}

bool HalGPIO::wasAnyReleased() const {
#if !defined(BOBO_DEV_TOOLS) || BOBO_DEV_TOOLS
  if (devReleasedEdges) return true;
#endif
  return inputMgr.wasAnyReleased();
}

bool HalGPIO::rawInputActive() {
  if (inputMgr.isPowerButtonPhysicallyPressed()) return true;
#if FREEINK_CAP_TOUCH
  // A touch-down (the controller's INT fired): read it now, not after the idle slice.
  if (inputMgr.touchInterruptPending()) return true;
#endif
  InputManager::ButtonAdcSample g1{}, g2{};
  inputMgr.readButtonAdc(g1, g2);
  // The E39P1 ladder's idle level follows the battery (its LDO drops out), so ask
  // for a classified key rather than a reading below the rail.
  if (BoardConfig::ACTIVE.inputStyle == BoardConfig::InputStyle::E39P1AdcLadder) return g1.button >= 0;
  // The Xteink ladder idles at the ADC full-scale rail (~4095); every button band sits below 3900.
  constexpr int kIdleRailMin = 4000;
  return (g1.raw >= 0 && g1.raw < kIdleRailMin) || (g2.raw >= 0 && g2.raw < kIdleRailMin);
}

unsigned long HalGPIO::getHeldTime() const {
#if !defined(BOBO_DEV_TOOLS) || BOBO_DEV_TOOLS
  if (devDown) return millis() - devPressedAt;
  if (devReleasedEdges) return devHeldMs;
#endif
  return inputMgr.getHeldTime();
}

unsigned long HalGPIO::getPowerButtonHeldTime() const { return inputMgr.getPowerButtonHeldTime(); }

bool HalGPIO::hasTouch() const { return inputMgr.hasTouch(); }

bool HalGPIO::hasHomeKey() const { return BoardConfig::hasHomeKey(); }

bool HalGPIO::wasHomeKeyPressed() const { return inputMgr.wasHomeKeyPressed(); }

bool HalGPIO::wasHomeKeyTapped() const { return inputMgr.wasHomeKeyTapped(); }

bool HalGPIO::wasHomeKeyLongPressed() const { return inputMgr.wasHomeKeyLongPressed(); }

bool HalGPIO::wasTouchTap(float& nx, float& ny) const { return inputMgr.wasTouchTap(nx, ny); }

bool HalGPIO::wasTouchDown(float& nx, float& ny) const { return inputMgr.wasTouchPressedAt(nx, ny); }

bool HalGPIO::wasTouchReleased() const { return inputMgr.wasTouchReleased(); }

bool HalGPIO::isTouchTapCandidate(float& nx, float& ny, unsigned long& heldMs) const {
  return inputMgr.isTouchTapCandidate(nx, ny, heldMs);
}

bool HalGPIO::isTouchHeldAt(float& nx, float& ny) const { return inputMgr.isTouchHeldAt(nx, ny); }

bool HalGPIO::wasTouchLongPress(float& nx, float& ny) const { return inputMgr.wasTouchLongPress(nx, ny); }

void HalGPIO::suppressTouchContact() { inputMgr.suppressTouchContact(); }

unsigned long HalGPIO::lastTouchHeldMs() const { return inputMgr.lastTouchHeldMs(); }

bool HalGPIO::wasSwipe(float& nxStart, float& nyStart, float& nxEnd, float& nyEnd) const {
  return inputMgr.wasSwipe(nxStart, nyStart, nxEnd, nyEnd);
}

bool HalGPIO::wasTouchActivity() const { return inputMgr.wasTouchActivity(); }

void HalGPIO::setSharedConfirmPowerShortPressEmitsPower(const bool enabled) {
  InputManager::setSharedConfirmPowerShortPressEmitsPower(enabled);
}

// The X4 Pro / X4 Classic carry page keys on the case edge, and so does the E39P1
// (one side key on each edge). The Plus page keys are the side volume rocker and
// the cover-glass keys.
bool HalGPIO::hasEdgeSideButtons() const {
  return BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX4Pro ||
         BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX4Classic ||
         BoardConfig::ACTIVE.board == BoardConfig::Board::E39P1 ||
         BoardConfig::ACTIVE.board == BoardConfig::Board::E39P1_42;
}

bool HalGPIO::verifyPowerButtonWakeup() {
  wakeLineHeldLow_ = false;
#if FREEINK_DEVICE_METALIO_EINK4PLUS
  if (BoardConfig::isMetalioEInk4Plus()) {
    // Any low on GPIO2 wakes the Plus. The key down when the board came up (the earliest sample, before
    // the card and the settings) or over the next ~40 ms is a press.
    uint8_t keys = 0;
    if (mplus_boot_keys(&keys) && (keys & MPLUS_KEY_POWER)) return true;
    for (int i = 0; i < 4; ++i) {
      if (mplus_try_read_keys(&keys) && (keys & MPLUS_KEY_POWER)) return true;
      delay(10);
    }
    // Key up, both ports read: the expander has let go of the line. Still low, something else holds it.
    uint8_t port = 0;
    mplus_io_read_port(0, &port);
    mplus_io_read_port(1, &port);
    delayMicroseconds(500);
    wakeLineHeldLow_ = mplus_shared_int_level() == 0;
    return false;
  }
#endif
  // A power button behind the IO expander has no GPIO to sample.
  if (BoardConfig::ACTIVE.input.power < 0) {
    return true;
  }

  constexpr unsigned long POWER_WAKE_STABILITY_MS = 10;
  const bool heldAtFirstSample = inputMgr.isPowerButtonPhysicallyPressed();
  const unsigned long sampleStart = millis();
  inputMgr.update();
  while (millis() - sampleStart < POWER_WAKE_STABILITY_MS || inputMgr.isDebouncePending()) {
    delay(1);
    inputMgr.update();
  }
  return heldAtFirstSample && inputMgr.isPowerButtonPhysicallyPressed();
}

bool HalGPIO::isRearmWake() const {
  if (esp_reset_reason() != ESP_RST_DEEPSLEEP) return false;
  using Arm = freeink::PowerManager::SleepArm;
  const auto cause = esp_sleep_get_wakeup_cause();
  const Arm arm = freeink::PowerManager::lastSleepArm();
  const bool retry = arm == Arm::IntRetry && cause == ESP_SLEEP_WAKEUP_TIMER;
  // Armed for the release of a key held when sleep began (PowerManager::deepSleepUntilPowerButton).
  const bool release =
      arm == Arm::KeyRelease && (cause == ESP_SLEEP_WAKEUP_GPIO || cause == ESP_SLEEP_WAKEUP_EXT1);
  if (!retry && !release) return false;
#if FREEINK_DEVICE_METALIO_EINK4PLUS
  uint8_t keys = 0;
  if (BoardConfig::isMetalioEInk4Plus() && mplus_boot_keys(&keys) && (keys & MPLUS_KEY_POWER)) return false;
#endif
  return !inputMgr.isPowerButtonPhysicallyPressed();
}

bool HalGPIO::isUsbConnected() const {
#if FREEINK_DEVICE_JIANSHU_Y1
  // VBUS through a 510k/510k divider: ~2.5 V with USB, which a digital read
  // sits right on. Vendor thresholds: <= 400 mV unplugged, 1800-3100 mV powered.
  if (BoardConfig::isJianshuY1() && BoardConfig::ACTIVE.usbDetect >= 0) {
    const uint32_t mv = analogReadMilliVolts(BoardConfig::ACTIVE.usbDetect);
    return mv >= 1800 && mv <= 3100;
  }
#endif
  if (BoardConfig::ACTIVE.usbDetect >= 0) {
    return digitalRead(BoardConfig::ACTIVE.usbDetect) == HIGH;
  }
  // No digital USB-detect line: the charging state of HalPowerManager's
  // battery sampler (cached, no I2C here). Caveat: a full battery on USB
  // reads as "not connected".
  return powerManager.isCharging();
}

bool HalGPIO::coldBootImpliesPowerButton() const {
  // Both Metalio boards (the Plus power IC included) boot on any cold boot.
  return false;
}

HalGPIO::WakeupReason HalGPIO::getWakeupReason() const {
  const auto wakeupCause = esp_sleep_get_wakeup_cause();
  const auto resetReason = esp_reset_reason();

  const bool usbConnected = isUsbConnected();

  if (resetReason == ESP_RST_DEEPSLEEP &&
      (wakeupCause == ESP_SLEEP_WAKEUP_GPIO || wakeupCause == ESP_SLEEP_WAKEUP_EXT1)) {
    return WakeupReason::PowerButton;
  }
  // The Plus's retry timer for a held-low wake line stands in for its key (isRearmWake() has sent the
  // wake back already when the key is up).
  if (resetReason == ESP_RST_DEEPSLEEP && wakeupCause == ESP_SLEEP_WAKEUP_TIMER &&
      freeink::PowerManager::lastSleepArm() == freeink::PowerManager::SleepArm::IntRetry) {
    return WakeupReason::PowerButton;
  }
  if (wakeupCause == ESP_SLEEP_WAKEUP_UNDEFINED && resetReason == ESP_RST_POWERON && !usbConnected &&
      coldBootImpliesPowerButton()) {
    return WakeupReason::PowerButton;
  }
  if (wakeupCause == ESP_SLEEP_WAKEUP_UNDEFINED && resetReason == ESP_RST_UNKNOWN && usbConnected) {
    return WakeupReason::AfterFlash;
  }
  if (wakeupCause == ESP_SLEEP_WAKEUP_UNDEFINED && resetReason == ESP_RST_POWERON && usbConnected) {
    return WakeupReason::AfterUSBPower;
  }
  return WakeupReason::Other;
}
