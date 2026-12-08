// Core renderer state: setup, framebuffer ownership and loans, orientation,
// panel refresh, tiled-grayscale strip targets, grayscale planes and region
// snapshots. Drawing lives in GfxRendererPrimitives.cpp / GfxRendererBitmap.cpp,
// text in GfxRendererText.cpp and font residency in GfxRendererFonts.cpp.
#include "GfxRenderer.h"

#include <bobo/panel_driver.h>
#include <BuildScratch.h>
#include <bobo/sys.h>
#include <bobo/log.h>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <MemoryManager.h>
#include <SdCardFont.h>
#include <TtfEpdFont.h>
#include <Utf8.h>
#include <bobo/os.h>

#include <algorithm>
#include <cassert>
#include <cstring>

#include "FontCacheManager.h"
#include "GfxRendererInternal.h"
#include "GlyphBitmap.h"
#include "InkCanvas.h"

using gfxInternal::rotateCoordinates;

void GfxRenderer::begin() {
  frameBuffer = display.getFrameBuffer();
  if (!frameBuffer) {
    LOG_ERR("GFX", "!! No framebuffer");
    assert(false);
  }
  panelWidth = display.getDisplayWidth();
  panelHeight = display.getDisplayHeight();
  panelWidthBytes = display.getDisplayWidthBytes();
  frameBufferSize = display.getBufferSize();
  bwBufferChunks.assign((frameBufferSize + BW_BUFFER_CHUNK_SIZE - 1) / BW_BUFFER_CHUNK_SIZE, nullptr);

  // Evictable-cache sinks for the SDK memory manager: layout's OOM choke
  // points (WordStore/TextBlock) call ensureFree() to flush these and retry
  // before failing a section build. Both caches rebuild transparently from SD
  // or flash on the next glyph access. The SD-font persistent advance table is
  // deliberately NOT a sink: evicting it mid-paragraph would make later
  // measurements in the same layout pass return 0-width advances.
  auto& memoryManager = freeink::MemoryManager::instance();
  memoryManager.registerSink({"gfx.renderGlyphCache", 50, [this](size_t) -> size_t {
                                if (!fontCacheManager_ || fontCacheManager_->isScanning()) return 0;
                                const size_t before = freeink::MemoryManager::instance().freeBytes();
                                fontCacheManager_->clearCache();
                                const size_t after = freeink::MemoryManager::instance().freeBytes();
                                return after > before ? after - before : 0;
                              }});
  memoryManager.registerSink({"gfx.sdFontMini", 60, [this](size_t) -> size_t {
                                const size_t before = freeink::MemoryManager::instance().freeBytes();
                                for (auto& entry : sdCardFonts_) {
                                  if (entry.second) entry.second->clearCache();
                                }
                                const size_t after = freeink::MemoryManager::instance().freeBytes();
                                return after > before ? after - before : 0;
                              }});
#if CROSSPOINT_VECTOR_FONTS
  // TTF glyph arenas are safe to shed mid-layout, unlike the SD-font advance
  // table: metrics re-fault through FreeType with identical values, so layout
  // cannot silently corrupt — the cost is re-rasterizing on the next draw.
  memoryManager.registerSink({"gfx.ttfGlyphArenas", 70, [this](size_t) -> size_t {
                                const size_t before = freeink::MemoryManager::instance().freeBytes();
                                for (auto& entry : ttfFonts_) {
                                  if (entry.second) entry.second->releaseResidentCaches();
                                }
                                const size_t after = freeink::MemoryManager::instance().freeBytes();
                                return after > before ? after - before : 0;
                              }});
#endif
}

void GfxRenderer::releaseFrameBufferForBuild() {
  // Lend the framebuffer's bytes IN PLACE: the allocation is never freed, so
  // it cannot move and repeated loans cannot fragment the heap (the previous
  // free+realloc model measurably decayed the max contiguous block over a
  // session). The bytes are deposited in the build-scratch registry so
  // memory-hungry build phases (e.g. InflateStream's tinfl state + window)
  // can claim them instead of allocating.
  uint32_t size = 0;
  uint8_t* scratch = display.lendFrameBufferStorage(&size);
  frameBuffer = nullptr;
  frameBufferLoans++;
  if (scratch) {
    buildscratch::lend(scratch, size);
  }
}

