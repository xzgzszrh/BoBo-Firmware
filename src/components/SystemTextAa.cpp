#include "SystemTextAa.h"

#include <GfxRenderer.h>
#include <InkCanvas.h>
#include <Logging.h>
#include <bobo/os.h>
#include <bobo/sys.h>

#include <cstring>

#include "CrossPointSettings.h"

namespace {
bool g_quickMono = true;
// The reader's grey page waveform and curve (eight-grey GL, differential), marked as an ordinary screen's.
constexpr uint8_t kWave = HalDisplay::INK4_WAVE_DEFAULT | HalDisplay::INK4_WAVE_UI;

uint32_t frameCrc(const GfxRenderer& renderer) {
  return bobo::sys::crc32_le(0, renderer.getFrameBuffer(), static_cast<uint32_t>(renderer.getBufferSize()));
}

// Settings, panel and output polarity allow it (the screen aside).
bool enabledNow() { return SETTINGS.systemTextAa && display.supportsInk4() && !display.isInverted(); }
}  // namespace

SystemTextAa& systemTextAa() {
  static SystemTextAa instance;
  return instance;
}

HalMemory::PsramBuffer& SystemTextAa::canvasBuffer() {
  static HalMemory::PsramBuffer buffer;
  return buffer;
}

uint8_t* SystemTextAa::canvas(const GfxRenderer& renderer) {
  HalMemory::PsramBuffer& buffer = canvasBuffer();
  if (!buffer) {
    // Panel-physical size: the same for every orientation, so a block once taken always fits.
    const size_t bytes = static_cast<size_t>(renderer.getDisplayWidth() / 2) * renderer.getDisplayHeight();
    buffer = HalMemory::allocatePsram(bytes);
    LOG_INF("SYSAA", "ink canvas: %u bytes %s", static_cast<unsigned>(bytes), buffer ? "ok" : "FAILED");
  }
  return buffer.get();
}

void SystemTextAa::setQuickMono(const bool on) { g_quickMono = on; }
bool SystemTextAa::quickMono() { return g_quickMono; }

void SystemTextAa::beginFrame(GfxRenderer& renderer, const bool screenTakesAa, const bool firstFrame) {
  active_ = false;
  const bool inverted = display.isInverted();
  const bool polarityChanged = inverted != lastInverted_;
  lastInverted_ = inverted;
  uint8_t* const frame = renderer.getFrameBuffer();
  uint8_t* const ink = screenTakesAa && frame && enabledNow() ? canvas(renderer) : nullptr;
  if (!ink) {
    // Black and white over what is there: the frame still holds the last page merged, whole for a screen drawing
    // over it. Nothing grey is owed from here on.
    valid_ = false;
    owed_ = false;
    return;
  }
  const uint32_t bytes = static_cast<uint32_t>(renderer.getBufferSize());
  if (valid_ && frameCrc(renderer) == mergedCrc_) {
    inkCanvas::unmerge(frame, ink, bytes);  // the screen's own page: its text back to the canvas only
    ++stats_.kept;
  } else {
    memset(ink, 0, static_cast<size_t>(bytes) * 4);  // another screen's frame, or something drew over it
    ++stats_.fresh;
  }
  valid_ = false;
  renderer_ = &renderer;
  ink_ = ink;
  firstFrame_ = firstFrame;
  monoFirst_ = polarityChanged;
  active_ = true;
  renderer.beginUiInk(ink, &SystemTextAa::presentThunk, this);
}

void SystemTextAa::endFrame(GfxRenderer& renderer) {
  if (!active_) return;
  active_ = false;
  const bool flattened = renderer.uiInkFlattened();
  renderer.endUiInk();
  uint8_t* const frame = renderer.getFrameBuffer();
  if (flattened || !frame) {
    // A grey flow of the screen's own took over (its text is in the frame already), or the frame is lent.
    if (flattened) ++stats_.flattened;
    valid_ = false;
    owed_ = false;
    return;
  }
  inkCanvas::merge(frame, ink_, static_cast<uint32_t>(renderer.getBufferSize()));
  mergedCrc_ = frameCrc(renderer);
  valid_ = true;
}

