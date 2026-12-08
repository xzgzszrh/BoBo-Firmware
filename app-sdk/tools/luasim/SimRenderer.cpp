// See SimRenderer.h. The primitives (GfxRendererPrimitives.cpp) and the glyph
// blitter (GfxRenderer::drawGlyphBitmap, extracted from GfxRendererText.cpp by
// gen_sources.py) are production code; the text walk below is the production one
// minus bidi, SD-card reading fonts and the per-glyph fallback (the UI faces' fallback
// is the same face, see src/BuiltinFonts.cpp). The SD system font is the UI faces'
// chain slot 0, as on the device.
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#define private public
#include "GfxRenderer.h"
#undef private
#include <EpdFont.h>
#include <EpdFontFamily.h>
#include <TtfEpdFont.h>
#include <Utf8.h>
#include <builtinFonts/bobo_digits_19.h>
#include <builtinFonts/bobo_digits_23.h>
#include <builtinFonts/bobo_digits_27.h>
#include <builtinFonts/bobo_digits_32.h>
#include <builtinFonts/bobo_t2s.h>

#include "GfxRendererInternal.h"
#include "GfxRendererPrimitives.cpp"
#include "GlyphBitmap.h"
#include "ScreenSize.inc"
#include "SimRenderer.h"
#include "fontIds.h"

using gfxInternal::rotateCoordinates;
using gfxInternal::trackingBetween;
#include "DrawGlyph.inc"

// Board table: src/BuiltinFonts.cpp kUiFaces, src/activities/MainTab.h statusBarHeight,
// src/activities/apps/LuaAppActivity.cpp scalePercent, src/components/UiDensity.h kPlusScalePermille,
// docs/eink4-plus-ui.md glass overlap; sf57 = the SiFli board, which builds LuaAppActivity with
// FREEINK_DEVICE_METALIO_EINK4PLUS=1 (same density) and has no glass overlap (bobo-sifli BoardConfig.h).
const SimBoard kSimBoards[3] = {
    {"s3", "3.97\" ESP32-S3 (480x800)", 800, 480, 0, 0, 0, 0, 28, 100, {8, 10, 12},
     {96 * 1024, 128 * 1024, 128 * 1024}, {768, 1024, 768}, 1000, false},
    {"plus", "4.7\" Plus ESP32-S31 (684x1216, glass inset)", 1216, 684, 6, 8, 10, 8, 38, 125, {10, 12, 15},
     {128 * 1024, 192 * 1024, 192 * 1024}, {768, 1024, 768}, 1120, true},
    {"sf57", "SiFli SF32LB57 (684x1216)", 1216, 684, 0, 0, 0, 0, 38, 125, {10, 12, 15},
     {128 * 1024, 192 * 1024, 192 * 1024}, {768, 1024, 768}, 1120, true},
};

const SimBoard* simBoard(const char* name) {
  if (!name) return nullptr;
  for (const auto& b : kSimBoards)
    if (!strcmp(b.name, name)) return &b;
  return nullptr;
}

namespace {
// Several panels may live in one process (the WebAssembly module serves sessions of different boards).
std::map<const GfxRenderer*, const SimBoard*>& boardOf() {
  static std::map<const GfxRenderer*, const SimBoard*> m;
  return m;
}
}  // namespace

void GfxRenderer::freeBwBufferChunks() {}
void GfxRenderer::clearScreen(const uint8_t color) const { memset(frameBuffer, color, frameBufferSize); }
void GfxRenderer::displayBuffer(HalDisplay::RefreshMode) const {}
bool GfxRenderer::drawBitmap(const Bitmap&, int, int, int, int, float, float, bool) const { return false; }

void GfxRenderer::getOrientedViewableTRBL(int* outTop, int* outRight, int* outBottom, int* outLeft) const {
  const auto it = boardOf().find(this);
  const SimBoard* b = it == boardOf().end() ? &kSimBoards[0] : it->second;
  *outTop = b->insetT, *outRight = b->insetR, *outBottom = b->insetB, *outLeft = b->insetL;
}

const uint8_t* GfxRenderer::getGlyphBitmap(const EpdFontData* fontData, const EpdGlyph* glyph) const {
  if (fontData->vectorBitmapHandler != nullptr) return fontData->vectorBitmapHandler(fontData->glyphMissCtx, glyph);
  return &fontData->bitmap[glyph->dataOffset];
}

