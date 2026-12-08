// Text drawing and measurement: glyph rasterization (normal, rotated and
// SUP/SUB-scaled), bidi visual ordering, kerning/advance metrics, truncation
// and word wrapping.
#include <BidiUtils.h>
#include <bobo/log.h>
#include <cstddef>
#include <cstdint>
#include <SdCardFont.h>
#include <TtfEpdFont.h>
#include <Utf8.h>
#include <builtinFonts/bobo_t2s.h>

#include <algorithm>
#include <string>
#include <vector>

#include "FontCacheManager.h"
#include "GfxRenderer.h"
#include "GfxRendererInternal.h"
#include "GlyphBitmap.h"
#include "TextWrap.h"

using gfxInternal::logMissingFont;
using gfxInternal::resolveVisualText;
using gfxInternal::rotateCoordinates;
using gfxInternal::trackingBetween;

namespace {
/**
 * Resolves the requested style to the best available style in the given SD card font.
 * Falls back gracefully when the font lacks the requested variant.
 */
uint8_t resolveSdCardStyle(const SdCardFont& font, const EpdFontFamily::Style style) {
  return font.resolveStyle(static_cast<uint8_t>(style));
}

uint16_t getSdCardSpaceAdvance(SdCardFont& font, const EpdFontFamily::Style style) {
  const uint8_t resolvedStyle = resolveSdCardStyle(font, style);
  const uint16_t advance = font.getAdvance(' ', resolvedStyle);
  if (advance != 0) return advance;

  // Zero means uncached (full table, style not prewarmed, or failed
  // preparation): read the glyph, as the per-codepoint slow path does.
  const EpdFont* epdFont = font.getEpdFont(resolvedStyle);
  const EpdGlyph* glyph = epdFont ? epdFont->getGlyph(' ') : nullptr;
  return glyph ? glyph->advanceX : 0;
}

// True when cp draws from the per-glyph fallback (GfxRenderer::glyphFallback):
// the primary lacks it and the fallback has it. ASCII never leaves the primary.
bool fromFallback(const EpdFontFamily* fallback, const EpdFontFamily& primary, const uint32_t cp,
                  const EpdFontFamily::Style style) {
  return fallback != nullptr && cp >= 0x80 && !primary.hasCodepoint(cp, style) && fallback->hasCodepoint(cp, style);
}

// A traditional character neither the UI face nor its vector fallback has
// draws as its simplified form (builtinFonts/bobo_t2s.h): a 紅樓夢 title shows
// 红楼梦 instead of nothing. Only fonts with a per-glyph fallback (the UI
// fonts) get here, so book text is never rewritten.
uint32_t uiSimplified(const EpdFontFamily* fallback, const EpdFontFamily& primary, const uint32_t cp,
                      const EpdFontFamily::Style style) {
  if (fallback == nullptr || cp < kBoboT2s[0][0] || cp > kBoboT2s[kBoboT2sCount - 1][0] ||
      primary.hasCodepoint(cp, style) || fallback->hasCodepoint(cp, style))
    return cp;
  const auto* end = kBoboT2s + kBoboT2sCount;
  const auto* it =
      std::lower_bound(kBoboT2s, end, cp, [](const uint16_t(&pair)[2], const uint32_t value) { return pair[0] < value; });
  return it != end && (*it)[0] == cp ? (*it)[1] : cp;
}

bool anyFromFallback(const EpdFontFamily* fallback, const EpdFontFamily& primary, const char* text,
                     const EpdFontFamily::Style style) {
  if (fallback == nullptr || text == nullptr) return false;
  const auto* p = reinterpret_cast<const uint8_t*>(text);
  while (const uint32_t cp = utf8NextCodepoint(&p)) {
    if (fromFallback(fallback, primary, cp, style) || uiSimplified(fallback, primary, cp, style) != cp) return true;
  }
  return false;
}
}  // namespace

enum class TextRotation { None, Rotated90CW };

// Shared 50% downscale for renderCharScaled(). Each destination pixel covers a
// 2x2 source block; rawAt(pos) returns source pixel pos as a 2-bit level (0-3)
// or, for 1-bit glyphs, 0/1. Multi-bit glyphs ink a block holding a dark pixel
// or at least two levels of coverage; 1-bit glyphs ink a block with any set
// pixel.
template <typename RawAt>
static void drawHalfScaleGlyph(const GfxRenderer& renderer, const int srcW, const int srcH, const int baseX,
                               const int baseY, const bool pixelState, const bool oneBit, RawAt rawAt) {
  const int dstW = (srcW + 1) / 2;  // ceil so odd-width glyphs aren't clipped
  const int dstH = (srcH + 1) / 2;
  for (int dstY = 0; dstY < dstH; dstY++) {
    const int srcY = dstY * 2;
    for (int dstX = 0; dstX < dstW; dstX++) {
      const int srcX = dstX * 2;
      uint8_t coverage = 0;
      uint8_t maxRaw = 0;
      for (int sampleY = 0; sampleY < 2 && srcY + sampleY < srcH; sampleY++) {
        for (int sampleX = 0; sampleX < 2 && srcX + sampleX < srcW; sampleX++) {
          const uint8_t raw = rawAt((srcY + sampleY) * srcW + srcX + sampleX);
          coverage += raw;
          if (raw > maxRaw) maxRaw = raw;
        }
      }
      if (oneBit ? maxRaw != 0 : (maxRaw >= 2 || coverage >= 2)) {
        renderer.drawPixel(baseX + dstX, baseY + dstY, pixelState);
      }
    }
  }
}

