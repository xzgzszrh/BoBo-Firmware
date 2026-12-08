// bobo-hal: the e-paper panel.
//
// One panel per device, chosen at compile time like the rest of bobo-hal: free functions in bobo::display
// that the backend defines (<bobo_backend/display.h>). No virtual functions and no panel object, so the
// ESP32 backend adds no static RAM; a backend keeps its state where its driver already keeps it.
//
// One screen update:
//   FrameInfo f = frame(Format::Gray4);  // the panel's own drawing target (pixels == nullptr: not offered)
//   prepare(Waveform::Fast);             // optional, as early as possible (before drawing): lets the panel
//                                        //   power up / build tables while the CPU draws
//   ... draw into f.pixels ...
//   submit(Waveform::Fast, dirty, n);    // show it; `dirty` = the rectangles that changed (a hint: a backend
//                                        //   may drive more, never less)
//   lastStats();                         // what that refresh cost, phase by phase
//
// Frames are owned by the panel: allocated once by begin() (or by the driver), never freed or copied by the
// caller, valid until sleep(). FrameInfo::psram says where the backend put it. Drawing code writes straight
// into it - there is no second frame and no copy on submit() beyond what the driver itself needs.
//
// Backends
//   ESP32 (lib/bobo-hal/esp32/bobo_backend/display.h): HalDisplay (lib/hal) -> FreeInkDisplay. 4.7"
//     EPDiy (TPS65185, 4 bpp inside the driver), 3.97" SSD1677 (two 1-bit RAMs). Today: the existing 1-bit
//     frame and the existing three refresh modes, exactly as before; Gray4 / prepare() / lastStats() are
//     filled in by the 4.7" display series, inside the driver.
//   SiFli (bobo-sifli hal backend): SiFli-EPD-Platform E0470A03 driver (LCDC + hardware TCON, A4 input),
//     dirty rectangles as driver chunks.
//   Host (lib/bobo-hal/host): declarations only, weak defaults in bobo_hal_host.cpp.
#pragma once

#include <bobo/hal.h>

#include <cstddef>
#include <cstdint>

#include <bobo_backend/display_types.h>