void SystemTextAa::presentThunk(void* const context, const HalDisplay::RefreshMode mode) {
  static_cast<SystemTextAa*>(context)->present(mode);
}

void SystemTextAa::present(const HalDisplay::RefreshMode mode) {
  GfxRenderer& renderer = *renderer_;
  const uint32_t now = bobo::os::now_ms();
  const uint32_t input = HalDisplay::lastInputAt();
  const bool inputRecent = input != 0 && now - input < kInputWindowMs;
  if (!monoFirst_ && presentsGrey(firstFrame_, mode, inputRecent, g_quickMono)) {
    showGrey(mode);
    owed_ = false;
    return;
  }
  monoFirst_ = false;
  // A quick update answering input: black and white as without the setting (the merged page through the usual
  // path, unchanged frames skipped), the grey once the screen is still (catchUp).
  uint8_t* const frame = renderer.getFrameBuffer();
  if (!frame) return;  // lent (FrameBufferLoan): nothing may be shown
  const uint32_t bytes = static_cast<uint32_t>(renderer.getBufferSize());
  inkCanvas::merge(frame, ink_, bytes);
  renderer.displayBuffer(mode);  // re-entered from present: the plain path
  inkCanvas::unmerge(frame, ink_, bytes);
  owed_ = true;
  shownAt_ = bobo::os::now_ms();
  ++stats_.mono;
}

void SystemTextAa::showGrey(HalDisplay::RefreshMode mode) {
  if (cleanDue(firstFrame_, mode, greyFast_, SETTINGS.getRefreshFrequency())) {
    mode = HalDisplay::HALF_REFRESH;
    ++stats_.cleans;
  }
  if (mode == HalDisplay::FAST_REFRESH) {
    if (greyFast_ < UINT32_MAX) ++greyFast_;
  } else {
    greyFast_ = 0;
  }
  const uint32_t start = bobo::os::now_ms();
  renderer_->displayUiInk4(ink_, mode, kWave);
  ++stats_.grey;
  LOG_DBG("SYSAA", "grey %s first=%d %lu ms", mode == HalDisplay::FAST_REFRESH ? "fast" : "clean", firstFrame_ ? 1 : 0,
          static_cast<unsigned long>(bobo::os::now_ms() - start));
}

uint32_t SystemTextAa::catchUpWaitMs(const uint32_t now) const {
  if (!owed_ || !valid_) return kNoCatchUp;
  return settleWaitMs(now, shownAt_, HalDisplay::lastInputAt());
}

void SystemTextAa::catchUp(GfxRenderer& renderer, const bool sameScreen, const uint32_t now) {
  if (!owed_ || !valid_) return;
  if (settleWaitMs(now, shownAt_, HalDisplay::lastInputAt()) != 0) return;  // input since: the wait starts again
  owed_ = false;
  uint8_t* const frame = renderer.getFrameBuffer();
  uint8_t* const ink = canvasBuffer().get();
  if (!sameScreen || !enabledNow() || !frame || !ink) return;
  if (frameCrc(renderer) != mergedCrc_) {  // drawn over outside a frame: not the page the canvas belongs to
    valid_ = false;
    return;
  }
  const uint32_t bytes = static_cast<uint32_t>(renderer.getBufferSize());
  inkCanvas::unmerge(frame, ink, bytes);
  const uint32_t start = bobo::os::now_ms();
  renderer.displayUiInk4(ink, HalDisplay::FAST_REFRESH, kWave);
  inkCanvas::merge(frame, ink, bytes);  // the same merged page again (mergedCrc_ holds)
  if (greyFast_ < UINT32_MAX) ++greyFast_;
  ++stats_.catchUps;
  LOG_DBG("SYSAA", "catch-up grey %lu ms", static_cast<unsigned long>(bobo::os::now_ms() - start));
}