// Render a glyph at 50% scale. Used for SUP/SUB style bits.
//
// Each destination pixel represents a 2x2 source block. Drawing when that block
// contains ink preserves thin strokes that nearest-neighbor sampling can skip.
//
// The advance width is also halved in drawText() so layout reserves exactly the right
// horizontal space for the scaled glyph.
static void renderCharScaled(const GfxRenderer& renderer, const EpdFontFamily& fontFamily, const uint32_t cp,
                             int cursorX, int cursorY, const bool pixelState, const EpdFontFamily::Style style) {
  const EpdGlyph* glyph = fontFamily.getGlyph(cp, style);
  if (!glyph) return;

  const EpdFontData* fontData = fontFamily.getData(style);
  const uint8_t* bitmap = renderer.getGlyphBitmap(fontData, glyph);
  if (!bitmap) return;

  // Scale the glyph bearing by the same factor so the scaled glyph sits at the correct
  // pixel offset from the (already-shifted) cursor position.
  const int baseX = cursorX + glyph->left / 2;
  const int baseY = cursorY - glyph->top / 2;

  if (fontData->is4Bit) {
    // 4-bit packed format: reduced to the 2-bit levels, then the 2-bit rule below.
    drawHalfScaleGlyph(renderer, glyph->width, glyph->height, baseX, baseY, pixelState, false,
                       [bitmap](int pos) { return glyphBitmap::nibbleTo2Bit(glyphBitmap::nibbleAt(bitmap, pos)); });
  } else if (fontData->is2Bit) {
    // 2-bit packed format: 4 pixels per byte, MSB first, 2 bits per pixel.
    // raw value: 0=white, 1=light-gray, 2=dark-gray, 3=black.
    drawHalfScaleGlyph(renderer, glyph->width, glyph->height, baseX, baseY, pixelState, false, [bitmap](int pos) {
      return static_cast<uint8_t>((bitmap[pos >> 2] >> ((3 - (pos & 3)) * 2)) & 0x3);
    });
  } else {
    // 1-bit packed format: 8 pixels per byte, MSB first.
    drawHalfScaleGlyph(renderer, glyph->width, glyph->height, baseX, baseY, pixelState, true,
                       [bitmap](int pos) { return static_cast<uint8_t>((bitmap[pos >> 3] >> (7 - (pos & 7))) & 1); });
  }
}

// Shared glyph rendering logic for normal and rotated text.
// Coordinate mapping and cursor advance direction are selected at compile time via the template parameter.
template <TextRotation rotation = TextRotation::None>
static void renderCharImpl(const GfxRenderer& renderer, GfxRenderer::RenderMode renderMode,
                           const EpdFontFamily& fontFamily, const uint32_t cp, int cursorX, int cursorY,
                           const bool pixelState, const EpdFontFamily::Style style) {
  // A gray page draws its text again for each gray plane and strip (12 more
  // passes on the 3.97"): a missing glyph is reported by the black-and-white pass only.
  const bool bwPass = renderMode == GfxRenderer::BW;
  if (renderer.grayPlanesAreAbsolute()) renderMode = GfxRenderer::BW;
  const EpdGlyph* glyph = fontFamily.getGlyph(cp, style);
  if (!glyph) {
    if (bwPass) LOG_ERR("GFX", "No glyph for codepoint %d", cp);
    return;
  }

  const EpdFontData* fontData = fontFamily.getData(style);
  const uint8_t bpp = fontData->is4Bit ? 4 : fontData->is2Bit ? 2 : 1;
  const uint8_t width = glyph->width;
  const uint8_t height = glyph->height;
  const int left = glyph->left;
  const int top = glyph->top;

  // Tiled-grayscale band culling: if this glyph's physical y-extent is entirely
  // outside the active strip, skip it before the expensive bitmap decode. This
  // is what makes per-band re-rendering cheap. No-op outside strip mode.
  if constexpr (rotation == TextRotation::Rotated90CW) {
    const int ob = cursorX + fontData->ascender - top;
    const int ib = cursorY - left;
    if (!renderer.glyphIntersectsStrip(ob, ib - (width - 1), ob + height - 1, ib)) {
      return;
    }
  } else {
    const int gx0 = cursorX + left;
    const int gy0 = cursorY - top;
    if (!renderer.glyphIntersectsStrip(gx0, gy0, gx0 + width - 1, gy0 + height - 1)) {
      return;
    }
  }

  const uint8_t* bitmap = renderer.getGlyphBitmap(fontData, glyph);
  if (bitmap == nullptr) return;

  // Logical placement of glyph pixel (0, 0) and the logical step for one move
  // along each glyph axis. Rotated text runs glyph x up the screen and glyph
  // y to the right.
  glyphBitmap::Frame frame;
  if constexpr (rotation == TextRotation::Rotated90CW) {
    frame = {cursorX + fontData->ascender - top, cursorY - left, 0, -1, 1, 0};
  } else {
    frame = {cursorX + left, cursorY - top, 1, 0, 0, 1};
  }
  renderer.drawGlyphBitmap(bitmap, width, height, frame, bpp, renderMode, pixelState);
}