bool GfxRenderer::restoreFrameBufferAfterBuild() {
  buildscratch::reclaim();
  display.returnFrameBufferStorage();  // cannot fail: the allocation was never freed
  frameBuffer = display.getFrameBuffer();
  return frameBuffer != nullptr;
}

GfxRenderer::FrameBufferLoan::FrameBufferLoan(GfxRenderer& renderer) : renderer_(renderer) {
  // Nesting guard: if the framebuffer is already lent out (an outer loan),
  // stay inert so this end() cannot return storage the outer loan still owns.
  if (!renderer_.hasFrameBuffer()) return;
  renderer_.releaseFrameBufferForBuild();
  active_ = true;
}

void GfxRenderer::FrameBufferLoan::end() {
  if (!active_) return;
  active_ = false;
  if (!renderer_.restoreFrameBufferAfterBuild()) {
    // Only reachable if the framebuffer never existed, which begin() already
    // asserts against; kept as a backstop since running blind helps nobody.
    LOG_ERR("GFX", "Framebuffer restore failed - restarting");
    bobo::sys::restart();
  }
}

bool GfxRenderer::isFontCacheScanning() const { return fontCacheManager_ && fontCacheManager_->isScanning(); }

void GfxRenderer::insertFont(const int fontId, EpdFontFamily font) {
  auto result = fontMap.insert({fontId, font});
  if (!result.second) {
    LOG_ERR("GFX", "Font ID %d already registered, ignoring duplicate", fontId);
  }
}

// Output of screenRectToAlignedMemRect: a rectangle in panel-memory
// coordinates whose x and width are guaranteed to be multiples of 8 (the
// SDK's EInkDisplay::displayWindow alignment requirement). `valid == false`
// means the input was empty or fully outside the panel.
struct AlignedMemRect {
  uint16_t x = 0;
  uint16_t y = 0;
  uint16_t w = 0;
  uint16_t h = 0;
  bool valid = false;
};

// Translate a screen-coordinate rectangle (the coordinate system used by
// fillRect / drawText / the rest of the renderer's public API) into a
// panel-memory rectangle suitable for direct framebuffer indexing. Rotates
// the rectangle's two opposite corners with rotateCoordinates(), takes the
// bounding box (which naturally swaps width/height in Portrait /
// PortraitInverted), then snaps the x extent outward to multiples of 8 and
// clamps to panel bounds. Precondition: panel dims are multiples of 8 (true
// for the 800x480 panel), so clamping cannot re-break alignment.
static AlignedMemRect screenRectToAlignedMemRect(GfxRenderer::Orientation orientation, int sx, int sy, int sw, int sh,
                                                 uint16_t panelWidth, uint16_t panelHeight) {
  AlignedMemRect out;
  if (sw <= 0 || sh <= 0) return out;

  int x0, y0, x1, y1;
  rotateCoordinates(orientation, sx, sy, &x0, &y0, panelWidth, panelHeight);
  rotateCoordinates(orientation, sx + sw - 1, sy + sh - 1, &x1, &y1, panelWidth, panelHeight);

  const int memXLo = std::min(x0, x1);
  const int memYLo = std::min(y0, y1);
  const int memXHi = std::max(x0, x1) + 1;  // exclusive upper bound
  const int memYHi = std::max(y0, y1) + 1;

  // Snap x outward to multiples of 8.
  int alignedXLo = memXLo & ~0x7;        // round down
  int alignedXHi = (memXHi + 7) & ~0x7;  // round up

  if (alignedXLo < 0) alignedXLo = 0;
  if (alignedXHi > panelWidth) alignedXHi = panelWidth;
  int clampedYLo = memYLo;
  int clampedYHi = memYHi;
  if (clampedYLo < 0) clampedYLo = 0;
  if (clampedYHi > panelHeight) clampedYHi = panelHeight;

  if (alignedXHi <= alignedXLo || clampedYHi <= clampedYLo) return out;

  out.x = static_cast<uint16_t>(alignedXLo);
  out.y = static_cast<uint16_t>(clampedYLo);
  out.w = static_cast<uint16_t>(alignedXHi - alignedXLo);
  out.h = static_cast<uint16_t>(clampedYHi - clampedYLo);
  out.valid = true;
  return out;
}

