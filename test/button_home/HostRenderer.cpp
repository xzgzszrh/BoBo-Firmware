// See HostRenderer.h. The renderer's primitives and its truncation / wrapping are
// production code (copied or extracted by run_tests.py); only the glyph path is
// host code: the same placement and BW-text threshold as GfxRendererText.cpp.
#define private public
#include "GfxRenderer.h"
#undef private
#include <EpdFont.h>
#include <EpdFontFamily.h>
#include <Utf8.h>
#include <uzlib.h>

#include <cstdio>
#include <cstring>
#include <map>
#include <utility>

#include "GfxRendererPrimitives.cpp"
#include "HostRenderer.h"
#include "ScreenSize.inc"
#include "fontIds.h"

#if FREEINK_DEVICE_METALIO_EINK4PLUS
#include <builtinFonts/bobo_digits_24.h>
#include <builtinFonts/bobo_digits_29.h>
#include <builtinFonts/bobo_ui_10.h>
#include <builtinFonts/bobo_ui_12.h>
#include <builtinFonts/bobo_ui_15.h>
#define HOST_SMALL bobo_ui_10
#define HOST_BODY bobo_ui_12
#define HOST_TITLE bobo_ui_15
#define HOST_STAT bobo_digits_24
#define HOST_DATE bobo_digits_29
#else
#include <builtinFonts/bobo_digits_19.h>
#include <builtinFonts/bobo_digits_23.h>
#include <builtinFonts/bobo_ui_10.h>
#include <builtinFonts/bobo_ui_12.h>
#include <builtinFonts/bobo_ui_8.h>
#define HOST_SMALL bobo_ui_8
#define HOST_BODY bobo_ui_10
#define HOST_TITLE bobo_ui_12
#define HOST_STAT bobo_digits_19
#define HOST_DATE bobo_digits_23
#endif

// Font groups are raw DEFLATE: uzlib's stream checksums are never used.
extern "C" uint32_t uzlib_adler32(const void*, unsigned int, uint32_t) { return 0; }
extern "C" uint32_t uzlib_crc32(const void*, unsigned int, uint32_t) { return 0; }

void GfxRenderer::freeBwBufferChunks() {}
void GfxRenderer::clearScreen(const uint8_t color) const { memset(frameBuffer, color, frameBufferSize); }
void GfxRenderer::displayBuffer(HalDisplay::RefreshMode) const {}
bool GfxRenderer::drawBitmap(const Bitmap&, int, int, int, int, float, float, bool) const { return false; }

void GfxRenderer::getOrientedViewableTRBL(int* outTop, int* outRight, int* outBottom, int* outLeft) const {
  // The Plus glass overlaps the panel 6/8/10/8 px (docs/eink4-plus-ui.md).
#if FREEINK_DEVICE_METALIO_EINK4PLUS
  *outTop = 6, *outRight = 8, *outBottom = 10, *outLeft = 8;
#elif defined(FREEINK_DEVICE_JIANSHU_Y1) && FREEINK_DEVICE_JIANSHU_Y1
  *outTop = 9, *outRight = 3, *outBottom = 5, *outLeft = 3;
#else
  *outTop = *outRight = *outBottom = *outLeft = 0;
#endif
}