// Draw an unscaled glyph placed by a logical frame. Equivalent to calling
// drawPixel() for each ink pixel, but the clip test, orientation rotation,
// strip-band check and address math are resolved once per glyph rather than
// once per pixel.
void GfxRenderer::drawGlyphBitmap(const uint8_t* bitmap, const int width, const int height,
                                  const glyphBitmap::Frame& frame, const uint8_t bpp, const RenderMode mode,
                                  const bool state) const {
  // Apply the logical clip rectangle before rotating, in glyph-local pixels.
  glyphBitmap::Clip clip{0, 0, width, height};
  glyphBitmap::clipToRect(frame, clipLeft_, clipTop_, clipRight_, clipBottom_, clip);

  // Writes go to the framebuffer, or to the strip scratch in tiled grayscale
  // mode; getWriteOriginY()/getWriteRows() bound the rows that exist there.
  glyphBitmap::Target target{getWriteTarget(), panelWidth, panelWidthBytes, getWriteOriginY(), getWriteRows(), {}};
  // Rotate the glyph origin once, then derive the two physical axes by
  // rotating its neighbours along each logical axis. Together these encode
  // the text rotation and the panel orientation as one orthogonal transform.
  glyphBitmap::Frame& physical = target.frame;
  rotateCoordinates(orientation, frame.x, frame.y, &physical.x, &physical.y, panelWidth, panelHeight);
  int nextX, nextY;
  rotateCoordinates(orientation, frame.x + frame.dxX, frame.y + frame.dxY, &nextX, &nextY, panelWidth, panelHeight);
  physical.dxX = nextX - physical.x;
  physical.dxY = nextY - physical.y;
  rotateCoordinates(orientation, frame.x + frame.dyX, frame.y + frame.dyY, &nextX, &nextY, panelWidth, panelHeight);
  physical.dyX = nextX - physical.x;
  physical.dyY = nextY - physical.y;

  if (inkTarget_) {
    glyphBitmap::Target ink = target;
    ink.buffer = inkTarget_;
    ink.stride = panelWidth / 2;
    ink.originY = 0;
    ink.rows = panelHeight;
    if (state) {
      glyphBitmap::drawInk4(bitmap, width, height, bpp, ink, clip);
      return;
    }
    // Only ink is meaningful on the canvas; white-on-black text keeps its framebuffer rendering. The reader's page
    // pass leaves it to the black-and-white render that follows it; system-wide AA (beginUiInk) draws it into the
    // frame below and clears the canvas under it, as a white glyph erases black text on the 1-bit frame.
    if (!uiInk_) return;
    glyphBitmap::clearInk4(bitmap, width, height, bpp, ink, clip);
  }

  const glyphBitmap::Plane plane = mode == BW ? ((uiMonoFrame_ && !uiTextHeavy_) ? glyphBitmap::Plane::BWText
                                                                                 : glyphBitmap::Plane::BW)
                                   : mode == GRAYSCALE_MSB ? glyphBitmap::Plane::GrayMSB
                                                           : glyphBitmap::Plane::GrayLSB;
  if (bpp == 4) {
    glyphBitmap::draw4(bitmap, width, height, plane, state, target, clip, bwMinInk_);
  } else {
    glyphBitmap::draw(bitmap, width, height, bpp == 2, plane, state, target, clip);
  }
}

int GfxRenderer::getTextWidth(const int fontId, const char* text, const EpdFontFamily::Style style,
                              const BidiUtils::BidiBaseDir baseDir) const {
  if (text == nullptr || *text == '\0') {
    return 0;
  }

  // Measure with the same font drawText would render with (see resolveTextFontId)
  // so wrapping, truncation and centering of CJK strings stay consistent.
  const int resolvedFontId = resolveTextFontId(fontId, text, style);
  const auto fontIt = fontMap.find(resolvedFontId);
  if (fontIt == fontMap.end()) {
    logMissingFont(resolvedFontId);
    return 0;
  }

  std::string visual;
  const char* renderedText = resolveVisualText(text, visual, baseDir);

  // Redirected to the SD fallback: batch-load the string's glyphs so the
  // per-codepoint measurement loop below doesn't fault them in one SD read
  // at a time (#2725).
  if (resolvedFontId != fontId) {
    ensureSdGlyphsResident(resolvedFontId, renderedText, style, true);
  }
  // A string mixing in per-glyph fallback glyphs measures the way drawText
  // places them: summed advances across both faces.
  if (anyFromFallback(glyphFallback(fontId), fontIt->second, renderedText, style)) {
    return getTextAdvanceX(fontId, text, style, 0, baseDir, TextMeasureMode::Rendered);
  }

  int w = 0, h = 0;
  fontIt->second.getTextDimensions(renderedText, &w, &h, style);
  return w;
}

