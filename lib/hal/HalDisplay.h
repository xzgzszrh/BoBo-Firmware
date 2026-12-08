#pragma once
// Portable: no Arduino / FreeRTOS / BoardConfig / driver header here. The platform's panel driver and
// controller enum come from bobo-hal (<bobo/panel_driver.h>: ESP32 = EInkDisplay / BoardConfig); the
// implementation of the members is per platform (ESP32: HalDisplay.cpp over FreeInkDisplay).
#include <bobo/panel_driver.h>
#include <GrayscaleCapabilities.h>
#include <bobo/os.h>

#include <cstdint>

class HalDisplay {
 public:
  using Controller = bobo::display::Controller;
  Controller getController() const;

  using GrayscaleMode = freeink::GrayscaleMode;
  using GrayscaleCapabilities = freeink::GrayscaleCapabilities;
  using GrayscaleBase = freeink::GrayscaleBase;
  using GrayscaleEncoding = freeink::GrayscaleEncoding;

  GrayscaleCapabilities grayscaleCapabilities(GrayscaleMode mode = GrayscaleMode::Overlay) const;

  // Constructor with pin configuration
  HalDisplay();

  // Destructor
  ~HalDisplay();

  // Refresh modes
  enum RefreshMode {
    FULL_REFRESH,  // Full refresh with complete waveform
    HALF_REFRESH,  // Half refresh (1720ms) - balanced quality and speed
    FAST_REFRESH   // Fast refresh using custom LUT
  };

  // Pass seamless=true on any path where the panel already shows the
  // content it should after begin() returns (silent reboot's popup,
  // sleep-wake with a restored buffer). Skips the wakeup-gated
  // requestResync() and defuses the SDK's X3 _x3InitialFullSyncsRemaining
  // counter; otherwise the first two paints get promoted to FULL
  // (~770ms each on X3).
  void begin(bool seamless = false);

  // Display dimensions
  static constexpr uint16_t DISPLAY_WIDTH = bobo::display::kPanelWidth;
  static constexpr uint16_t DISPLAY_HEIGHT = bobo::display::kPanelHeight;
  static constexpr uint16_t DISPLAY_WIDTH_BYTES = DISPLAY_WIDTH / 8;
  static constexpr uint32_t BUFFER_SIZE = DISPLAY_WIDTH_BYTES * DISPLAY_HEIGHT;

  // Frame buffer operations
  void clearScreen(uint8_t color = 0xFF) const;
  void drawImage(const uint8_t* imageData, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                 bool fromProgmem = false) const;
  void drawImageTransparent(const uint8_t* imageData, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                            bool fromProgmem = false) const;

  // Blocking: returns once the waveform has run.
  void displayBuffer(RefreshMode mode = RefreshMode::FAST_REFRESH, bool turnOffScreen = false);
  // Drops the panel's analog rails after the last refresh (SSD1677; no-op elsewhere).
  // Only before deep sleep: the analog stays up while the device is in use.
  void parkIfIdle();
  // SSD1677 (3.97") panel power timing. A still screen's background darkens when
  // the analog rails drop before the panel has discharged (same on the 4.7",
  // 2026-11-18), so:
  //  idleParkMs: rails dropped after this much idle time while in use (0 = kept
  //    up until sleep, the vendor's way);
  //  sleepSettleMs: the lock / off frame stays powered this long before the panel
  //    sleeps (0 = rails off right after that frame).
  static void setPanelPowerTiming(uint32_t idleParkMs, uint32_t sleepSettleMs);
  static uint32_t idleParkMs();
  static uint32_t sleepSettleMs();
  // Main loop: drops the rails once the panel has been idle for idleParkMs.
  void tickIdlePark();
  // Before deepSleep(): keeps the last frame powered until sleepSettleMs after it,
  // then drops the rails.
  void settleBeforeSleep();
  // The main loop reports every user input here.
  static void noteInput();
  // millis() of the last user input (0: none since boot): background repaints such as
  // Home's clock bands wait while the user is at it.
  static uint32_t lastInputAt();
  // Non-blocking refresh (shadow-free): starts the panel waveform and returns
  // while the panel refreshes on its own. The framebuffer must stay untouched
  // until waitRefreshComplete(), and the caller must rebuild the differential
  // baseline before the next differential update (the tiled grayscale cleanup
  // does). Panels without deferral fall back to a blocking refresh.
  void displayBufferAsync(RefreshMode mode = RefreshMode::FAST_REFRESH);
  // Block until a pending deferred refresh completes (no-op when none is).
  void waitRefreshComplete();
  // True when displayBufferAsync() genuinely overlaps (panel driver defers);
  // false where it falls back to a blocking refresh.
  bool supportsAsyncRefresh() const;
  // True when an ordinary deferred B/W refresh is suitable as the base for a
  // grayscale pass. X3 needs its controller-specific grayscale base waveform.
  bool supportsAsyncGrayscaleBase() const;

  // Output polarity. The framebuffer remains in normal polarity; inversion is
  // applied by the display driver while sending it to the panel.
  void setInverted(bool inverted);
  bool toggleInverted();
  bool isInverted() const;