// For performance measurement (using static to allow "const" methods)
static unsigned long start_ms = 0;

void GfxRenderer::clearScreen(const uint8_t color) const {
  start_ms = bobo::os::now_ms();
  if (_stripActive) {
    // Clear only the active band's scratch, not the shared framebuffer.
    memset(_stripBuf, color, static_cast<size_t>(panelWidthBytes) * _stripRows);
    return;
  }
  if (uiInk_ && inkTarget_) memset(inkTarget_, 0, static_cast<size_t>(panelWidth / 2) * panelHeight);
  display.clearScreen(color);
}

void GfxRenderer::beginStripTarget(uint8_t* scratch, int stripY0, int stripRows) const {
  flattenUiInk();  // strips are a grey flow: the rest of the frame is black and white
  // Band is caller-guaranteed in-bounds (the reader's grayscale loop computes
  // it); assert catches future misuse in debug before it mis-renders or wraps
  // the downstream uint16_t cast in writeGrayscalePlaneStrip.
  assert(scratch != nullptr && stripRows > 0 && stripY0 >= 0 && stripY0 <= static_cast<int>(panelHeight) - stripRows);
  _stripBuf = scratch;
  _stripY0 = stripY0;
  _stripRows = stripRows;
  _stripActive = true;
}

void GfxRenderer::endStripTarget() const {
  _stripActive = false;
  _stripBuf = nullptr;
  _stripY0 = 0;
  _stripRows = 0;
}

bool GfxRenderer::glyphIntersectsStrip(int x0, int y0, int x1, int y1) const {
  if (!_stripActive) {
    return true;
  }
  // Rotate the two opposite bbox corners to physical coords. For 90-degree
  // orientations the physical bbox stays axis-aligned, so min/max of the two
  // rotated corners' Y bounds the glyph's physical y-extent.
  int ax, ay, bx, by;
  rotateCoordinates(orientation, x0, y0, &ax, &ay, panelWidth, panelHeight);
  rotateCoordinates(orientation, x1, y1, &bx, &by, panelWidth, panelHeight);
  const int minY = ay < by ? ay : by;
  const int maxY = ay > by ? ay : by;
  return !(maxY < _stripY0 || minY >= _stripY0 + _stripRows);
}

void GfxRenderer::invertScreen() const {
  for (uint32_t i = 0; i < frameBufferSize; i++) {
    frameBuffer[i] = ~frameBuffer[i];
  }
}

HalDisplay::RefreshMode GfxRenderer::applyPromotedRefresh(const HalDisplay::RefreshMode refreshMode) const {
  if (!promotedRefreshPending_) return refreshMode;
  promotedRefreshPending_ = false;
  return promotedRefresh_;
}

void GfxRenderer::beginUiFrame(bool enabled) {
  start_ms = bobo::os::now_ms();
  uiMonoFrame_ = enabled;
  if (!enabled) lastUiValid_ = false;
}
void GfxRenderer::displayBuffer(HalDisplay::RefreshMode refreshMode) const {
  const auto began = bobo::os::now_ms();
  refreshMode = applyPromotedRefresh(refreshMode);
  if (uiInkPresent_ && !uiInkPresenting_) {  // system-wide text AA: its present decides (beginUiInk)
    uiInkPresenting_ = true;
    uiInkPresent_(uiInkContext_, refreshMode);
    uiInkPresenting_ = false;
    return;
  }
  const bool inverted = display.isInverted();
  if (uiMonoFrame_ && refreshMode == HalDisplay::FAST_REFRESH) {
    const uint32_t crc = bobo::sys::crc32_le(0, frameBuffer, frameBufferSize);
    if (lastUiValid_ && crc == lastUiCrc_ && inverted == lastUiInverted_) {
      LOG_DBG("GFX", "UI frame unchanged; refresh skipped");
      return;
    }
    lastUiCrc_ = crc;
    lastUiInverted_ = inverted;
    lastUiValid_ = true;
  } else
    lastUiValid_ = false;
  display.displayBuffer(refreshMode, fadingFix);
  LOG_DBG("GFX", "UI frame draw=%lums refresh=%lums", began - start_ms, bobo::os::now_ms() - began);
}