void GfxRenderer::drawCenteredText(const int fontId, const int y, const char* text, const bool black,
                                   const EpdFontFamily::Style style, const BidiUtils::BidiBaseDir baseDir) const {
  const int x = (getScreenWidth() - getTextWidth(fontId, text, style, baseDir)) / 2;
  drawText(fontId, x, y, text, black, style, baseDir);
}

void GfxRenderer::drawText(const int fontId, const int x, const int y, const char* text, const bool black,
                           const EpdFontFamily::Style style, const BidiUtils::BidiBaseDir baseDir,
                           const int8_t tracking) const {
  // cannot draw a NULL / empty string
  if (text == nullptr || *text == '\0') {
    return;
  }

  // Route CJK-bearing strings to the fallback font when the requested font
  // lacks the glyphs (e.g. Chinese book titles drawn with a Latin UI font).
  const int resolvedFontId = resolveTextFontId(fontId, text, style);

  std::string visual;
  const char* renderedText = resolveVisualText(text, visual, baseDir);

  if (fontCacheManager_ && fontCacheManager_->isScanning()) {
    fontCacheManager_->recordText(renderedText, resolvedFontId, style);
    return;
  }

  // Redirected to the SD fallback: batch-load the string's glyphs so the draw
  // loop below doesn't fault them in one SD read at a time (#2725).
  if (resolvedFontId != fontId) {
    ensureSdGlyphsResident(resolvedFontId, renderedText, style, false);
  }

  const auto fontIt = fontMap.find(resolvedFontId);
  if (fontIt == fontMap.end()) {
    logMissingFont(resolvedFontId);
    return;
  }
  const auto& font = fontIt->second;

  // Baseline from the resolved font; when the string was redirected to the
  // fallback, the caller positioned this line with the REQUESTED font's
  // metrics (row bands, icon centering), so center the fallback's line box
  // inside the requested font's line box instead of letting a taller/shorter
  // fallback hang below or float above the row's visual center.
  int yPos = y + font.getData(EpdFontFamily::REGULAR)->ascender;
  if (resolvedFontId != fontId) {
    yPos += (getLineHeight(fontId) - getLineHeight(resolvedFontId)) / 2;
  }
  int lastBaseX = x;
  int lastBaseLeft = 0;
  int lastBaseWidth = 0;
  int lastBaseTop = 0;
  int32_t prevAdvanceFP = 0;  // 12.4 fixed-point: prev glyph's advance + next kern for snap
  const bool isSupSub = (style & (EpdFontFamily::SUP | EpdFontFamily::SUB)) != 0;
  // Codepoints the font lacks draw from its vector fallback on the same baseline.
  const EpdFontFamily* glyphFb = resolvedFontId == fontId ? glyphFallback(fontId) : nullptr;
  bool prevFromFallback = false;

  const char* textCursor = renderedText;
  uint32_t cp;
  uint32_t prevCp = 0;
  while ((cp = utf8NextCodepoint(reinterpret_cast<const uint8_t**>(&textCursor)))) {
    // Variation selectors, joiners and the like: nothing to draw, no advance, no lookup.
    if (utf8IsZeroWidthFormat(cp)) continue;
    // RTL vowel marks (Hebrew niqqud, Arabic harakat) ride the combining-mark
    // path: zero-advance overlays on the preceding base glyph (applyBidiVisual
    // emits base-then-marks per UAX#9 L3). anchorFor pins position-sensitive
    // niqqud (dagesh, shin/sin dots, holam) to their spot on the base; other
    // marks stay centered, raised above the base or (kasra) at their
    // font-native position. Fonts without their glyphs — the built-ins — miss
    // the getGlyph lookup and skip them, as before.
    if (utf8IsCombiningMark(cp) || BidiUtils::isTransparentMark(cp)) {
      // upstream 3c42dfde (#4472): getGlyph falls back to U+FFFD, which would be stamped over the base.
      if (!font.hasCodepoint(cp, style)) continue;
      const EpdGlyph* combiningGlyph = font.getGlyph(cp, style);
      if (!combiningGlyph) continue;
      const auto anchor = combiningMark::anchorFor(cp);
      const int raiseBy =
          combiningMark::raiseAboveBase(anchor, combiningGlyph->top, combiningGlyph->height, lastBaseTop);
      const int combiningX = combiningMark::anchorOver(anchor, lastBaseX, lastBaseLeft, lastBaseWidth,
                                                       combiningGlyph->left, combiningGlyph->width);
      renderCharImpl<TextRotation::None>(*this, renderMode, font, cp, combiningX, yPos - raiseBy, black, style);
      continue;
    }

    cp = uiSimplified(glyphFb, font, cp, style);
    const bool useFb = fromFallback(glyphFb, font, cp, style);
    const EpdFontFamily& face = useFb ? *glyphFb : font;
    if (!useFb) cp = font.applyLigatures(cp, textCursor, style);

    // Differential rounding: snap (previous advance + current kern) as one unit so
    // identical character pairs always produce the same pixel step regardless of
    // where they fall on the line. Pairs that straddle two faces have no kern.
    if (prevCp != 0) {
      const auto kernFP = (useFb || prevFromFallback) ? 0 : font.getKerning(prevCp, cp, style);  // 4.4 fixed-point
      lastBaseX += fp4::toPixel(prevAdvanceFP + kernFP) + trackingBetween(prevCp, cp, tracking);
    }

    const EpdGlyph* glyph = face.getGlyph(cp, style);

    lastBaseLeft = glyph ? glyph->left : 0;
    lastBaseWidth = glyph ? glyph->width : 0;
    lastBaseTop = glyph ? glyph->top : 0;
    prevAdvanceFP = glyph ? glyph->advanceX : 0;  // 12.4 fixed-point

    if (isSupSub) {
      // Halve the advance so the cursor advances by the same amount the scaled glyph
      // actually occupies, keeping spacing correct without needing a separate smaller font.
      prevAdvanceFP = (prevAdvanceFP + 1) / 2;
      // yPos already carries the vertical offset applied by TextBlock::render().
      renderCharScaled(*this, face, cp, lastBaseX, yPos, black, style);
    } else {
      renderCharImpl<TextRotation::None>(*this, renderMode, face, cp, lastBaseX, yPos, black, style);
    }
    prevCp = cp;
    prevFromFallback = useFb;
  }
}

