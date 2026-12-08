#include <HalDisplay.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <Logging.h>

#include <algorithm>
#include <atomic>
#include <bobo/os.h>

// Global HalDisplay instance
HalDisplay display;

namespace {
#if FREEINK_DRIVER_EPDIY
// Upstream crosspoint feat-metalio-eink4plus (HalPowerManager::begin): EPDiy's
// two line producers keep the S31 LCD stream fed only at full CPU speed. The
// render task holds a power Lock; draws from elsewhere (sleep screens, previews,
// popups) restore full speed here, or the stream underruns (0x400).
inline void ensureDrawSpeed() { powerManager.setPowerSaving(false); }
#else
inline void ensureDrawSpeed() {}
#endif
}  // namespace

namespace {
std::atomic<uint32_t> s_lastInputAt{0};  // millis() of the last user input (0: none since boot)
// SSD1677 panel power timing. Upstream crosspoint's model: rails stay up while
// in use, the driver parks the border and powers down at deep sleep, and main.cpp
// powers the panel down after 30 s without input on screens that block auto-sleep.
// No settle delay before sleep.
std::atomic<uint32_t> s_idleParkMs{0};
std::atomic<uint32_t> s_sleepSettleMs{0};
constexpr uint32_t kMaxSleepSettleMs = 60000;

constexpr const char* kModeName[] = {"full", "half", "fast"};
}  // namespace

// Holds the recursive panel mutex for one HalDisplay call (calls nest).
class PanelGuard {
 public:
  explicit PanelGuard(const HalDisplay& display) : mutex_(display.panelMutex_) {
    bobo::os::rmutex_lock(mutex_);
  }
  ~PanelGuard() { bobo::os::rmutex_unlock(mutex_); }
  PanelGuard(const PanelGuard&) = delete;
  PanelGuard& operator=(const PanelGuard&) = delete;

 private:
  bobo::os::RecursiveMutexHandle mutex_;
};

// Pins come from the active board profile; the constructor arguments are unused.
HalDisplay::HalDisplay() : einkDisplay(-1, -1, -1, -1, -1, -1), panelMutex_(bobo::os::rmutex_create()) {}

HalDisplay::~HalDisplay() {}

HalDisplay::Controller HalDisplay::getController() const { return BoardConfig::ACTIVE.displayController; }

void HalDisplay::begin(bool seamless) {
  PanelGuard guard(*this);
  asleep_ = false;
  einkDisplay.begin();

  if (seamless) {
    einkDisplay.skipInitialResync();
    return;
  }
  // Request resync after specific wakeup events to ensure clean display state.
  const auto wakeupReason = gpio.getWakeupReason();
  if (wakeupReason == HalGPIO::WakeupReason::PowerButton || wakeupReason == HalGPIO::WakeupReason::AfterFlash ||
      wakeupReason == HalGPIO::WakeupReason::Other) {
    einkDisplay.requestResync();
  }
}

void HalDisplay::noteInput() { s_lastInputAt.store(millis(), std::memory_order_relaxed); }

uint32_t HalDisplay::lastInputAt() { return s_lastInputAt.load(std::memory_order_relaxed); }

void HalDisplay::clearScreen(uint8_t color) const { einkDisplay.clearScreen(color); }

void HalDisplay::drawImage(const uint8_t* imageData, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                           bool fromProgmem) const {
  einkDisplay.drawImage(imageData, x, y, w, h, fromProgmem);
}

void HalDisplay::drawImageTransparent(const uint8_t* imageData, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                                      bool fromProgmem) const {
  einkDisplay.drawImageTransparent(imageData, x, y, w, h, fromProgmem);
}

EInkDisplay::RefreshMode convertRefreshMode(HalDisplay::RefreshMode mode) {
  switch (mode) {
    case HalDisplay::FULL_REFRESH:
      return EInkDisplay::FULL_REFRESH;
    case HalDisplay::HALF_REFRESH:
      return EInkDisplay::HALF_REFRESH;
    case HalDisplay::FAST_REFRESH:
    default:
      return EInkDisplay::FAST_REFRESH;
  }
}