uint8_t GfxRenderer::screenGrayPixel(uint32_t position) const {
  if (position >= frameBufferSize * 8) return 3;
  const uint32_t index = position >> 3;
  const uint8_t bit = 0x80u >> (position & 7);
  uint8_t shade = (frameBuffer[index] & bit) ? 3 : 0;
  return display.isInverted() ? 3 - shade : shade;
}

void GfxRenderer::displayBufferAsync(HalDisplay::RefreshMode refreshMode) const {
  if (uiInkPresent_ && !uiInkPresenting_) {  // system-wide text AA: one synchronous present
    displayBuffer(refreshMode);
    return;
  }
  refreshMode = applyPromotedRefresh(refreshMode);
  // The async path has no turn-off-screen hook, which the sunlight fading fix
  // relies on; keep those users on the blocking path.
  if (fadingFix) {
    display.displayBuffer(refreshMode, fadingFix);
    return;
  }
  display.displayBufferAsync(refreshMode);
}

void GfxRenderer::waitRefreshComplete() const { display.waitRefreshComplete(); }

bool GfxRenderer::supportsAsyncRefresh() const { return !fadingFix && display.supportsAsyncRefresh(); }

HalDisplay::GrayscaleCapabilities GfxRenderer::grayscaleCapabilities(HalDisplay::GrayscaleMode mode) const {
  auto caps = display.grayscaleCapabilities(mode);
  if (fadingFix) caps.asyncBase = false;
  return caps;
}

bool GfxRenderer::supportsAsyncGrayscaleBase() const { return grayscaleCapabilities().asyncBase; }

size_t GfxRenderer::readFramebufferRegion(int x, int y, int w, int h, uint8_t* dst, size_t dstCapacity) const {
  if (dst == nullptr || w <= 0 || h <= 0) return 0;

  const AlignedMemRect mem = screenRectToAlignedMemRect(orientation, x, y, w, h, panelWidth, panelHeight);
  if (!mem.valid) return 0;

  const size_t rowBytes = mem.w / 8;  // exact: mem.w is a multiple of 8
  const size_t needed = rowBytes * mem.h;
  if (needed > dstCapacity) return 0;

  for (uint16_t row = 0; row < mem.h; ++row) {
    const uint32_t first = static_cast<uint32_t>(mem.y + row) * panelWidthBytes + (mem.x / 8);
    const uint8_t* srcRow = frameBuffer + first;
    uint8_t* dstRow = dst + (static_cast<size_t>(row) * rowBytes);
    memcpy(dstRow, srcRow, rowBytes);
    if (uiInk_ && inkTarget_) {  // the text the canvas holds, black and white
      for (size_t b = 0; b < rowBytes; ++b) {
        dstRow[b] = static_cast<uint8_t>(dstRow[b] & ~inkCanvas::blackBits(inkTarget_ + 4 * (first + b)));
      }
    }
  }
  return needed;
}

void GfxRenderer::writeFramebufferRegion(int x, int y, int w, int h, const uint8_t* src) {
  if (src == nullptr || w <= 0 || h <= 0) return;

  const AlignedMemRect mem = screenRectToAlignedMemRect(orientation, x, y, w, h, panelWidth, panelHeight);
  if (!mem.valid) return;

  const size_t rowBytes = mem.w / 8;  // exact: mem.w is a multiple of 8

  for (uint16_t row = 0; row < mem.h; ++row) {
    const uint8_t* srcRow = src + (static_cast<size_t>(row) * rowBytes);
    uint8_t* dstRow = frameBuffer + (static_cast<uint32_t>(mem.y + row) * panelWidthBytes) + (mem.x / 8);
    memcpy(dstRow, srcRow, rowBytes);
  }
  // The region shows what the bytes hold (their text black and white): no grey of what was there.
  if (uiInk_ && inkTarget_) {
    inkCanvas::clearRect(inkTarget_, panelWidth / 2, mem.x, mem.y, mem.x + mem.w - 1, mem.y + mem.h - 1);
  }
}