namespace gfxInternal {
const char* resolveVisualText(const char* text, std::string& visualBuffer, const BidiUtils::BidiBaseDir baseDir) {
  if (!text || *text == '\0') return text;

  if (baseDir != BidiUtils::BidiBaseDir::RTL) {
    // Byte-level scan: skip BiDi when no RTL script lead bytes are present.
    // Hebrew UTF-8 lead bytes: 0xD6-0xD7; Arabic/Syriac: 0xD8-0xDB.
    // This covers all RTL content without false negatives and avoids triggering
    // the full UAX#9 algorithm for Latin-extended, em-dashes, accented text, etc.
    bool hasRtlBytes = false;
    for (const unsigned char* q = reinterpret_cast<const unsigned char*>(text); *q; ++q) {
      if (*q >= 0xD6 && *q <= 0xDB) {
        hasRtlBytes = true;
        break;
      }
    }
    if (!hasRtlBytes) return text;
  }

  if (BidiUtils::applyBidiVisual(text, visualBuffer, static_cast<int>(baseDir)) && !visualBuffer.empty()) {
    return visualBuffer.c_str();
  }
  return text;
}
}  // namespace gfxInternal

std::string GfxRenderer::truncatedText(const int fontId, const char* text, const int maxWidth,
                                       const EpdFontFamily::Style style) const {
  if (!text || maxWidth <= 0) return "";

  std::string item = text;
  // U+2026 HORIZONTAL ELLIPSIS (UTF-8: 0xE2 0x80 0xA6)
  const char* ellipsis = "\xe2\x80\xa6";
  int textWidth = getTextWidth(fontId, item.c_str(), style);
  if (textWidth <= maxWidth) {
    // Text fits, return as is
    return item;
  }

  size_t charCount = 0;
  for (const unsigned char c : item) {
    if ((c & 0xC0) != 0x80) ++charCount;
  }

  std::string candidate;
  candidate.reserve(item.size() + 3);
  const auto setCandidate = [&](const size_t characterCount) {
    size_t end = 0;
    for (size_t count = 0; end < item.size() && count < characterCount; ++count) {
      ++end;
      while (end < item.size() && (static_cast<unsigned char>(item[end]) & 0xC0) == 0x80) ++end;
    }
    candidate.assign(item.data(), end);
    candidate += ellipsis;
  };

  // Binary search avoids repeatedly measuring nearly the entire long title.
  size_t low = 0;
  size_t high = charCount;
  while (low < high) {
    const size_t mid = low + (high - low + 1) / 2;
    setCandidate(mid);
    if (getTextWidth(fontId, candidate.c_str(), style) < maxWidth) {
      low = mid;
    } else {
      high = mid - 1;
    }
  }

  setCandidate(low);
  return candidate;
}