void HalDisplay::displayBuffer(HalDisplay::RefreshMode mode, bool turnOffScreen) {
  PanelGuard guard(*this);
  if (asleep_) return;
  ensureDrawSpeed();
  const uint32_t start = millis();
  einkDisplay.displayBuffer(convertRefreshMode(mode), turnOffScreen);
  noteRefresh();
  LOG_DBG("EPD", "%s done=%lu", kModeName[mode], static_cast<unsigned long>(millis() - start));
}

void HalDisplay::setPanelPowerTiming(uint32_t idleMs, uint32_t settleMs) {
  s_idleParkMs.store(idleMs, std::memory_order_relaxed);
  s_sleepSettleMs.store(std::min(settleMs, kMaxSleepSettleMs), std::memory_order_relaxed);
}

uint32_t HalDisplay::idleParkMs() { return s_idleParkMs.load(std::memory_order_relaxed); }

uint32_t HalDisplay::sleepSettleMs() { return s_sleepSettleMs.load(std::memory_order_relaxed); }

void HalDisplay::tickIdlePark() {
#if FREEINK_DRIVER_SSD1677
  const uint32_t idleMs = idleParkMs();
  if (!idleMs) return;
  PanelGuard guard(*this);
  if (!asleep_ && !parked_ && millis() - lastRefreshAt_ >= idleMs) parkIfIdle();
#endif
}

void HalDisplay::settleBeforeSleep() {
#if FREEINK_DRIVER_SSD1677
  PanelGuard guard(*this);
  if (asleep_ || parked_) return;
  einkDisplay.waitRefreshComplete();
  const uint32_t elapsed = millis() - lastRefreshAt_;
  const uint32_t settleMs = sleepSettleMs();
  if (elapsed < settleMs) delay(settleMs - elapsed);
  parkIfIdle();
#endif
}

void HalDisplay::parkIfIdle() {
#if FREEINK_DRIVER_SSD1677
  PanelGuard guard(*this);
  if (asleep_) return;
  // Finishes a pending refresh, then drops the analog rails a FAST/gray pass left up.
  einkDisplay.controllerIdle();
  parked_ = true;
#endif
}

void HalDisplay::displayBufferAsync(HalDisplay::RefreshMode mode) {
  PanelGuard guard(*this);
  if (asleep_) return;
  ensureDrawSpeed();
  einkDisplay.displayBufferAsyncNoShadow(convertRefreshMode(mode));
  noteRefresh();
}

void HalDisplay::waitRefreshComplete() {
  PanelGuard guard(*this);
  if (asleep_) return;
  einkDisplay.waitRefreshComplete();
}

bool HalDisplay::supportsAsyncRefresh() const { return einkDisplay.supportsAsyncRefresh(); }

HalDisplay::GrayscaleCapabilities HalDisplay::grayscaleCapabilities(GrayscaleMode mode) const {
  return einkDisplay.grayscaleCapabilities(mode);
}

bool HalDisplay::supportsAsyncGrayscaleBase() const { return grayscaleCapabilities().asyncBase; }

void HalDisplay::setInverted(bool inverted) {
  PanelGuard guard(*this);
  einkDisplay.setInverted(inverted);
}

bool HalDisplay::toggleInverted() {
  PanelGuard guard(*this);
  return einkDisplay.toggleInverted();
}

bool HalDisplay::isInverted() const { return einkDisplay.isInverted(); }

void HalDisplay::deepSleep() {
  PanelGuard guard(*this);
  if (asleep_) return;
  ensureDrawSpeed();
  const uint32_t start = millis();
  einkDisplay.deepSleep();
  asleep_ = true;
#if FREEINK_DRIVER_SSD1677
  // The SSD1677 holds BUSY high while in deep sleep: proof the command landed.
  delay(2);
  LOG_INF("EPD", "off: refresh done, analog off, deep sleep in %lu ms (busy=%d)",
          static_cast<unsigned long>(millis() - start), digitalRead(BoardConfig::ACTIVE.display.busy));
#endif
}

uint8_t* HalDisplay::getFrameBuffer() const { return einkDisplay.getFrameBuffer(); }

uint8_t* HalDisplay::lendFrameBufferStorage(uint32_t* sizeOut) {
  PanelGuard guard(*this);
  return einkDisplay.lendBuildStorage(sizeOut);
}

void HalDisplay::returnFrameBufferStorage() {
  PanelGuard guard(*this);
  einkDisplay.returnBuildStorage();
}