bool GfxRenderer::logicalRowBlank(const int y) const {
  if (frameBuffer == nullptr || y < 0 || y >= getScreenHeight()) return false;
  const int width = getScreenWidth();
  for (int x = 0; x < width; ++x) {
    int phyX = 0, phyY = 0;
    rotateCoordinates(orientation, x, y, &phyX, &phyY, panelWidth, panelHeight);
    // drawPixel(state = black) clears the bit: a set bit is paper.
    if (!(frameBuffer[static_cast<uint32_t>(phyY) * panelWidthBytes + (phyX >> 3)] & (0x80u >> (phyX & 7)))) {
      return false;
    }
    if (uiInk_ && inkTarget_ && inkCanvas::at(inkTarget_, panelWidth / 2, phyX, phyY)) return false;  // its text
  }
  return true;
}

// Note: Internal driver treats screen in command orientation; this library exposes a logical orientation
int GfxRenderer::getScreenWidth() const {
  switch (orientation) {
    case Portrait:
    case PortraitInverted:
      // 480px wide in portrait logical coordinates
      return panelHeight;
    case LandscapeClockwise:
    case LandscapeCounterClockwise:
      // 800px wide in landscape logical coordinates
      return panelWidth;
  }
  return panelHeight;
}

int GfxRenderer::getScreenHeight() const {
  switch (orientation) {
    case Portrait:
    case PortraitInverted:
      // 800px tall in portrait logical coordinates
      return panelWidth;
    case LandscapeClockwise:
    case LandscapeCounterClockwise:
      // 480px tall in landscape logical coordinates
      return panelHeight;
  }
  return panelWidth;
}

void GfxRenderer::tapToLogical(float nx, float ny, int& outX, int& outY) const {
  int phyX = static_cast<int>(nx * panelWidth);
  int phyY = static_cast<int>(ny * panelHeight);
  if (phyX < 0) phyX = 0;
  if (phyX > panelWidth - 1) phyX = panelWidth - 1;
  if (phyY < 0) phyY = 0;
  if (phyY > panelHeight - 1) phyY = panelHeight - 1;

  switch (orientation) {
    case Portrait:
      outX = panelHeight - 1 - phyY;
      outY = phyX;
      break;
    case PortraitInverted:
      outX = phyY;
      outY = panelWidth - 1 - phyX;
      break;
    case LandscapeClockwise:
      outX = panelWidth - 1 - phyX;
      outY = panelHeight - 1 - phyY;
      break;
    case LandscapeCounterClockwise:
    default:
      outX = phyX;
      outY = phyY;
      break;
  }
}

namespace {
// Byte-aligned framebuffer span covered by a logical rect: physical rows
// [y0, y0 + rowCount), bytes [byteX0, byteX0 + bytesPerRow) of each row.
struct RegionSpan {
  int y0;
  int byteX0;
  int bytesPerRow;
  int rowCount;
  size_t size() const { return static_cast<size_t>(bytesPerRow) * static_cast<size_t>(rowCount); }
};

// Translate a logical rect through rotateCoordinates and take the bounding
// box of its four corners on the physical panel, clamped to the panel. The x
// bounds are widened to byte boundaries on either side so per-row memcpy stays
// byte-aligned even when the logical rect doesn't. Returns false if the rect
// ends up fully off-panel.
bool logicalRectToRegionSpan(GfxRenderer::Orientation orientation, int lx, int ly, int lw, int lh, uint16_t panelWidth,
                             uint16_t panelHeight, RegionSpan* out) {
  if (lw <= 0 || lh <= 0) return false;
  int minX = INT32_MAX;
  int minY = INT32_MAX;
  int maxX = INT32_MIN;
  int maxY = INT32_MIN;
  const int corners[4][2] = {{lx, ly}, {lx + lw - 1, ly}, {lx, ly + lh - 1}, {lx + lw - 1, ly + lh - 1}};
  for (auto& c : corners) {
    int phyX;
    int phyY;
    rotateCoordinates(orientation, c[0], c[1], &phyX, &phyY, panelWidth, panelHeight);
    if (phyX < minX) minX = phyX;
    if (phyY < minY) minY = phyY;
    if (phyX > maxX) maxX = phyX;
    if (phyY > maxY) maxY = phyY;
  }
  if (minX < 0) minX = 0;
  if (minY < 0) minY = 0;
  if (maxX >= panelWidth) maxX = panelWidth - 1;
  if (maxY >= panelHeight) maxY = panelHeight - 1;
  if (minX > maxX || minY > maxY) return false;
  out->y0 = minY;
  out->byteX0 = minX / 8;
  out->bytesPerRow = maxX / 8 - minX / 8 + 1;
  out->rowCount = maxY - minY + 1;
  return true;
}
}  // namespace