namespace bobo::display {

// Pixel layout of a frame.
//   Mono1        1 bit per pixel, 8 pixels per byte MSB first, 1 = white (today's FreeInkDisplay frame).
//   Gray2Planes  two 1-bit planes (LSB, MSB) on top of a Mono1 base: 4 levels (SSD1677 RAMs, today's
//                anti-aliasing overlay). The planes go through HalDisplay's grayscale calls for now.
//   Gray4        4 bits per pixel, two pixels per byte, even x in the low nibble, 0 = black, 15 = white
//                (EPDiy 4 bpp, SiFli GRAY4/A4).
// Every format is in the panel's native orientation (Gray4 like Mono1: no backend transposes); FrameInfo gives
// the frame's width / height / stride, Caps.width / height the native panel size (SiFli request 2, 5).
enum class Format : uint8_t { Mono1 = 0, Gray2Planes = 1, Gray4 = 2 };
inline constexpr uint8_t formatBit(Format f) { return static_cast<uint8_t>(1u << static_cast<uint8_t>(f)); }

// Refresh modes: `Waveform` comes from the backend (<bobo_backend/display_types.h>) with these names
//   Full     ghost-clearing full update (GC16 / the SSD1677 full LUT); flashes
//   Half     the balanced cleanup update (ESP32 HALF_REFRESH, the reader's periodic page cleanup)
//   Fast     the quick differential update of page turns and UI
//   Auto     the panel's own policy (SiFli: GL16_FAST with a periodic GC16)
//   Partial  grayscale differential not counted toward a periodic full update (SiFli GL16)
//   Text     black/white only, fastest (DU / A2)
//   Init     clear the panel to white
//   Ui       interaction feedback: fast, black/white, only the changed area (SiFli: DU); restoring grey /
//            clearing ghosts after a burst of Ui refreshes is the backend's own policy (SiFli request 3)
// and the backend's own values, untranslated. A backend with fewer modes gives several names the same
// value (ESP32: Auto, Partial, Text, Ui == Fast; Init == Full), so do not switch() over Waveform.

// A rectangle in frame pixels (the frame's own orientation and size, see FrameInfo).
struct Rect {
  int16_t x = 0, y = 0, w = 0, h = 0;
};

struct FrameInfo {
  uint8_t* pixels = nullptr;        // owned by the panel; nullptr: the backend does not offer this format
  uint16_t width = 0, height = 0;   // pixels
  uint32_t stride = 0;              // bytes per row
  Format format = Format::Mono1;
  bool psram = false;               // the frame lives in PSRAM (else internal RAM)
};

// What the panel can do; constant after begin().
struct Caps {
  uint16_t width = 0, height = 0;   // native frame size
  uint8_t grayLevels = 2;           // levels one submit() can show
  uint8_t formats = 0;              // formatBit() of every format frame() hands out
  bool grayPlanes = false;          // takes the 4-level LSB/MSB plane overlay (HalDisplay grayscale calls)
  bool partialRegions = false;      // submit() converts/drives only the dirty rectangles
  bool asyncRefresh = false;        // submit(..., wait = false) returns while the panel still scans
  bool prepareOverlap = false;      // prepare() really starts work (power-on, tables) that submit() reuses
};

// One refresh as the driver measured it. kNotMeasured: the backend has no number for that phase.
inline constexpr uint32_t kNotMeasured = 0xffffffffu;
struct RefreshStats {
  uint32_t seq = 0;                       // completed refreshes since boot (0: none recorded)
  Waveform mode = Waveform::Fast;         // what the driver ran (after promotions such as a periodic Full)
  uint16_t frames = 0;                    // waveform phases scanned
  uint16_t skippedFrames = 0;             // leading phases skipped because no pixel needed them
  uint32_t submitMs = kNotMeasured;       // the whole submit() as the caller saw it
  uint32_t prepareMs = kNotMeasured;      // CPU work before the first phase: compose / convert / copy
  uint32_t diffMs = kNotMeasured;         // old-vs-new comparison (EPDiy: whole frame on the CPU)
  uint32_t powerOnMs = kNotMeasured;      // panel supply up (TPS65185 / PMIC)
  uint32_t scanMs = kNotMeasured;         // all phases on the glass
  uint32_t framePeriodUs = kNotMeasured;  // one phase, average (table build + prefill + scan)
  uint32_t visibleMs = kNotMeasured;      // submit start -> last phase scanned (what the user waits for)
  uint32_t powerOffMs = kNotMeasured;
  uint32_t totalMs = kNotMeasured;        // driver: request -> supply off
  uint32_t pixels = 0;                    // pixels handed to the driver (dirty area or whole frame)
  uint32_t errors = 0;                    // driver errors since boot (stream underrun, power fault ...)
};

// Brings the panel up (after reset or sleep()). seamless: the glass already shows what the frame holds
// (silent reboot, wake with a restored frame), skip the cleanup refresh.
BOBO_INLINE bool begin(bool seamless = false);
BOBO_INLINE Caps caps();
// The drawing target in `format`, owned by the panel (see the top of this file).
BOBO_INLINE FrameInfo frame(Format format);
// Optional head start for the next submit() (power the supply up, build waveform tables). Returns whether
// anything was started; harmless to skip. A backend without overlap returns false. After a prepare() that
// returned true, call submit() or sleep(); a backend may also power down by itself after a timeout (SiFli 1 s).
BOBO_INLINE bool prepare(Waveform mode);
// Shows the current frame - the one in the format the last frame() call handed out.
// dirty/count: changed rectangles (nullptr/0: anything may have changed).
// wait: return after the refresh is on the glass; false: may return while it still scans (caps().asyncRefresh;
// the frame must stay untouched until waitIdle()). powerOffAfter: drop the panel supply right after this
// refresh (the sunlight fading fix). False: the driver reported an error (backends that cannot tell
// return true).
BOBO_INLINE bool submit(Waveform mode, const Rect* dirty = nullptr, size_t count = 0, bool wait = true,
                        bool powerOffAfter = false);
// Blocks until a refresh started with wait = false has finished (no-op when none is pending).
BOBO_INLINE void waitIdle();
// Finishes the last refresh, powers the panel down; frames stay allocated, begin() wakes it.
BOBO_INLINE void sleep();
BOBO_INLINE RefreshStats lastStats();

}  // namespace bobo::display

#include <bobo_backend/display.h>
