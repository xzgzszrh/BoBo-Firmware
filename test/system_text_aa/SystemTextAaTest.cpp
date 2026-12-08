// Host test for system-wide text anti-aliasing: GfxRenderer::beginUiInk's canvas rules (lib/GfxRenderer), the
// canvas helpers (InkCanvas.h) and SystemTextAa's present policy (src/components/SystemTextAa.h). run_tests.py copies
// the production renderer sources verbatim next to small doubles and extracts the methods the rules live in; this
// single translation unit draws into a real 1 bpp frame and 4 bpp canvas.
#include <algorithm>
#include <array>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <new>
#include <string>
#include <vector>

#include <bobo/log.h>
#include <bobo/os.h>
#include <bobo/sys.h>

// The test owns the panel buffers and reads the renderer's state, so it opens the class up.
#define private public
#include "GfxRenderer.h"
#undef private
#include "GfxRendererPrimitives.cpp"
#include "GlyphBitmap.h"
#include "InkCanvas.h"
static unsigned long start_ms = 0;  // GfxRenderer.cpp's draw timer (clearScreen, displayBuffer)
#include "GlyphDraw.inc"
#include "RendererCore.inc"
#include "components/SystemTextAa.h"

void GfxRenderer::freeBwBufferChunks() {}

namespace bobo::os {
uint32_t now_ms() { return 0; }
}  // namespace bobo::os
namespace bobo::sys {
uint32_t crc32_le(uint32_t crc, const uint8_t* buf, const uint32_t len) {
  crc = ~crc;
  for (uint32_t i = 0; i < len; ++i) {
    crc ^= buf[i];
    for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}
}  // namespace bobo::sys

#define CHECK(cond, ...)                                            \
  do {                                                              \
    if (!(cond)) {                                                  \
      std::printf("FAIL %s:%d: %s\n  ", __FILE__, __LINE__, #cond); \
      std::printf(__VA_ARGS__);                                     \
      std::printf("\n");                                            \
      std::exit(1);                                                 \
    }                                                               \
  } while (0)

namespace {

constexpr int kW = 800;
constexpr int kH = 480;

struct Panel {
  HalDisplay display;
  std::vector<uint8_t> fb;
  std::vector<uint8_t> ink;
  GfxRenderer r;
  Panel() : fb(kW * kH / 8, 0xFF), ink(kW / 2 * kH, 0), r(display) {
    r.frameBuffer = fb.data();
    r.panelWidth = kW;
    r.panelHeight = kH;
    r.panelWidthBytes = kW / 8;
    r.frameBufferSize = static_cast<uint32_t>(fb.size());
    r.setOrientation(GfxRenderer::LandscapeCounterClockwise);  // logical = physical
    display.frame = fb.data();
    display.frameBytes = static_cast<uint32_t>(fb.size());
  }
  bool black(const int px, const int py) const { return ((fb[py * (kW / 8) + px / 8] >> (7 - px % 8)) & 1) == 0; }
  uint8_t inkAt(const int px, const int py) const { return inkCanvas::at(ink.data(), kW / 2, px, py); }
};

struct Hook {
  GfxRenderer* r = nullptr;
  int calls = 0;
  HalDisplay::RefreshMode mode = HalDisplay::FULL_REFRESH;
  bool inner = false;  // present shows the frame through displayBuffer() again
};

void present(void* context, const HalDisplay::RefreshMode mode) {
  auto* h = static_cast<Hook*>(context);
  ++h->calls;
  h->mode = mode;
  if (h->inner) h->r->displayBuffer(mode);
}

// An upright w x h glyph, every pixel at 4 bpp `ink` (0..15), at logical (x, y).
void glyph4(const GfxRenderer& r, const int x, const int y, const int w, const int h, const uint8_t ink,
            const bool black) {
  std::vector<uint8_t> bits(static_cast<size_t>(w * h + 1) / 2, 0);
  for (int i = 0; i < w * h; ++i) bits[i >> 1] |= static_cast<uint8_t>(ink << ((i & 1) ? 0 : 4));
  const glyphBitmap::Frame frame{x, y, 1, 0, 0, 1};
  r.drawGlyphBitmap(bits.data(), w, h, frame, 4, GfxRenderer::BW, black);
}

// The same with a 2 bpp glyph at `level` (0..3).
void glyph2(const GfxRenderer& r, const int x, const int y, const int w, const int h, const uint8_t level,
            const bool black) {
  std::vector<uint8_t> bits(static_cast<size_t>(w * h * 2 + 7) / 8, 0);
  for (int i = 0; i < w * h; ++i) bits[i >> 2] |= static_cast<uint8_t>(level << (6 - (i & 3) * 2));
  const glyphBitmap::Frame frame{x, y, 1, 0, 0, 1};
  r.drawGlyphBitmap(bits.data(), w, h, frame, 2, GfxRenderer::BW, black);
}

void blackTextGoesToTheCanvasOnly() {
  Panel p;
  Hook h{&p.r};
  p.r.beginUiInk(p.ink.data(), present, &h);
  glyph2(p.r, 10, 20, 8, 4, 3, true);
  glyph2(p.r, 30, 20, 4, 1, 1, true);
  glyph2(p.r, 40, 20, 4, 1, 2, true);
  CHECK(p.inkAt(10, 20) == 15 && p.inkAt(17, 23) == 15, "full coverage is ink 15");
  CHECK(p.inkAt(18, 20) == 0 && p.inkAt(10, 24) == 0, "nothing beside the glyph");
  CHECK(p.inkAt(30, 20) == 5 && p.inkAt(40, 20) == 10, "2 bpp levels 1 and 2 are ink 5 and 10");
  for (int x = 0; x < 64; ++x) CHECK(!p.black(x, 20), "the frame keeps no black text (x=%d)", x);
}

void whiteTextStaysInTheFrameAndErasesTheCanvas() {
  Panel p;
  Hook h{&p.r};
  p.r.beginUiInk(p.ink.data(), present, &h);
  // An inverted row: black bar, white label on it.
  p.r.fillRect(100, 100, 40, 10, true);
  glyph2(p.r, 104, 102, 8, 4, 3, false);
  CHECK(!p.black(104, 102) && !p.black(111, 105), "white glyph pixels are white in the frame");
  CHECK(p.black(103, 102) && p.black(112, 102), "the bar around the label stays black");
  CHECK(p.inkAt(104, 102) == 0, "the white label puts nothing in the canvas");
  // White text over black text erases it, as on the 1-bit frame.
  glyph2(p.r, 10, 20, 8, 4, 3, true);
  glyph2(p.r, 10, 20, 8, 4, 3, false);
  CHECK(p.inkAt(10, 20) == 0 && p.inkAt(17, 23) == 0, "the black text under a white glyph is gone");
  // A 4 bpp white glyph clears wherever it has coverage, however light.
  glyph4(p.r, 200, 50, 2, 1, 15, true);
  glyph4(p.r, 200, 50, 2, 1, 1, false);
  CHECK(p.inkAt(200, 50) == 0 && p.inkAt(201, 50) == 0, "4 bpp white glyph clears its pixels");
}

void readerInkPassIsUnchanged() {
  // setInkTarget alone (the reader's page pass): white glyphs dropped, fills and clears keep the canvas.
  Panel p;
  std::fill(p.ink.begin(), p.ink.end(), 0x55);
  p.r.setInkTarget(p.ink.data());
  p.r.fillRect(0, 0, 50, 50, true);
  glyph2(p.r, 4, 4, 8, 4, 3, false);
  CHECK(p.black(4, 4) && p.black(11, 7), "the reader's ink pass drops white glyphs");
  CHECK(p.inkAt(4, 4) == 5 && p.inkAt(0, 0) == 5, "fills leave the reader's canvas alone");
  p.r.clearScreen();
  CHECK(p.inkAt(4, 4) == 5, "clearScreen leaves the reader's canvas alone");
  glyph2(p.r, 300, 300, 2, 1, 3, true);
  CHECK(p.inkAt(300, 300) == 15, "black glyphs still go to the canvas");
  p.r.setInkTarget(nullptr);
}

void fillsAndClearsClearTheCanvasUnderThem() {
  Panel p;
  Hook h{&p.r};
  p.r.beginUiInk(p.ink.data(), present, &h);
  std::fill(p.ink.begin(), p.ink.end(), 0xFF);
  // Odd first column, even last column: half bytes at both ends.
  p.r.fillRect(3, 5, 10, 3, false);
  for (int y = 4; y <= 8; ++y) {
    for (int x = 1; x <= 14; ++x) {
      const bool inside = x >= 3 && x <= 12 && y >= 5 && y <= 7;
      CHECK(p.inkAt(x, y) == (inside ? 0 : 15), "white fillRect at (%d,%d): ink %u", x, y, p.inkAt(x, y));
    }
  }
  p.r.fillRect(20, 5, 4, 2, true);
  CHECK(p.inkAt(20, 5) == 0 && p.inkAt(23, 6) == 0 && p.inkAt(24, 5) == 15, "black fillRect clears too");
  p.r.fillRectDither(40, 5, 6, 2, Color::LightGray);
  CHECK(p.inkAt(40, 5) == 0 && p.inkAt(45, 6) == 0 && p.inkAt(46, 5) == 15, "dithered fills clear");
  p.r.fillRoundedRect(60, 20, 20, 20, 6, Color::White);
  CHECK(p.inkAt(70, 30) == 0 && p.inkAt(81, 30) == 15, "rounded fills clear their inside");
  // Portrait: logical (x, y) -> physical (y, H - 1 - x).
  p.r.setOrientation(GfxRenderer::Portrait);
  p.r.fillRect(5, 100, 3, 2, false);
  CHECK(p.inkAt(100, kH - 1 - 5) == 0 && p.inkAt(101, kH - 1 - 7) == 0, "portrait fill clears its physical rect");
  CHECK(p.inkAt(99, kH - 1 - 5) == 15 && p.inkAt(102, kH - 1 - 5) == 15 && p.inkAt(100, kH - 1 - 8) == 15 &&
            p.inkAt(100, kH - 1 - 4) == 15,
        "portrait fill stays inside its rect");
  p.r.setOrientation(GfxRenderer::LandscapeCounterClockwise);
  p.r.clearScreen();
  CHECK(std::all_of(p.ink.begin(), p.ink.end(), [](const uint8_t b) { return b == 0; }), "clearScreen empties it");
}

void regionCopiesCarryTheTextBlackAndWhite() {
  Panel p;
  Hook h{&p.r};
  p.r.beginUiInk(p.ink.data(), present, &h);
  glyph4(p.r, 16, 30, 8, 1, 15, true);  // prints black
  glyph4(p.r, 24, 30, 8, 1, 5, true);   // 25 %: prints black
  glyph4(p.r, 32, 30, 8, 1, 4, true);   // lighter: white on the 1-bit page
  uint8_t buf[3] = {};
  CHECK(p.r.copyRegionToBuffer(16, 30, 24, 1, buf, sizeof(buf)), "copy");
  CHECK(buf[0] == 0x00 && buf[1] == 0x00 && buf[2] == 0xFF, "copied bytes %02x %02x %02x", buf[0], buf[1], buf[2]);
  CHECK(!p.black(16, 30), "copying leaves the frame as it is");
  uint8_t raw[3] = {};
  CHECK(p.r.readFramebufferRegion(16, 30, 24, 1, raw, sizeof(raw)) == 3, "read");
  CHECK(raw[0] == 0x00 && raw[1] == 0x00 && raw[2] == 0xFF, "read bytes %02x %02x %02x", raw[0], raw[1], raw[2]);
  // Putting the bytes back: the region shows them, its old grey is gone.
  CHECK(p.r.copyBufferToRegion(16, 30, 24, 1, buf, sizeof(buf)), "restore");
  CHECK(p.black(16, 30) && p.black(31, 30) && !p.black(32, 30), "restored bytes in the frame");
  for (int x = 16; x < 40; ++x) CHECK(p.inkAt(x, 30) == 0, "restore clears the canvas (x=%d)", x);
  glyph4(p.r, 48, 40, 8, 1, 15, true);
  p.r.writeFramebufferRegion(48, 40, 8, 1, raw);
  CHECK(p.inkAt(48, 40) == 0 && p.black(48, 40), "writeFramebufferRegion clears the canvas too");
}

void displayGoesToThePresent() {
  Panel p;
  Hook h{&p.r};
  p.r.beginUiInk(p.ink.data(), present, &h);
  p.r.displayBuffer(HalDisplay::FAST_REFRESH);
  CHECK(h.calls == 1 && p.display.bufferRefreshes == 0, "displayBuffer goes to present, not the panel");
  p.r.displayBufferAsync(HalDisplay::FAST_REFRESH);
  CHECK(h.calls == 2 && p.display.bufferRefreshes == 0, "displayBufferAsync too");
  p.r.promoteNextRefresh(HalDisplay::HALF_REFRESH);
  h.inner = true;
  p.r.displayBuffer(HalDisplay::FAST_REFRESH);
  CHECK(h.calls == 3 && h.mode == HalDisplay::HALF_REFRESH, "present gets the promoted mode");
  CHECK(p.display.bufferRefreshes == 1 && p.display.lastMode == HalDisplay::HALF_REFRESH,
        "present's own displayBuffer takes the plain path");
  p.r.lastUiValid_ = true;
  p.r.displayUiInk4(p.ink.data(), HalDisplay::FAST_REFRESH, HalDisplay::INK4_WAVE_DEFAULT | HalDisplay::INK4_WAVE_UI);
  CHECK(p.display.ink4Refreshes == 1 && p.display.lastWave == 0x92 && p.display.lastInk == p.ink.data(),
        "displayUiInk4 shows the canvas");
  CHECK(!p.r.lastUiValid_, "after a grey page the next black-and-white frame is never skipped as unchanged");
  p.r.endUiInk();
  h.inner = false;
  p.r.displayBuffer(HalDisplay::FAST_REFRESH);
  CHECK(h.calls == 3 && p.display.bufferRefreshes == 2, "after endUiInk the panel again");
  CHECK(p.r.inkTarget_ == nullptr && !p.r.uiInkActive(), "endUiInk ends the canvas");
}

void greyFlowsFlatten() {
  Panel p;
  Hook h{&p.r};
  p.r.beginUiInk(p.ink.data(), present, &h);
  glyph4(p.r, 50, 60, 2, 1, 15, true);
  glyph4(p.r, 60, 60, 2, 1, 4, true);
  p.r.setRenderMode(GfxRenderer::GRAYSCALE_LSB);
  CHECK(p.black(50, 60) && p.black(51, 60) && !p.black(60, 60), "the canvas text is merged into the frame");
  CHECK(!p.r.uiInkActive() && p.r.uiInkFlattened() && p.r.inkTarget_ == nullptr, "the mode ended, flattened");
  p.r.setRenderMode(GfxRenderer::BW);
  p.r.displayBuffer(HalDisplay::FAST_REFRESH);
  CHECK(h.calls == 0 && p.display.bufferRefreshes == 1, "the rest of the frame is plain black and white");
  glyph2(p.r, 70, 60, 2, 1, 3, true);
  CHECK(p.black(70, 60), "text after the flatten goes to the frame");
}

void rowsSeeCanvasText() {
  Panel p;
  Hook h{&p.r};
  p.r.beginUiInk(p.ink.data(), present, &h);
  CHECK(p.r.logicalRowBlank(77) && !p.r.rowHasInk(77, 0, kW), "empty row");
  glyph4(p.r, 300, 77, 1, 1, 2, true);
  CHECK(!p.r.logicalRowBlank(77) && p.r.rowHasInk(77, 0, kW), "canvas ink makes the row text");
  CHECK(!p.r.rowHasInk(77, 0, 300) && p.r.rowHasInk(77, 300, 301), "rowHasInk honours its span");
}

void mergeAndUnmerge() {
  std::vector<uint8_t> ink(4 * 4, 0);
  std::vector<uint8_t> frame(4, 0xFF);
  const auto set = [&](const int px, const uint8_t v) {
    uint8_t& b = ink[px >> 1];
    b = static_cast<uint8_t>((px & 1) ? (b & 0x0F) | (v << 4) : (b & 0xF0) | v);
  };
  set(3, 15);  // frame byte 0, bit 0x10
  set(8, 5);   // byte 1, MSB
  set(15, 4);  // byte 1, LSB: below the threshold
  set(22, 9);  // byte 2, bit 0x02
  inkCanvas::merge(frame.data(), ink.data(), 4);
  CHECK(frame[0] == 0xEF && frame[1] == 0x7F && frame[2] == 0xFD && frame[3] == 0xFF, "merge %02x %02x %02x %02x",
        frame[0], frame[1], frame[2], frame[3]);
  inkCanvas::unmerge(frame.data(), ink.data(), 4);
  CHECK(std::all_of(frame.begin(), frame.end(), [](const uint8_t b) { return b == 0xFF; }), "unmerge restores it");
  // A frame with a black line elsewhere survives the round trip.
  frame[3] = 0x00;
  inkCanvas::merge(frame.data(), ink.data(), 4);
  inkCanvas::unmerge(frame.data(), ink.data(), 4);
  CHECK(frame[3] == 0x00 && frame[0] == 0xFF, "pixels without ink keep their frame value");
  for (int b = 0; b < 256; ++b) {
    const uint8_t q[4] = {static_cast<uint8_t>(b), 0, 0, 0};
    const uint8_t expect = static_cast<uint8_t>((((b & 15) >= 5) ? 0x80 : 0) | (((b >> 4) >= 5) ? 0x40 : 0));
    CHECK(inkCanvas::blackBits(q) == expect, "blackBits(%02x)", b);
  }
}

void presentPolicy() {
  using S = SystemTextAa;
  constexpr auto F = HalDisplay::FAST_REFRESH;
  CHECK(S::presentsGrey(true, F, true, true), "a screen's first frame is grey");
  CHECK(!S::presentsGrey(false, F, true, true), "a quick update answering input is black and white");
  CHECK(S::presentsGrey(false, HalDisplay::HALF_REFRESH, true, true), "HALF goes grey");
  CHECK(S::presentsGrey(false, F, false, true), "an update nobody asked for goes grey at once");
  CHECK(S::presentsGrey(false, F, true, false), "quick black and white off: grey");
  CHECK(S::cleanDue(true, F, 15, 15) && !S::cleanDue(true, F, 14, 15), "clean after `every` grey refreshes");
  CHECK(!S::cleanDue(false, F, 99, 15), "only at a screen's first frame");
  CHECK(!S::cleanDue(true, HalDisplay::HALF_REFRESH, 99, 15), "a HALF is already clean");
  CHECK(!S::cleanDue(true, F, 1000000, INT_MAX), "刷新频率 never");
  CHECK(S::settleWaitMs(1000, 500, 0) == 200, "700 ms after the black-and-white present");
  CHECK(S::settleWaitMs(1300, 500, 0) == 0, "due");
  CHECK(S::settleWaitMs(1000, 500, 900) == 600, "input since restarts the wait");
  CHECK(S::settleWaitMs(1000, 500, 400) == 200, "input before the present does not");
  CHECK(S::settleWaitMs(0x100, 0xFFFFFF00u, 0) == 188, "wraps");
  CHECK(S::excludedScreen("KeyboardEntry") && S::excludedScreen("LuaApp") && S::excludedScreen("Huabao") &&
            !S::excludedScreen("Home") && !S::excludedScreen("Settings"),
        "excluded screens");
}

}  // namespace

int main() {
  blackTextGoesToTheCanvasOnly();
  whiteTextStaysInTheFrameAndErasesTheCanvas();
  readerInkPassIsUnchanged();
  fillsAndClearsClearTheCanvasUnderThem();
  regionCopiesCarryTheTextBlackAndWhite();
  displayGoesToThePresent();
  greyFlowsFlatten();
  rowsSeeCanvasText();
  mergeAndUnmerge();
  presentPolicy();
  std::printf("system text AA: all checks passed\n");
  return 0;
}