namespace {
// A traditional character the UI face lacks draws as its simplified form
// (GfxRendererText.cpp uiSimplified).
uint32_t simplified(const EpdFontFamily& font, const uint32_t cp, const EpdFontFamily::Style style) {
  if (cp < kBoboT2s[0][0] || cp > kBoboT2s[kBoboT2sCount - 1][0] || font.hasCodepoint(cp, style)) return cp;
  const auto* end = kBoboT2s + kBoboT2sCount;
  const auto* it =
      std::lower_bound(kBoboT2s, end, cp, [](const uint16_t(&pair)[2], const uint32_t value) { return pair[0] < value; });
  return it != end && (*it)[0] == cp ? (*it)[1] : cp;
}

const EpdFontFamily* familyOf(const GfxRenderer& r, const int fontId) {
  const auto it = r.fontMap.find(fontId);
  return it == r.fontMap.end() ? nullptr : &it->second;
}
}  // namespace

int GfxRenderer::getFontAscenderSize(const int fontId) const {
  const auto* f = familyOf(*this, fontId);
  return f ? f->getData(EpdFontFamily::REGULAR)->ascender : 0;
}

int GfxRenderer::getLineHeight(const int fontId) const {
  const auto* f = familyOf(*this, fontId);
  return f ? f->getData(EpdFontFamily::REGULAR)->advanceY : 0;
}

int GfxRenderer::getTextAdvanceX(const int fontId, const char* text, EpdFontFamily::Style style, const int8_t tracking,
                                 BidiUtils::BidiBaseDir, TextMeasureMode) const {
  const auto* f = familyOf(*this, fontId);
  if (!f || !text) return 0;
  const auto& font = *f;
  uint32_t cp, prevCp = 0;
  int widthPx = 0;
  int32_t prevAdvanceFP = 0;
  while ((cp = utf8NextCodepoint(reinterpret_cast<const uint8_t**>(&text)))) {
    if (utf8IsCombiningMark(cp) || utf8IsZeroWidthFormat(cp)) continue;
    cp = simplified(font, cp, style);
    cp = font.applyLigatures(cp, text, style);
    if (prevCp != 0)
      widthPx += fp4::toPixel(prevAdvanceFP + font.getKerning(prevCp, cp, style)) + trackingBetween(prevCp, cp, tracking);
    const EpdGlyph* glyph = font.getGlyph(cp, style);
    prevAdvanceFP = glyph ? glyph->advanceX : 0;
    prevCp = cp;
  }
  return widthPx + fp4::toPixel(prevAdvanceFP);
}

int GfxRenderer::getTextWidth(const int fontId, const char* text, const EpdFontFamily::Style style,
                              BidiUtils::BidiBaseDir) const {
  return getTextAdvanceX(fontId, text, style);
}

void GfxRenderer::drawText(const int fontId, const int x, const int y, const char* text, const bool black,
                           const EpdFontFamily::Style style, BidiUtils::BidiBaseDir, const int8_t tracking) const {
  const auto* f = familyOf(*this, fontId);
  if (!f || !text || !*text) return;
  const auto& font = *f;
  const int yPos = y + font.getData(EpdFontFamily::REGULAR)->ascender;
  int lastBaseX = x;
  int32_t prevAdvanceFP = 0;
  uint32_t cp, prevCp = 0;
  const char* cursor = text;
  while ((cp = utf8NextCodepoint(reinterpret_cast<const uint8_t**>(&cursor)))) {
    if (utf8IsZeroWidthFormat(cp) || utf8IsCombiningMark(cp)) continue;
    cp = simplified(font, cp, style);
    cp = font.applyLigatures(cp, cursor, style);
    if (prevCp != 0)
      lastBaseX += fp4::toPixel(prevAdvanceFP + font.getKerning(prevCp, cp, style)) + trackingBetween(prevCp, cp, tracking);
    const EpdGlyph* glyph = font.getGlyph(cp, style);
    prevAdvanceFP = glyph ? glyph->advanceX : 0;
    prevCp = cp;
    if (!glyph) continue;
    const EpdFontData* data = font.getData(style);
    const uint8_t* bitmap = getGlyphBitmap(data, glyph);
    if (!bitmap) continue;
    const uint8_t bpp = data->is4Bit ? 4 : data->is2Bit ? 2 : 1;
    const glyphBitmap::Frame frame{lastBaseX + glyph->left, yPos - glyph->top, 1, 0, 0, 1};
    drawGlyphBitmap(bitmap, glyph->width, glyph->height, frame, bpp, renderMode, black);
  }
}

bool GfxRenderer::glyphIntersectsStrip(int, int, int, int) const { return true; }

void GfxRenderer::insertFont(const int fontId, EpdFontFamily font) { fontMap.insert({fontId, font}); }