size_t GfxRenderer::getRegionByteSize(int lx, int ly, int lw, int lh) const {
  RegionSpan span;
  if (!logicalRectToRegionSpan(orientation, lx, ly, lw, lh, panelWidth, panelHeight, &span)) {
    return 0;
  }
  return span.size();
}

bool GfxRenderer::copyRegionToBuffer(int lx, int ly, int lw, int lh, uint8_t* buf, size_t bufSize) const {
  RegionSpan span;
  if (!logicalRectToRegionSpan(orientation, lx, ly, lw, lh, panelWidth, panelHeight, &span)) {
    return false;
  }
  if (bufSize < span.size() || !frameBuffer || !buf) return false;
  for (int row = 0; row < span.rowCount; row++) {
    const size_t first = static_cast<size_t>(span.y0 + row) * panelWidthBytes + span.byteX0;
    uint8_t* dst = buf + row * span.bytesPerRow;
    memcpy(dst, frameBuffer + first, span.bytesPerRow);
    if (uiInk_ && inkTarget_) {  // the text the canvas holds, black and white (readFramebufferRegion)
      for (int b = 0; b < span.bytesPerRow; ++b) {
        dst[b] = static_cast<uint8_t>(dst[b] & ~inkCanvas::blackBits(inkTarget_ + 4 * (first + b)));
      }
    }
  }
  return true;
}

bool GfxRenderer::copyBufferToRegion(int lx, int ly, int lw, int lh, const uint8_t* buf, size_t bufSize) const {
  RegionSpan span;
  if (!logicalRectToRegionSpan(orientation, lx, ly, lw, lh, panelWidth, panelHeight, &span)) {
    return false;
  }
  if (bufSize < span.size() || !frameBuffer || !buf) return false;
  for (int row = 0; row < span.rowCount; row++) {
    uint8_t* dst = frameBuffer + (span.y0 + row) * panelWidthBytes + span.byteX0;
    memcpy(dst, buf + row * span.bytesPerRow, span.bytesPerRow);
  }
  if (uiInk_ && inkTarget_) {  // as writeFramebufferRegion: the bytes carry their own text
    inkCanvas::clearRect(inkTarget_, panelWidth / 2, span.byteX0 * 8, span.y0, (span.byteX0 + span.bytesPerRow) * 8 - 1,
                         span.y0 + span.rowCount - 1);
  }
  return true;
}

uint8_t* GfxRenderer::getFrameBuffer() const { return frameBuffer; }

size_t GfxRenderer::getBufferSize() const { return frameBufferSize; }

void GfxRenderer::displayGrayscaleBase(HalDisplay::RefreshMode fallback) const {
  flattenUiInk();
  absoluteGrayPlanes = false;
  display.displayGrayscaleBase(fallback, fadingFix);
}

bool GfxRenderer::displayGrayscaleBase(HalDisplay::GrayscaleMode mode, HalDisplay::RefreshMode fallback) const {
  flattenUiInk();
  absoluteGrayPlanes = false;
  if (!display.displayGrayscaleBase(mode, fallback, fadingFix)) return false;
  absoluteGrayPlanes = mode != HalDisplay::GrayscaleMode::Overlay;
  return true;
}

void GfxRenderer::preconditionGrayscale() const { display.preconditionGrayscale(); }