bool HalDisplay::displayGrayscaleBase(GrayscaleMode mode, RefreshMode fallback, bool turnOffScreen) {
  PanelGuard guard(*this);
  if (asleep_) return false;
  noteRefresh();
  return einkDisplay.displayGrayscaleBase(mode, static_cast<EInkDisplay::RefreshMode>(fallback), turnOffScreen);
}

void HalDisplay::copyGrayscaleBuffers(const uint8_t* lsbBuffer, const uint8_t* msbBuffer) {
  PanelGuard guard(*this);
  einkDisplay.copyGrayscaleBuffers(lsbBuffer, msbBuffer);
}

void HalDisplay::displayGrayscaleBase(RefreshMode fallback, bool turnOffScreen) {
  PanelGuard guard(*this);
  if (asleep_) return;
  einkDisplay.displayGrayscaleBase(convertRefreshMode(fallback), turnOffScreen);
  noteRefresh();
}

void HalDisplay::preconditionGrayscale() {
  PanelGuard guard(*this);
  einkDisplay.preconditionGrayscale();
}

void HalDisplay::preconditionGrayscale(uint16_t x, uint16_t y, uint16_t w, uint16_t h) {
  PanelGuard guard(*this);
  einkDisplay.preconditionGrayscale(x, y, w, h);
}

void HalDisplay::copyGrayscaleLsbBuffers(const uint8_t* lsbBuffer) {
  PanelGuard guard(*this);
  einkDisplay.copyGrayscaleLsbBuffers(lsbBuffer);
}

void HalDisplay::copyGrayscaleMsbBuffers(const uint8_t* msbBuffer) {
  PanelGuard guard(*this);
  einkDisplay.copyGrayscaleMsbBuffers(msbBuffer);
}

void HalDisplay::cleanupGrayscaleBuffers(const uint8_t* bwBuffer) {
  PanelGuard guard(*this);
  einkDisplay.cleanupGrayscaleBuffers(bwBuffer);
}

void HalDisplay::displayGrayBuffer(bool turnOffScreen) {
  PanelGuard guard(*this);
  if (asleep_) return;
  ensureDrawSpeed();
  einkDisplay.displayGrayBuffer(turnOffScreen);
  noteRefresh();
}

void HalDisplay::writeGrayscalePlaneStrip(bool lsbPlane, const uint8_t* rows, uint16_t yStart, uint16_t numRows) {
  PanelGuard guard(*this);
  einkDisplay.writeGrayscalePlaneStrip(lsbPlane ? EInkDisplay::GRAY_PLANE_LSB : EInkDisplay::GRAY_PLANE_MSB, rows,
                                       yStart, numRows);
}

bool HalDisplay::supportsStripGrayscale() const { return grayscaleCapabilities().stripUploads; }

bool HalDisplay::combinesGrayscaleBase() const { return grayscaleCapabilities().base == GrayscaleBase::Combined; }

uint16_t HalDisplay::getDisplayWidth() const { return einkDisplay.getDisplayWidth(); }

uint16_t HalDisplay::getDisplayHeight() const { return einkDisplay.getDisplayHeight(); }

uint16_t HalDisplay::getDisplayWidthBytes() const { return einkDisplay.getDisplayWidthBytes(); }

uint32_t HalDisplay::getBufferSize() const { return einkDisplay.getBufferSize(); }

// 16-level text (see HalDisplay.h). Appended so nothing above moves. On ESP32 the reader's ink4 branch is not compiled
// (BOBO_DISPLAY_INK4); system-wide text anti-aliasing (SystemTextAa) calls these where supportsInk4() (the 4.7").
bool HalDisplay::supportsInk4() const { return einkDisplay.supportsInk4(); }

void HalDisplay::displayInk4(const uint8_t* ink, HalDisplay::RefreshMode mode, uint8_t wave) {
  PanelGuard guard(*this);
  if (asleep_) return;
  ensureDrawSpeed();
  const uint32_t start = bobo::os::now_ms();
  // EPDiy keeps no per-screen grey state: INK4_WAVE_UI is not one of its waveform / curve bits.
  einkDisplay.displayInk4(ink, convertRefreshMode(mode), static_cast<uint8_t>(wave & ~INK4_WAVE_UI));
  noteRefresh();
  LOG_DBG("EPD", "ink4 %s done=%lu", kModeName[mode], static_cast<unsigned long>(bobo::os::now_ms() - start));
}
