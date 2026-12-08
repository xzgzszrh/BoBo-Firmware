// bobo-hal ESP32 backend for <bobo/display.h>: every function is the HalDisplay call it stands for
// (HalDisplay = the panel mutex, sleep state and CPU-speed guard around FreeInkDisplay), always inlined, so a
// converted call site compiles to the call it replaced. Included at the end of <bobo/display.h>.
//
// What this backend offers today (no behaviour change; the 4.7" display series adds the rest inside the
// FreeInkDisplay drivers):
//   frame(Mono1)    FreeInkDisplay's 1-bit frame (the one GfxRenderer draws into); other formats: none yet.
//   submit()        HalDisplay::displayBuffer / displayBufferAsync. dirty rectangles are ignored: EPDiy
//                   compares the whole frame, the SSD1677 window is the whole RAM (caps().partialRegions).
//   prepare()       nothing to overlap yet (returns false).
//   lastStats()     nothing recorded yet (all kNotMeasured); the drivers log their timings ([EPD], [SSD1677]).
//   Gray2Planes     the grayscale overlay stays on HalDisplay's plane calls (caps().grayPlanes).
// The global HalDisplay object is `::display`; inside namespace bobo::display a plain `display` would name
// this namespace.
//
// Not wired into GfxRenderer yet, on purpose: GfxRenderer reaches the panel through its own `HalDisplay&`
// member, so each of its refresh calls loads the object from `this` (RISC-V `lw a0,0(a0)`, 2 B). Routed through
// these forwarders the same call names the global instead (`lui`+`addi`, 8 B): measured on the 4.7" build
// (a trial build) GfxRenderer::displayBuffer +6 B, displayBufferAsync +8 B,
// waitRefreshComplete +6 B - same object, same calls, but a hot-path change. The switch belongs to the 4.7"
// display series, which replaces that member anyway (GfxRenderer drawing into frame(Gray4)).
#pragma once

#include <esp_memory_utils.h>

namespace bobo::display {

BOBO_INLINE bool begin(bool seamless) {
  ::display.begin(seamless);
  return true;
}

BOBO_INLINE Caps caps() {
  const HalDisplay::GrayscaleCapabilities gray = ::display.grayscaleCapabilities();
  Caps c;
  c.width = ::display.getDisplayWidth();
  c.height = ::display.getDisplayHeight();
  c.grayLevels = gray.supported() ? 4 : 2;
  c.formats = formatBit(Format::Mono1);
  c.grayPlanes = gray.supported();
  c.partialRegions = false;
  c.asyncRefresh = ::display.supportsAsyncRefresh();
  c.prepareOverlap = false;
  return c;
}

BOBO_INLINE FrameInfo frame(Format format) {
  FrameInfo f;
  if (format != Format::Mono1) return f;
  f.pixels = ::display.getFrameBuffer();
  f.width = ::display.getDisplayWidth();
  f.height = ::display.getDisplayHeight();
  f.stride = ::display.getDisplayWidthBytes();
  f.format = Format::Mono1;
  f.psram = f.pixels != nullptr && esp_ptr_external_ram(f.pixels);
  return f;
}

BOBO_INLINE bool prepare(Waveform) { return false; }

BOBO_INLINE bool submit(Waveform mode, const Rect*, size_t, bool wait, bool powerOffAfter) {
  const auto refresh = static_cast<HalDisplay::RefreshMode>(mode);
  // HalDisplay's deferred refresh has no power-off hook; a power-off request stays blocking.
  if (!wait && !powerOffAfter) {
    ::display.displayBufferAsync(refresh);
  } else {
    ::display.displayBuffer(refresh, powerOffAfter);
  }
  return true;
}

BOBO_INLINE void waitIdle() { ::display.waitRefreshComplete(); }

BOBO_INLINE void sleep() { ::display.deepSleep(); }

BOBO_INLINE RefreshStats lastStats() { return RefreshStats{}; }

}  // namespace bobo::display

// Compile-time proof that the modes are HalDisplay's own values and type (no code or data is emitted).
static_assert(std::is_same_v<std::underlying_type_t<bobo::display::Waveform>,
                             std::underlying_type_t<HalDisplay::RefreshMode>>,
              "Waveform has HalDisplay::RefreshMode's underlying type");
static_assert(static_cast<int>(bobo::display::Waveform::Full) == HalDisplay::FULL_REFRESH, "Full is FULL_REFRESH");
static_assert(static_cast<int>(bobo::display::Waveform::Half) == HalDisplay::HALF_REFRESH, "Half is HALF_REFRESH");
static_assert(static_cast<int>(bobo::display::Waveform::Fast) == HalDisplay::FAST_REFRESH, "Fast is FAST_REFRESH");