std::vector<std::string> GfxRenderer::wrappedText(const int fontId, const char* text, const int maxWidth,
                                                  const int maxLines, const EpdFontFamily::Style style) const {
  if (!text) return {};
  // Greedy, CJK-aware (TextWrap.h): a break may fall between two CJK characters and
  // before/after a Latin word, which is split only when wider than the line; the same
  // rules as FreeInkUI's layoutText, which measures the list rows this draws. The last
  // available line takes the rest of the text, fitted by truncatedText with an ellipsis.
  return textwrap::wrap(
      text, maxWidth, maxLines,
      [&](const std::string& line) { return getTextWidth(fontId, line.c_str(), style); },
      [&](const std::string& rest) { return truncatedText(fontId, rest.c_str(), maxWidth, style); });
}

int GfxRenderer::getSpaceWidth(const int fontId, const EpdFontFamily::Style style) const {
  // Advance table fast-path for SD card fonts during layout
  auto sdIt = sdCardFonts_.find(fontId);
  if (sdIt != sdCardFonts_.end() && sdIt->second->hasAdvanceTable()) {
    return fp4::toPixel(getSdCardSpaceAdvance(*sdIt->second, style));
  }

  const auto fontIt = fontMap.find(fontId);
  if (fontIt == fontMap.end()) {
    logMissingFont(fontId);
    return 0;
  }

  const EpdGlyph* spaceGlyph = fontIt->second.getGlyph(' ', style);
  return spaceGlyph ? fp4::toPixel(spaceGlyph->advanceX) : 0;  // snap 12.4 fixed-point to nearest pixel
}

int GfxRenderer::getSpaceAdvance(const int fontId, const uint32_t leftCp, const uint32_t rightCp,
                                 const EpdFontFamily::Style style) const {
  // Advance table fast-path for SD card fonts during layout.
  // Kern data is not loaded during layout (consistent with previous metadataOnly behavior),
  // so we return just the space advance without kerning.
  auto sdIt = sdCardFonts_.find(fontId);
  if (sdIt != sdCardFonts_.end() && sdIt->second->hasAdvanceTable()) {
    return fp4::toPixel(getSdCardSpaceAdvance(*sdIt->second, style));
  }

  const auto fontIt = fontMap.find(fontId);
  if (fontIt == fontMap.end()) return 0;
  const auto& font = fontIt->second;
  const EpdGlyph* spaceGlyph = font.getGlyph(' ', style);
  const int32_t spaceAdvanceFP = spaceGlyph ? static_cast<int32_t>(spaceGlyph->advanceX) : 0;
  // Combine space advance + flanking kern into one fixed-point sum before snapping.
  // Snapping the combined value avoids the +/-1 px error from snapping each component separately.
  const int32_t kernFP = static_cast<int32_t>(font.getKerning(leftCp, ' ', style)) +
                         static_cast<int32_t>(font.getKerning(' ', rightCp, style));
  return fp4::toPixel(spaceAdvanceFP + kernFP);
}

int GfxRenderer::getKerning(const int fontId, const uint32_t leftCp, const uint32_t rightCp,
                            const EpdFontFamily::Style style, const int8_t tracking) const {
  const auto fontIt = fontMap.find(fontId);
  if (fontIt == fontMap.end()) return 0;
  const int kernFP = fontIt->second.getKerning(leftCp, rightCp, style);      // 4.4 fixed-point
  return fp4::toPixel(kernFP) + trackingBetween(leftCp, rightCp, tracking);  // snap 4.4 fixed-point to nearest pixel
}