  // Power management. Returns only after the last refresh has finished, the
  // panel's analog rails are off and the controller is in deep sleep, so the
  // caller may cut the screen/SD rail right after. Panel calls are ignored from
  // then on until begin().
  void deepSleep();

  // Access to frame buffer
  uint8_t* getFrameBuffer() const;

  // Lend the framebuffer's ~48 KB STORAGE to a memory-hungry phase (chapter
  // builds) without freeing it: the allocation never moves, so repeated loans
  // cannot fragment the heap (free+realloc measurably did). No display calls
  // between lend and return; the panel keeps its last refreshed image. The
  // buffer comes back white — redraw fully. Returns nullptr if already lent.
  uint8_t* lendFrameBufferStorage(uint32_t* sizeOut);
  void returnFrameBufferStorage();

  // X3 grayscale preconditioning (OEM "AA-pre-BW(mid)" settle pass), windowed
  // to the gray region in physical panel coordinates (no-arg = full frame).
  // Call after the BW base frame is displayed and before the grayscale planes
  // are written; no-op on X4. See EInkDisplay::preconditionGrayscale.
  void preconditionGrayscale();
  void preconditionGrayscale(uint16_t x, uint16_t y, uint16_t w, uint16_t h);

  // Display the framebuffer as the base frame for a grayscale overlay that
  // follows. On X3, HALF fallback first requests a resync to match
  // displayBuffer(HALF); FAST fallback keeps the OEM differential base waveform
  // ("AA-pre-BW(mid)"). Other panels display normally with `fallback` mode.
  void displayGrayscaleBase(RefreshMode fallback = HALF_REFRESH, bool turnOffScreen = false);
  bool displayGrayscaleBase(GrayscaleMode mode, RefreshMode fallback = HALF_REFRESH, bool turnOffScreen = false);

  void copyGrayscaleBuffers(const uint8_t* lsbBuffer, const uint8_t* msbBuffer);
  void copyGrayscaleLsbBuffers(const uint8_t* lsbBuffer);
  void copyGrayscaleMsbBuffers(const uint8_t* msbBuffer);
  void cleanupGrayscaleBuffers(const uint8_t* bwBuffer);

  void displayGrayBuffer(bool turnOffScreen = false);

  // 16-level text (one calling code for the
  // 4.7" and SiFli): a page whose glyphs were drawn into a 4bpp ink canvas (GfxRenderer::setInkTarget: panel-native
  // layout, getDisplayWidth() / 2 bytes per row, even x in the low nibble, 0 = no ink .. 15 = full ink) is shown
  // together with the framebuffer (lines, fills, images) in one refresh: black where the framebuffer is black,
  // else the gray of the ink. supportsInk4() false = keep the black/white path (ESP32-S3 / SSD1677). `wave` is the
  // backend's waveform / ink-curve choice (4.7": see freeink-sdk EpdiyDriver.h);
  // INK4_WAVE_DEFAULT = eight-gray GL 30-phase differential + the glass-corrected curve.
  // Inverted output falls back to displayBuffer(mode).
  static constexpr uint8_t INK4_WAVE_DEFAULT = 0x12;
  // Or'ed into `wave` by system-wide text anti-aliasing (src/components/SystemTextAa.h): the page is an ordinary
  // screen's, not a book page. A backend that treats greys by whose they are (SiFli: another screen's frame over a grey
  // page is one whole-panel GC16) may take such a page over another one like a page turn; the others ignore the bit.
  static constexpr uint8_t INK4_WAVE_UI = 0x80;
  bool supportsInk4() const;
  void displayInk4(const uint8_t* ink, RefreshMode mode = FAST_REFRESH, uint8_t wave = INK4_WAVE_DEFAULT);

  // Tiled grayscale: stream one band of a plane (lsbPlane selects LSB/MSB RAM)
  // straight to the controller; supportsStripGrayscale() gates the path. See
  // EInkDisplay::writeGrayscalePlaneStrip.
  void writeGrayscalePlaneStrip(bool lsbPlane, const uint8_t* rows, uint16_t yStart, uint16_t numRows);
  bool supportsStripGrayscale() const;

  // True when displayGrayscaleBase() defers the base activation so the gray
  // planes join it in a single waveform (Paper Mono). Callers should then route
  // the base of a grayscale page through displayGrayscaleBase() instead of
  // displayBuffer(): a separate B/W refresh first makes the gray pass re-drive
  // the whole text body (a visible flash).
  bool combinesGrayscaleBase() const;

  // Runtime geometry passthrough
  uint16_t getDisplayWidth() const;
  uint16_t getDisplayHeight() const;
  uint16_t getDisplayWidthBytes() const;
  uint32_t getBufferSize() const;

 private:
  bobo::display::PanelDriver einkDisplay;
  // Serialises panel calls across tasks (the render task and the main loop both drive it).
  bobo::os::RecursiveMutexHandle panelMutex_ = nullptr;
  bool asleep_ = false;
  // millis() at the end of the last refresh, and whether the rails were dropped since.
  uint32_t lastRefreshAt_ = 0;
  bool parked_ = true;
  void noteRefresh() {
    lastRefreshAt_ = bobo::os::now_ms();
    parked_ = false;
  }
  friend class PanelGuard;
};

extern HalDisplay display;