void GfxRenderer::preconditionGrayscale(int x, int y, int w, int h) const {
  if (w <= 0 || h <= 0) return;
  // Rotate the logical rect's opposite corners to physical panel coords; the
  // physical bbox stays axis-aligned for all four orientations.
  int ax, ay, bx, by;
  rotateCoordinates(orientation, x, y, &ax, &ay, panelWidth, panelHeight);
  rotateCoordinates(orientation, x + w - 1, y + h - 1, &bx, &by, panelWidth, panelHeight);
  int x0 = ax < bx ? ax : bx, x1 = ax > bx ? ax : bx;
  int y0 = ay < by ? ay : by, y1 = ay > by ? ay : by;
  if (x0 < 0) x0 = 0;
  if (y0 < 0) y0 = 0;
  if (x1 >= panelWidth) x1 = panelWidth - 1;
  if (y1 >= panelHeight) y1 = panelHeight - 1;
  if (x1 < x0 || y1 < y0) return;
  display.preconditionGrayscale(static_cast<uint16_t>(x0), static_cast<uint16_t>(y0),
                                static_cast<uint16_t>(x1 - x0 + 1), static_cast<uint16_t>(y1 - y0 + 1));
}

void GfxRenderer::copyGrayscaleLsbBuffers() const { display.copyGrayscaleLsbBuffers(frameBuffer); }

void GfxRenderer::copyGrayscaleMsbBuffers() const { display.copyGrayscaleMsbBuffers(frameBuffer); }

void GfxRenderer::displayGrayBuffer() const {
  display.displayGrayBuffer(fadingFix);
  absoluteGrayPlanes = false;
}

void GfxRenderer::setRenderMode(RenderMode mode) {
  if (mode != BW) flattenUiInk();
  if (mode == BW && absoluteGrayPlanes) {
    display.cleanupGrayscaleBuffers(nullptr);  // cancel an unfinished absolute pass
    absoluteGrayPlanes = false;
  }
  renderMode = mode;
}

void GfxRenderer::writeGrayscalePlaneStrip(bool lsbPlane, const uint8_t* scratch, int yStart, int numRows) const {
  // Guard the uint16_t casts below: a negative would wrap to a huge length.
  assert(yStart >= 0 && numRows > 0 && yStart <= static_cast<int>(panelHeight) - numRows);
  display.writeGrayscalePlaneStrip(lsbPlane, scratch, static_cast<uint16_t>(yStart), static_cast<uint16_t>(numRows));
}

bool GfxRenderer::supportsStripGrayscale() const { return grayscaleCapabilities().stripUploads; }

bool GfxRenderer::combinesGrayscaleBase() const {
  return grayscaleCapabilities().base == HalDisplay::GrayscaleBase::Combined;
}

void GfxRenderer::freeBwBufferChunks() {
  for (auto& bwBufferChunk : bwBufferChunks) {
    if (bwBufferChunk) {
      free(bwBufferChunk);
      bwBufferChunk = nullptr;
    }
  }
}

/**
 * This should be called before grayscale buffers are populated.
 * A `restoreBwBuffer` call should always follow the grayscale render if this method was called.
 * Uses chunked allocation to avoid needing 48KB of contiguous memory.
 * Returns true if buffer was stored successfully, false if allocation failed.
 */
bool GfxRenderer::storeBwBuffer() {
  flattenUiInk();  // the stored page carries its text
  // Allocate and copy each chunk
  for (size_t i = 0; i < bwBufferChunks.size(); i++) {
    // Check if any chunks are already allocated
    if (bwBufferChunks[i]) {
      LOG_ERR("GFX", "!! BW buffer chunk %zu already stored - this is likely a bug, freeing chunk", i);
      free(bwBufferChunks[i]);
      bwBufferChunks[i] = nullptr;
    }

    const size_t offset = i * BW_BUFFER_CHUNK_SIZE;
    const size_t chunkSize = std::min(BW_BUFFER_CHUNK_SIZE, static_cast<size_t>(frameBufferSize - offset));
    bwBufferChunks[i] = static_cast<uint8_t*>(malloc(chunkSize));

    if (!bwBufferChunks[i]) {
      LOG_ERR("GFX", "!! Failed to allocate BW buffer chunk %zu (%zu bytes)", i, chunkSize);
      // Free previously allocated chunks
      freeBwBufferChunks();
      return false;
    }

    memcpy(bwBufferChunks[i], frameBuffer + offset, chunkSize);
  }

  LOG_DBG("GFX", "Stored BW buffer in %zu chunks (%zu bytes each)", bwBufferChunks.size(), BW_BUFFER_CHUNK_SIZE);
  return true;
}