int GfxRenderer::getTextAdvanceX(const int fontId, const char* text, EpdFontFamily::Style style, const int8_t tracking,
                                 const BidiUtils::BidiBaseDir baseDir, const TextMeasureMode mode) const {
  // Match the font drawText would use for CJK-bearing strings (see resolveTextFontId).
  const int resolvedFontId = resolveTextFontId(fontId, text, style);
  // Measure the exact codepoint stream drawText renders: bidi-reordered and
  // Arabic-shaped (contextual presentation forms, Lam-Alef collapse).
  // Measuring the raw logical text counts the Alef a ligature absorbs and
  // uses base-letter advances instead of presentation-form advances, so RTL
  // lines come out wider than they draw — uneven word gaps and a ragged
  // right margin.
  std::string visual;
  text = resolveVisualText(text, visual, baseDir);

  // Advance table fast-path for SD card fonts during layout.
  // No kerning/ligature lookup — consistent with previous metadataOnly behavior
  // where kern/lig data was not loaded.
  auto sdIt = sdCardFonts_.find(resolvedFontId);
  if (mode == TextMeasureMode::Layout && sdIt != sdCardFonts_.end() && sdIt->second->hasAdvanceTable()) {
    int32_t widthFP = 0;
    int trackingPx = 0;
    uint32_t prevCp = 0;
    const bool isSupSub = (style & (EpdFontFamily::SUP | EpdFontFamily::SUB)) != 0;
    const uint8_t styleIdx = resolveSdCardStyle(*sdIt->second, style);
    const auto fontIt = fontMap.find(resolvedFontId);
    if (fontIt == fontMap.end()) {
      logMissingFont(resolvedFontId);
      return 0;
    }
    const auto& font = fontIt->second;
    while (uint32_t cp = utf8NextCodepoint(reinterpret_cast<const uint8_t**>(&text))) {
      // RTL vowel marks (niqqud/harakat) are zero-advance overlays in drawText — no width;
      // invisible format characters are skipped there altogether.
      if (BidiUtils::isTransparentMark(cp) || utf8IsZeroWidthFormat(cp)) {
        continue;
      }
      int32_t advFP = sdIt->second->getAdvance(cp, styleIdx);
      if (!utf8IsCombiningMark(cp)) {
        if (advFP == 0) {
          const EpdGlyph* glyph = font.getGlyph(cp, style);
          advFP = glyph ? glyph->advanceX : 0;
        }
        trackingPx += trackingBetween(prevCp, cp, tracking);
        prevCp = cp;
      }
      widthFP += isSupSub ? (advFP + 1) / 2 : advFP;
    }
    return fp4::toPixel(widthFP) + trackingPx;
  }

  const auto fontIt = fontMap.find(resolvedFontId);
  if (fontIt == fontMap.end()) {
    logMissingFont(resolvedFontId);
    return 0;
  }

  uint32_t cp;
  uint32_t prevCp = 0;
  int widthPx = 0;
  int32_t prevAdvanceFP = 0;  // 12.4 fixed-point: prev glyph's advance + next kern for snap
  const auto& font = fontIt->second;
  const bool isSupSub = (style & (EpdFontFamily::SUP | EpdFontFamily::SUB)) != 0;
  // Same per-glyph fallback as drawText.
  const EpdFontFamily* glyphFb = resolvedFontId == fontId ? glyphFallback(fontId) : nullptr;
  bool prevFromFallback = false;
#if CROSSPOINT_VECTOR_FONTS
  // Layout of a vector font: advances without bitmaps (TtfEpdFont::layoutAdvance), so measuring a chapter does not
  // fill the glyph cache with glyphs that are not on screen.
  TtfEpdFont* layoutTtf = nullptr;
  const EpdFont* layoutFace = nullptr;
  if (mode == TextMeasureMode::Layout) {
    const auto ttfIt = ttfFonts_.find(resolvedFontId);
    if (ttfIt != ttfFonts_.end() && ttfIt->second) {
      layoutTtf = ttfIt->second;
      layoutFace = font.faceFor(style);
    }
  }
#endif
  while ((cp = utf8NextCodepoint(reinterpret_cast<const uint8_t**>(&text)))) {
    // RTL vowel marks (niqqud/harakat) and combining marks are zero-advance
    // overlays in drawText — no width; invisible format characters are not drawn at all.
    if (BidiUtils::isTransparentMark(cp) || utf8IsCombiningMark(cp) || utf8IsZeroWidthFormat(cp)) {
      continue;
    }
    cp = uiSimplified(glyphFb, font, cp, style);
    const bool useFb = fromFallback(glyphFb, font, cp, style);
    if (!useFb) cp = font.applyLigatures(cp, text, style);

    // Differential rounding: snap (previous advance + current kern) together,
    // matching drawText so measurement and rendering agree exactly.
    if (prevCp != 0) {
      const auto kernFP = (useFb || prevFromFallback) ? 0 : font.getKerning(prevCp, cp, style);  // 4.4 fixed-point
      widthPx += fp4::toPixel(prevAdvanceFP + kernFP) + trackingBetween(prevCp, cp, tracking);
    }

    uint16_t layoutAdvanceFP = 0;
#if CROSSPOINT_VECTOR_FONTS
    if (!useFb && layoutTtf && layoutTtf->layoutAdvance(layoutFace, cp, layoutAdvanceFP)) {
      prevAdvanceFP = layoutAdvanceFP;
    } else
#endif
    {
      const EpdGlyph* glyph = (useFb ? *glyphFb : font).getGlyph(cp, style);
      prevAdvanceFP = glyph ? glyph->advanceX : 0;
    }
    (void)layoutAdvanceFP;
    if (isSupSub) {
      prevAdvanceFP = (prevAdvanceFP + 1) / 2;
    }
    prevCp = cp;
    prevFromFallback = useFb;
  }
  widthPx += fp4::toPixel(prevAdvanceFP);  // final glyph's advance
  return widthPx;
}

int GfxRenderer::getFontAscenderSize(const int fontId) const {
  const auto fontIt = fontMap.find(fontId);
  if (fontIt == fontMap.end()) {
    logMissingFont(fontId);
    return 0;
  }

  return fontIt->second.getData(EpdFontFamily::REGULAR)->ascender;
}

int GfxRenderer::getLineHeight(const int fontId) const {
  const auto fontIt = fontMap.find(fontId);
  if (fontIt == fontMap.end()) {
    logMissingFont(fontId);
    return 0;
  }

  return fontIt->second.getData(EpdFontFamily::REGULAR)->advanceY;
}