namespace {
// src/BuiltinFonts.cpp: the big numeral faces (bold = the same face).
const EpdFont kDigits19(&bobo_digits_19), kDigits23(&bobo_digits_23), kDigits27(&bobo_digits_27),
    kDigits32(&bobo_digits_32);
constexpr int kFaceIds[3][2] = {
    {SMALL_FONT_ID, CJK_UI_8_FONT_ID}, {UI_10_FONT_ID, CJK_UI_10_FONT_ID}, {UI_12_FONT_ID, CJK_UI_12_FONT_ID}};
}  // namespace

SimPanel::SimPanel(const SimBoard& b, const uint8_t* ttf, const size_t ttfBytes, const uint8_t* systemTtf,
                   const size_t systemTtfBytes)
    : board(b), renderer(display) {
  fb.assign(static_cast<size_t>(b.panelW) * b.panelH / 8, 0xFF);
  renderer.frameBuffer = fb.data();
  renderer.panelWidth = b.panelW;
  renderer.panelHeight = b.panelH;
  renderer.panelWidthBytes = b.panelW / 8;
  renderer.frameBufferSize = static_cast<uint32_t>(fb.size());
  renderer.setOrientation(GfxRenderer::Portrait);
  renderer.uiMonoFrame_ = true;
  boardOf()[&renderer] = &board;
  if (!ttf || ttfBytes == 0) return;
  for (size_t i = 0; i < 3; ++i) {
    faces[i] = std::make_unique<TtfEpdFont>();
    faces[i]->addResidentSource(TtfEpdFont::Regular, ttf, static_cast<uint32_t>(ttfBytes));
    if (b.layoutPermille != 1000) faces[i]->setLayout(b.layoutPermille, 0);
    if (!faces[i]->load(b.facePt[i], /*twoBit=*/true, b.faceCache[i], b.faceGlyphs[i])) {
      std::fprintf(stderr, "system font failed to load at %u pt\n", b.facePt[i]);
      return;
    }
    if (systemTtf && systemTtfBytes) {
      // src/BuiltinFonts.cpp setUiSystemFallback: chain slot 0, regular only, the UI faces' scale. The face is
      // built on the first character the base font lacks.
      faces[i]->addChainResidentSource(0, TtfEpdFont::Regular, systemTtf, static_cast<uint32_t>(systemTtfBytes));
      faces[i]->setChainSlot(0, b.layoutPermille, /*latinFirst=*/false, /*regularOnly=*/true);
      systemFont_ = true;
    }
    const EpdFontFamily family = faces[i]->regularFamily();
    renderer.insertFont(kFaceIds[i][0], family);
    renderer.registerTtfFont(kFaceIds[i][0], faces[i].get());
    renderer.insertFont(kFaceIds[i][1], family);
    renderer.registerTtfFont(kFaceIds[i][1], faces[i].get());
    renderer.setFallbackFont(kFaceIds[i][0], kFaceIds[i][1]);
  }
  const EpdFont& date = b.largeDigits ? kDigits32 : kDigits23;
  const EpdFont& stat = b.largeDigits ? kDigits27 : kDigits19;
  renderer.insertFont(DIGITS_DATE_FONT_ID, EpdFontFamily(&date, &date));
  renderer.insertFont(DIGITS_STAT_FONT_ID, EpdFontFamily(&stat, &stat));
  ok_ = true;
}

SimPanel::~SimPanel() { boardOf().erase(&renderer); }

bool SimPanel::ink(const int x, const int y) const {
  if (x < 0 || y < 0 || x >= width() || y >= height()) return false;
  int px = 0, py = 0;
  rotateCoordinates(renderer.getOrientation(), x, y, &px, &py, renderer.panelWidth, renderer.panelHeight);
  return ((fb[py * renderer.panelWidthBytes + px / 8] >> (7 - px % 8)) & 1) == 0;
}

void SimPanel::portraitBits(const std::vector<uint8_t>& frame, std::vector<uint8_t>& out) const {
  const int w = width(), h = height();
  const int rowBytes = (w + 7) / 8;
  out.assign(static_cast<size_t>(rowBytes) * h, 0);
  for (int y = 0; y < h; ++y) {
    uint8_t* row = out.data() + static_cast<size_t>(y) * rowBytes;
    for (int x = 0; x < w; ++x) {
      int px = 0, py = 0;
      rotateCoordinates(renderer.getOrientation(), x, y, &px, &py, renderer.panelWidth, renderer.panelHeight);
      if (((frame[py * renderer.panelWidthBytes + px / 8] >> (7 - px % 8)) & 1) == 0)
        row[x >> 3] |= static_cast<uint8_t>(0x80u >> (x & 7));
    }
  }
}