/**
 * This can only be called if `storeBwBuffer` was called prior to the grayscale render.
 * It should be called to restore the BW buffer state after grayscale rendering is complete.
 * Uses chunked restoration to match chunked storage.
 */
void GfxRenderer::restoreBwBuffer(const bool resyncPanelBaseline) {
  // Check if all chunks are allocated
  bool missingChunks = false;
  for (const auto& bwBufferChunk : bwBufferChunks) {
    if (!bwBufferChunk) {
      missingChunks = true;
      break;
    }
  }

  if (missingChunks) {
    freeBwBufferChunks();
    return;
  }

  for (size_t i = 0; i < bwBufferChunks.size(); i++) {
    const size_t offset = i * BW_BUFFER_CHUNK_SIZE;
    const size_t chunkSize = std::min(BW_BUFFER_CHUNK_SIZE, static_cast<size_t>(frameBufferSize - offset));
    memcpy(frameBuffer + offset, bwBufferChunks[i], chunkSize);
  }

  if (resyncPanelBaseline) {
    display.cleanupGrayscaleBuffers(frameBuffer);
  }

  freeBwBufferChunks();
  LOG_DBG("GFX", "Restored and freed BW buffer chunks");
}

/**
 * Cleanup grayscale buffers using the current frame buffer.
 * Use this when BW buffer was re-rendered instead of stored/restored.
 */
void GfxRenderer::cleanupGrayscaleWithFrameBuffer() const {
  if (frameBuffer) {
    display.cleanupGrayscaleBuffers(frameBuffer);
  }
}

void GfxRenderer::getOrientedViewableTRBL(int* outTop, int* outRight, int* outBottom, int* outLeft) const {
  // Board truth: the bezel insets live in the active profile (panel-native
  // portrait frame); this only rotates them into the current orientation.
  const bobo::display::ViewableInsets& vi = bobo::display::viewableInsets();
  switch (orientation) {
    case Portrait:
      *outTop = vi.top;
      *outRight = vi.right;
      *outBottom = vi.bottom;
      *outLeft = vi.left;
      break;
    case LandscapeClockwise:
      *outTop = vi.left;
      *outRight = vi.top;
      *outBottom = vi.right;
      *outLeft = vi.bottom;
      break;
    case PortraitInverted:
      *outTop = vi.bottom;
      *outRight = vi.left;
      *outBottom = vi.top;
      *outLeft = vi.right;
      break;
    case LandscapeCounterClockwise:
      *outTop = vi.right;
      *outRight = vi.bottom;
      *outBottom = vi.left;
      *outLeft = vi.top;
      break;
  }
}

// ---- System-wide text anti-aliasing (see GfxRenderer.h beginUiInk; src/components/SystemTextAa) -----------------
void GfxRenderer::beginUiInk(uint8_t* canvas, const UiInkPresent present, void* context) const {
  inkTarget_ = canvas;
  uiInk_ = canvas != nullptr;
  uiInkFlattened_ = false;
  uiInkPresenting_ = false;
  uiInkPresent_ = canvas ? present : nullptr;
  uiInkContext_ = context;
}

void GfxRenderer::endUiInk() const {
  if (uiInk_) inkTarget_ = nullptr;
  uiInk_ = false;
  uiInkPresent_ = nullptr;
  uiInkContext_ = nullptr;
}

void GfxRenderer::flattenUiInk() const {
  if (!uiInk_) return;
  if (frameBuffer && inkTarget_) inkCanvas::merge(frameBuffer, inkTarget_, frameBufferSize);
  endUiInk();
  uiInkFlattened_ = true;
}

void GfxRenderer::displayUiInk4(const uint8_t* canvas, const HalDisplay::RefreshMode mode, const uint8_t wave) const {
  lastUiValid_ = false;  // the glass no longer shows the last black-and-white UI frame
  display.displayInk4(canvas, mode, wave);
}
