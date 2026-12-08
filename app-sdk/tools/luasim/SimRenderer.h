#pragma once
// The production GfxRenderer (lib/GfxRenderer primitives and glyph blitter,
// verbatim) over a host framebuffer of a board's panel, with the firmware's
// UI faces: the embedded system font assets/fonts/BoBoSerifSC-Base.ttf through
// lib/EpdFont/TtfEpdFont and FreeInkFont (FreeType), at the point sizes and
// layout scale of src/BuiltinFonts.cpp, with the SD-card system font (BoBo 宋体,
// BoBoSerifSC-Regular.ttf) chained behind them as src/BuiltinFonts.cpp
// setUiSystemFallback does on every shipped device; without it (debugging only)
// text the base font lacks is blank. The board is chosen at run time, so one
// binary (native or WebAssembly) serves every board.
#include <GfxRenderer.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

class TtfEpdFont;

// One board as the firmware builds it for LuaAppActivity.
struct SimBoard {
  const char* name;           // "s3" | "plus" | "sf57"
  const char* label;          // human-readable
  int panelW, panelH;         // native (landscape) panel; the app sees it portrait
  int insetT, insetR, insetB, insetL;  // glass overlap (GfxRenderer::getOrientedViewableTRBL)
  int statusBar;              // MainTabs::statusBarHeight = ui::pickPx(28, 34)
  int scalePercent;           // LuaAppActivity: ui::kLargeScreen ? 125 : 100
  uint8_t facePt[3];          // SMALL / UI_10 / UI_12 (src/BuiltinFonts.cpp kUiFaces)
  uint32_t faceCache[3];
  uint16_t faceGlyphs[3];
  uint16_t layoutPermille;    // TtfEpdFont::setLayout: ui::kPlusScalePermille on the Plus, 1000 = none
  bool largeDigits;           // digits 27 / 32 pt (Plus) instead of 19 / 23 pt
};

// nullptr for an unknown name. Names: s3, plus, sf57.
const SimBoard* simBoard(const char* name);
extern const SimBoard kSimBoards[3];

struct SimPanel {
  // ttf (the embedded base font) and systemTtf (the SD system font, nullptr = none) stay owned by the caller and
  // must outlive the panel (TtfEpdFont keeps pointers).
  SimPanel(const SimBoard& board, const uint8_t* ttf, size_t ttfBytes, const uint8_t* systemTtf = nullptr,
           size_t systemTtfBytes = 0);
  ~SimPanel();
  SimPanel(const SimPanel&) = delete;
  SimPanel& operator=(const SimPanel&) = delete;
  bool ok() const { return ok_; }
  bool systemFont() const { return systemFont_; }
  int width() const { return renderer.getScreenWidth(); }
  int height() const { return renderer.getScreenHeight(); }
  bool ink(int x, int y) const;
  // The logical portrait screen of `frame` (a copy of fb) as MSB-first rows, bit 1 = ink.
  void portraitBits(const std::vector<uint8_t>& frame, std::vector<uint8_t>& out) const;

  const SimBoard& board;
  HalDisplay display;
  std::vector<uint8_t> fb;
  GfxRenderer renderer;
  std::unique_ptr<TtfEpdFont> faces[3];

 private:
  bool ok_ = false;
  bool systemFont_ = false;
};
