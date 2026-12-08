#pragma once

#include <HalDisplay.h>
#include <HalMemory.h>

#include <cstdint>
#include <string>

class GfxRenderer;

// System-wide text anti-aliasing (设置 › 显示 › 系统界面抗锯齿, SETTINGS.systemTextAa, off by default). Boards whose panel
// shows a 16-level page in one refresh (HalDisplay::supportsInk4: the 4.7" EPDiy board, SiFli); the setting is not
// shown elsewhere (the 3.97" SSD1677 has two 1-bit RAMs and a second activation per grey pass).
//
// Ordinary screens draw their black text into one resident 4bpp ink canvas (GfxRenderer::beginUiInk; the reader's
// page canvas on SiFli) and go out with HalDisplay::displayInk4: grey glyph edges, lines and fills from the 1-bit
// frame, one refresh. ActivityManager's render task drives it around every activity render:
//  - beginFrame: the canvas still holds the screen's text when the frame is still the page the last frame left
//    (its CRC): partial redraws keep their grey. Otherwise (another screen or a popup drew) it starts empty.
//  - the screen's displayBuffer() calls come to present(): a screen's first frame, a HALF / FULL request and a frame
//    nobody asked for (no input within kInputWindowMs: a clock, a download) go out grey at once; a quick update that
//    answers input (a list moving, the focus, a slider) goes out black and white, as without the setting, and owes
//    its grey.
//  - endFrame: the canvas merged into the frame (inkCanvas::merge): between frames the frame is the whole page black
//    and white for everything that reads it (screenshots, overlays kept black and white, popups drawn from the main
//    loop, the lock screen keeping the page).
//  - catchUp: once the screen has been still for kSettleMs (as the reader's AaCatchUp) the owed grey goes out (the
//    same canvas and frame, nothing redrawn): the render task waits for it with a timeout (catchUpWaitMs).
// Black and white as before: inverted output (night mode), any screen while a book is on the stack (the reader and
// its dialogs keep the reader's paths), and the screens excludedScreen() lists. A screen that starts a grey flow of
// its own (setRenderMode(GRAYSCALE_*), storeBwBuffer ...) is flattened to black and white for the rest of its frame.
class SystemTextAa {
 public:
  static constexpr uint32_t kSettleMs = 700;        // still this long: the owed grey (AaCatchUp::kSettleMs)
  static constexpr uint32_t kInputWindowMs = 1000;  // a present this soon after input answers it
  static constexpr uint32_t kNoCatchUp = UINT32_MAX;

  // Screens kept black and white, by Activity name.
  static bool excludedScreen(const std::string& name) {
    static constexpr const char* kExcluded[] = {
        "KeyboardEntry",                                 // keyboard entry: every key is a quick partial update
        "LuaApp",       "ElfApp",                        // light and native apps draw their own screens
        "CapsulePhoto", "Moment",  "Moments",  "Huabao",  // camera, 画报: grey images of their own
        "Sleep",        "Boot",    "PowerOff", "Crash",   // lock-screen poster, sleep, boot, power-off
        "ArcMenu",      "AiAssistant",                   // overlays that copy the frame under them and put it back
    };
    for (const char* excluded : kExcluded) {
      if (name == excluded) return true;
    }
    return false;
  }

  // Which refresh one present gets: grey (displayInk4) or black and white with the grey owed.
  static constexpr bool presentsGrey(const bool firstFrame, const HalDisplay::RefreshMode mode, const bool inputRecent,
                                     const bool quickMono) {
    return firstFrame || mode != HalDisplay::FAST_REFRESH || !inputRecent || !quickMono;
  }
  // The periodic clean of grey refreshes (GL differential updates leave ghosting as the reader's pages do): after
  // `every` grey FAST refreshes (显示 › 刷新频率) a screen's first frame goes out HALF.
  static constexpr bool cleanDue(const bool firstFrame, const HalDisplay::RefreshMode mode, const uint32_t greyFast,
                                 const int every) {
    return firstFrame && mode == HalDisplay::FAST_REFRESH && every > 0 && greyFast >= static_cast<uint32_t>(every);
  }
  // Milliseconds until the owed grey is due: shownAt = the black-and-white present, lastInput = the last input
  // (HalDisplay::lastInputAt, 0 = none). Wrap-safe.
  static constexpr uint32_t settleWaitMs(const uint32_t now, const uint32_t shownAt, const uint32_t lastInput) {
    const uint32_t from = lastInput != 0 && static_cast<int32_t>(lastInput - shownAt) > 0 ? lastInput : shownAt;
    const uint32_t since = now - from;
    return since >= kSettleMs ? 0 : kSettleMs - since;
  }

  // The resident canvas (panel layout, getDisplayWidth() / 2 * getDisplayHeight() bytes, PSRAM), taken on first use
  // and kept; nullptr when PSRAM has no such block. SiFli's reader pages use the same block (MEM3 sharedInkCanvas).
  static HalMemory::PsramBuffer& canvasBuffer();
  static uint8_t* canvas(const GfxRenderer& renderer);

  // Render task, render lock held, around one activity render. screenTakesAa: the screen may take it (no book on the
  // stack, not excludedScreen); firstFrame: the screen's first render.
  void beginFrame(GfxRenderer& renderer, bool screenTakesAa, bool firstFrame);
  void endFrame(GfxRenderer& renderer);
  // Render task: how long it may wait for a render request before the owed grey is due (kNoCatchUp: none owed).
  uint32_t catchUpWaitMs(uint32_t now) const;
  // Render task, render lock held, after that wait ran out. sameScreen: the screen that owes it is still in front
  // and rendered last (nothing pending).
  void catchUp(GfxRenderer& renderer, bool sameScreen, uint32_t now);

  // Development: false = every present grey, quick updates included (SiFli console: bobo_disp sysaa quick 0|1).
  static void setQuickMono(bool on);
  static bool quickMono();
  struct Stats {
    uint32_t grey = 0, mono = 0, catchUps = 0, cleans = 0, flattened = 0, kept = 0, fresh = 0;
  };
  Stats stats() const { return stats_; }

 private:
  static void presentThunk(void* context, HalDisplay::RefreshMode mode);
  void present(HalDisplay::RefreshMode mode);
  void showGrey(HalDisplay::RefreshMode mode);

  GfxRenderer* renderer_ = nullptr;  // the frame in progress (active_)
  uint8_t* ink_ = nullptr;
  bool active_ = false;      // this frame draws into the canvas
  bool firstFrame_ = false;  // ... and is its screen's first
  bool valid_ = false;       // between frames: the frame is the merged page, its CRC mergedCrc_
  bool owed_ = false;        // the glass shows that page black and white
  // Output polarity at the last frame. Night mode just switched off: the panel driver owes a polarity clean and shows
  // the 1-bit frame alone for displayInk4 until a plain refresh ran (ESP32 FreeInkDisplay _inversionDirty), so that
  // frame's first present goes black and white (monoFirst_) and the grey follows as a catch-up.
  bool lastInverted_ = false;
  bool monoFirst_ = false;
  uint32_t mergedCrc_ = 0;
  uint32_t shownAt_ = 0;     // millis() of the black-and-white present
  uint32_t greyFast_ = 0;    // grey FAST refreshes since the last clean (cleanDue)
  Stats stats_;
};

// The one instance (ActivityManager's render task).
SystemTextAa& systemTextAa();