int GfxRenderer::getLineHeight(const int fontId, const float compression) const {
  return static_cast<int>(getLineHeight(fontId) * compression + 0.5f);
}

int GfxRenderer::getTextHeight(const int fontId) const {
  const auto fontIt = fontMap.find(fontId);
  if (fontIt == fontMap.end()) {
    logMissingFont(fontId);
    return 0;
  }
  return fontIt->second.getData(EpdFontFamily::REGULAR)->ascender;
}

void GfxRenderer::drawTextRotated90CW(const int fontId, const int x, const int y, const char* text, const bool black,
                                      const EpdFontFamily::Style style) const {
  // Cannot draw a NULL / empty string
  if (text == nullptr || *text == '\0') {
    return;
  }

  // Route CJK-bearing strings to the fallback font (see resolveTextFontId).
  const int resolvedFontId = resolveTextFontId(fontId, text, style);
  // Redirected to the SD fallback: batch-load the string's glyphs so the draw
  // loop below doesn't fault them in one SD read at a time (#2725).
  if (resolvedFontId != fontId) {
    ensureSdGlyphsResident(resolvedFontId, text, style, false);
  }
  const auto fontIt = fontMap.find(resolvedFontId);
  if (fontIt == fontMap.end()) {
    logMissingFont(resolvedFontId);
    return;
  }

  const auto& font = fontIt->second;

  int lastBaseY = y;
  int lastBaseLeft = 0;
  int lastBaseWidth = 0;
  int lastBaseTop = 0;
  int32_t prevAdvanceFP = 0;  // 12.4 fixed-point: prev glyph's advance + next kern for snap
  const EpdFontFamily* glyphFb = resolvedFontId == fontId ? glyphFallback(fontId) : nullptr;
  bool prevFromFallback = false;

  uint32_t cp;
  uint32_t prevCp = 0;
  while ((cp = utf8NextCodepoint(reinterpret_cast<const uint8_t**>(&text)))) {
    // Variation selectors, joiners and the like: nothing to draw, no advance, no lookup.
    if (utf8IsZeroWidthFormat(cp)) continue;
    // RTL vowel marks (Hebrew niqqud, Arabic harakat) ride the combining-mark
    // path: zero-advance overlays on the preceding base glyph (applyBidiVisual
    // emits base-then-marks per UAX#9 L3). anchorFor pins position-sensitive
    // niqqud (dagesh, shin/sin dots, holam) to their spot on the base; other
    // marks stay centered, raised above the base or (kasra) at their
    // font-native position. Fonts without their glyphs — the built-ins — miss
    // the getGlyph lookup and skip them, as before.
    if (utf8IsCombiningMark(cp) || BidiUtils::isTransparentMark(cp)) {
      // upstream 3c42dfde (#4472): getGlyph falls back to U+FFFD, which would be stamped over the base.
      if (!font.hasCodepoint(cp, style)) continue;
      const EpdGlyph* combiningGlyph = font.getGlyph(cp, style);
      if (!combiningGlyph) continue;
      const auto anchor = combiningMark::anchorFor(cp);
      const int raiseBy =
          combiningMark::raiseAboveBase(anchor, combiningGlyph->top, combiningGlyph->height, lastBaseTop);
      const int combiningX = x - raiseBy;
      const int combiningY = combiningMark::anchorOverRotated90CW(anchor, lastBaseY, lastBaseLeft, lastBaseWidth,
                                                                  combiningGlyph->left, combiningGlyph->width);
      renderCharImpl<TextRotation::Rotated90CW>(*this, renderMode, font, cp, combiningX, combiningY, black, style);
      continue;
    }

    cp = uiSimplified(glyphFb, font, cp, style);
    const bool useFb = fromFallback(glyphFb, font, cp, style);
    const EpdFontFamily& face = useFb ? *glyphFb : font;
    if (!useFb) cp = font.applyLigatures(cp, text, style);

    // Differential rounding: snap (previous advance + current kern) as one unit,
    // subtracting for the rotated coordinate direction.
    if (prevCp != 0) {
      const auto kernFP = (useFb || prevFromFallback) ? 0 : font.getKerning(prevCp, cp, style);  // 4.4 fixed-point
      lastBaseY -= fp4::toPixel(prevAdvanceFP + kernFP);  // snap 12.4 fixed-point to nearest pixel
    }

    const EpdGlyph* glyph = face.getGlyph(cp, style);

    lastBaseLeft = glyph ? glyph->left : 0;
    lastBaseWidth = glyph ? glyph->width : 0;
    lastBaseTop = glyph ? glyph->top : 0;
    prevAdvanceFP = glyph ? glyph->advanceX : 0;  // 12.4 fixed-point

    renderCharImpl<TextRotation::Rotated90CW>(*this, renderMode, face, cp, x, lastBaseY, black, style);
    prevCp = cp;
    prevFromFallback = useFb;
  }
}