namespace {
const EpdFont kSmall(&HOST_SMALL), kBody(&HOST_BODY), kTitle(&HOST_TITLE), kStat(&HOST_STAT), kDate(&HOST_DATE);

// Inflated font groups, byte-aligned rows as the generator stores them.
std::map<std::pair<const EpdFontData*, uint16_t>, std::vector<uint8_t>> groups;

uint16_t groupOf(const EpdFontData* f, const uint32_t index) {
  if (f->glyphToGroup) return f->glyphToGroup[index];
  for (uint16_t i = 0; i < f->groupCount; ++i)
    if (index >= f->groups[i].firstGlyphIndex && index < f->groups[i].firstGlyphIndex + f->groups[i].glyphCount)
      return i;
  return f->groupCount;
}

const std::vector<uint8_t>& inflated(const EpdFontData* f, const uint16_t group) {
  auto& out = groups[{f, group}];
  if (!out.empty()) return out;
  const EpdFontGroup& g = f->groups[group];
  out.assign(g.uncompressedSize, 0);
  uzlib_uncomp d{};
  uzlib_uncompress_init(&d, nullptr, 0);
  d.source = &f->bitmap[g.compressedOffset];
  d.source_limit = d.source + g.compressedSize;
  d.dest_start = d.dest = out.data();
  d.dest_limit = out.data() + out.size();
  if (uzlib_uncompress(&d) < 0 || d.dest != d.dest_limit) {
    std::fprintf(stderr, "font group %u failed to inflate\n", group);
    std::abort();
  }
  return out;
}

// 2-bit level (0 white .. 3 black) of glyph pixel (x, y).
struct GlyphPixels {
  const EpdFontData* font;
  const EpdGlyph* glyph;
  const uint8_t* aligned = nullptr;  // compressed fonts: byte-aligned rows
  int level(const int x, const int y) const {
    if (aligned) {
      const int stride = (glyph->width + 3) / 4;
      return (aligned[y * stride + x / 4] >> (6 - 2 * (x % 4))) & 3;
    }
    const uint32_t p = static_cast<uint32_t>(y) * glyph->width + x;
    const uint8_t* bits = &font->bitmap[glyph->dataOffset];
    if (font->is2Bit) return (bits[p / 4] >> (6 - 2 * (p % 4))) & 3;
    return (bits[p / 8] >> (7 - p % 8)) & 1 ? 3 : 0;
  }
};

GlyphPixels pixelsOf(const EpdFontData* f, const EpdGlyph* glyph) {
  GlyphPixels px{f, glyph};
  if (!f->groups) return px;
  const uint32_t index = static_cast<uint32_t>(glyph - f->glyph);
  const uint16_t group = groupOf(f, index);
  const auto& data = inflated(f, group);
  uint32_t offset = 0;
  auto add = [&](const EpdGlyph& g) {
    if (g.width && g.height) offset += ((g.width + 3) / 4) * g.height;
  };
  if (f->glyphToGroup) {
    for (uint32_t i = 0; i < index; ++i)
      if (f->glyphToGroup[i] == group) add(f->glyph[i]);
  } else {
    for (uint32_t i = f->groups[group].firstGlyphIndex; i < index; ++i) add(f->glyph[i]);
  }
  px.aligned = data.data() + offset;
  return px;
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

int GfxRenderer::getTextWidth(const int fontId, const char* text, const EpdFontFamily::Style style,
                              BidiUtils::BidiBaseDir) const {
  const auto* f = familyOf(*this, fontId);
  if (!f || !text || !*text) return 0;
  int w = 0, h = 0;
  f->getTextDimensions(text, &w, &h, style);
  return w;
}

int GfxRenderer::getTextAdvanceX(const int fontId, const char* text, const EpdFontFamily::Style style,
                                 const int8_t tracking, BidiUtils::BidiBaseDir, TextMeasureMode) const {
  const auto* f = familyOf(*this, fontId);
  if (!f || !text) return 0;
  uint32_t cp, prevCp = 0;
  int width = 0;
  int32_t prevAdvance = 0;
  while ((cp = utf8NextCodepoint(reinterpret_cast<const uint8_t**>(&text)))) {
    if (utf8IsCombiningMark(cp)) continue;
    cp = f->applyLigatures(cp, text, style);
    if (prevCp)
      width += fp4::toPixel(prevAdvance + f->getKerning(prevCp, cp, style)) +
               gfxInternal::trackingBetween(prevCp, cp, tracking);
    const EpdGlyph* glyph = f->getGlyph(cp, style);
    prevAdvance = glyph ? glyph->advanceX : 0;
    prevCp = cp;
  }
  return width + fp4::toPixel(prevAdvance);
}

void GfxRenderer::drawText(const int fontId, const int x, const int y, const char* text, const bool black,
                           const EpdFontFamily::Style style, BidiUtils::BidiBaseDir, const int8_t tracking) const {
  const auto* f = familyOf(*this, fontId);
  if (!f || !text || !*text) return;
  const EpdFontData* data = f->getData(style);
  const int baseline = y + f->getData(EpdFontFamily::REGULAR)->ascender;
  int cursor = x;
  int32_t prevAdvance = 0;
  uint32_t cp, prevCp = 0;
  while ((cp = utf8NextCodepoint(reinterpret_cast<const uint8_t**>(&text)))) {
    if (utf8IsCombiningMark(cp)) continue;
    cp = f->applyLigatures(cp, text, style);
    if (prevCp)
      cursor += fp4::toPixel(prevAdvance + f->getKerning(prevCp, cp, style)) +
                gfxInternal::trackingBetween(prevCp, cp, tracking);
    const EpdGlyph* glyph = f->getGlyph(cp, style);
    prevAdvance = glyph ? glyph->advanceX : 0;
    prevCp = cp;
    if (!glyph || !glyph->width || !glyph->height) continue;
    const GlyphPixels px = pixelsOf(data, glyph);
    // UI frames paint levels 2 and 3 (glyphBitmap::Plane::BWText).
    for (int gy = 0; gy < glyph->height; ++gy)
      for (int gx = 0; gx < glyph->width; ++gx)
        if (px.level(gx, gy) >= 2) drawPixel(cursor + glyph->left + gx, baseline - glyph->top + gy, black);
  }
}

#include "TextWrap.h"
#include "TextLayout.inc"

HostPanel::HostPanel() : renderer(display) {
#if FREEINK_DEVICE_METALIO_EINK4PLUS
  constexpr int w = 1216, h = 684;
#elif defined(FREEINK_DEVICE_JIANSHU_Y1) && FREEINK_DEVICE_JIANSHU_Y1
  constexpr int w = 760, h = 568;
#elif defined(FREEINK_DEVICE_E39P1) && FREEINK_DEVICE_E39P1
  // 552x768 used portrait: the 768x552 panel turned on its side.
  constexpr int w = 768, h = 552;  // native landscape, used portrait (as the panel)
#else
  constexpr int w = 800, h = 480;
#endif
  fb.assign(static_cast<size_t>(w) * h / 8, 0xFF);
  renderer.frameBuffer = fb.data();
  renderer.panelWidth = w;
  renderer.panelHeight = h;
  renderer.panelWidthBytes = w / 8;
  renderer.frameBufferSize = static_cast<uint32_t>(fb.size());
  renderer.setOrientation(GfxRenderer::Portrait);
  renderer.uiMonoFrame_ = true;
  renderer.fontMap.emplace(SMALL_FONT_ID, EpdFontFamily(&kSmall, &kSmall));
  renderer.fontMap.emplace(UI_10_FONT_ID, EpdFontFamily(&kBody, &kBody));
  renderer.fontMap.emplace(UI_12_FONT_ID, EpdFontFamily(&kTitle, &kTitle));
  renderer.fontMap.emplace(DIGITS_STAT_FONT_ID, EpdFontFamily(&kStat, &kStat));
  renderer.fontMap.emplace(DIGITS_DATE_FONT_ID, EpdFontFamily(&kDate, &kDate));
}

bool HostPanel::ink(const int x, const int y) const {
  if (x < 0 || y < 0 || x >= width() || y >= height()) return false;
  int px = 0, py = 0;
  gfxInternal::rotateCoordinates(renderer.getOrientation(), x, y, &px, &py, renderer.panelWidth, renderer.panelHeight);
  return ((fb[py * renderer.panelWidthBytes + px / 8] >> (7 - px % 8)) & 1) == 0;
}

int HostPanel::inkIn(const int x, const int y, const int w, const int h) const {
  int n = 0;
  for (int yy = y; yy < y + h; ++yy)
    for (int xx = x; xx < x + w; ++xx) n += ink(xx, yy);
  return n;
}

namespace {
uint32_t crc32(const uint8_t* data, const size_t n, uint32_t crc = 0) {
  crc = ~crc;
  for (size_t i = 0; i < n; ++i) {
    crc ^= data[i];
    for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
  }
  return ~crc;
}

void be32(std::vector<uint8_t>& out, const uint32_t v) {
  for (int s = 24; s >= 0; s -= 8) out.push_back(static_cast<uint8_t>(v >> s));
}

void chunk(std::vector<uint8_t>& png, const char* type, const std::vector<uint8_t>& body) {
  be32(png, static_cast<uint32_t>(body.size()));
  std::vector<uint8_t> typed(type, type + 4);
  typed.insert(typed.end(), body.begin(), body.end());
  png.insert(png.end(), typed.begin(), typed.end());
  be32(png, crc32(typed.data(), typed.size()));
}
}  // namespace

void HostPanel::writePng(const std::string& path) const {
  const int w = width(), h = height();
  std::vector<uint8_t> raw;
  raw.reserve(static_cast<size_t>(w + 1) * h);
  for (int y = 0; y < h; ++y) {
    raw.push_back(0);  // filter: none
    for (int x = 0; x < w; ++x) raw.push_back(ink(x, y) ? 0 : 255);
  }
  // zlib stream of stored (uncompressed) deflate blocks.
  std::vector<uint8_t> z = {0x78, 0x01};
  for (size_t at = 0; at < raw.size();) {
    const size_t n = std::min<size_t>(65535, raw.size() - at);
    z.push_back(at + n == raw.size() ? 1 : 0);
    z.push_back(static_cast<uint8_t>(n));
    z.push_back(static_cast<uint8_t>(n >> 8));
    z.push_back(static_cast<uint8_t>(~n));
    z.push_back(static_cast<uint8_t>(~n >> 8));
    z.insert(z.end(), raw.begin() + at, raw.begin() + at + n);
    at += n;
  }
  uint32_t a = 1, b = 0;
  for (const uint8_t v : raw) {
    a = (a + v) % 65521;
    b = (b + a) % 65521;
  }
  be32(z, (b << 16) | a);
  std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
  std::vector<uint8_t> header;
  be32(header, static_cast<uint32_t>(w));
  be32(header, static_cast<uint32_t>(h));
  header.insert(header.end(), {8, 0, 0, 0, 0});  // 8-bit grayscale
  chunk(png, "IHDR", header);
  chunk(png, "IDAT", z);
  chunk(png, "IEND", {});
  FILE* file = std::fopen(path.c_str(), "wb");
  if (!file) {
    std::fprintf(stderr, "cannot write %s\n", path.c_str());
    std::abort();
  }
  std::fwrite(png.data(), 1, png.size(), file);
  std::fclose(file);
}
