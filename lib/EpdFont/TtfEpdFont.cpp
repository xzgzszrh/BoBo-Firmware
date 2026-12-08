#include "TtfEpdFont.h"

#if CROSSPOINT_VECTOR_FONTS

#include <bobo/log.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <MemoryManager.h>
#include <Utf8.h>
#include <bobo/mem.h>
#include <bobo/os.h>

#include <algorithm>
#include <cmath>
#include <new>

// Glyphs rasterized since boot (the reader's [PERF] log).
uint32_t g_ttfRasterCount = 0;
// Glyphs this cache could not serve with a bitmap, by cause, and cache resets since boot (SiFli 缺字 hunt, 11-24;
// the SiFli console's bobo_font prints them): no face has it / the lookup tables could not grow / FreeType could
// not rasterize it / the bitmap arena could not hold it (each of the last three leaves an advance-only glyph, drawn
// blank, cached until the next flush); flushes at the glyph/byte ceiling; releaseResidentCaches() calls.
uint32_t g_ttfFailResolve = 0;
uint32_t g_ttfFailTable = 0;
uint32_t g_ttfFailRaster = 0;
uint32_t g_ttfFailArena = 0;
uint32_t g_ttfFlushes = 0;
uint32_t g_ttfReleases = 0;
// A table or the bitmap arena that cannot grow restarts the cache inside the capacity it already has (see
// faultGlyph); false: the pre-v1935 behavior (the glyph is cached advance-only and drawn blank). The SiFli console
// switches it for an A/B on the board (bobo_font recycle on|off).
bool g_ttfRecycleOnGrowFail = true;
uint32_t g_ttfRecycles = 0;

namespace {

// At most 12 diagnostic lines per 10 s: a page of failures must not flood the console.
bool ttfDiagLog() {
  static uint32_t windowStart = 0;
  static uint32_t lines = 0;
  const uint32_t now = static_cast<uint32_t>(bobo::os::now_ms());
  if (now - windowStart >= 10000) {
    windowStart = now;
    lines = 0;
  }
  return ++lines <= 12;
}

// Code points that draw no ink: an advance-only glyph is right for them.
bool inklessCodepoint(const uint32_t cp) {
  return cp <= 0x20 || cp == 0xA0 || cp == 0x3000 || cp == 0xFEFF || (cp >= 0x2000 && cp <= 0x200F) ||
         (cp >= 0x2028 && cp <= 0x202F);
}

// Visible-size probes (see FaceMetrics): 国 永 中 span a CJK face's body.
constexpr uint32_t kCjkProbes[] = {0x56FD, 0x6C38, 0x4E2D};
constexpr uint32_t kMeasurePx = 512;

bool measureFace(freeink::font::FtFont& ft, TtfEpdFont::FaceMetrics& out) {
  out = TtfEpdFont::FaceMetrics{};
  freeink::font::FtFont::RenderOptions unhinted;
  unhinted.hinting = freeink::font::FtFont::HintingMode::None;
  ft.setRenderOptions(unhinted);
  freeink::font::FtFont::GlyphMetrics gm;
  uint32_t sum = 0;
  uint32_t count = 0;
  for (const uint32_t cp : kCjkProbes) {
    const auto gid = ft.glyphId(cp);
    if (gid != 0 && ft.metricsGlyph26_6(gid, kMeasurePx * 64, gm) && gm.height > 0) {
      sum += gm.height;
      ++count;
    }
  }
  if (count >= 2) out.cjkBodyPermille = static_cast<uint16_t>(sum * 1000 / (count * kMeasurePx));
  const auto x = ft.glyphId('x');
  if (x != 0 && ft.metricsGlyph26_6(x, kMeasurePx * 64, gm) && gm.height > 0) {
    out.xHeightPermille = static_cast<uint16_t>(static_cast<uint32_t>(gm.height) * 1000 / kMeasurePx);
  }
  return out.cjkBodyPermille != 0 || out.xHeightPermille != 0;
}

uint32_t scaled26_6(const uint32_t size26_6, const uint16_t permille) {
  const uint32_t s = static_cast<uint32_t>((static_cast<uint64_t>(size26_6) * permille + 500) / 1000);
  return s < 64 ? 64 : s;
}

// Cache growth policy: PsramAlloc ABORTS when fiFontMalloc fails, and vector
// doubling transiently needs old+new blocks, so every cache expansion must be
// an exact, heap-checked reserve. On no-PSRAM boards the block lands in
// internal DRAM and must leave working headroom for the rest of the system.
bool canGrow(const size_t bytes) {
  if (bobo::mem::largest_free_block(bobo::mem::Psram) >= bytes) return true;
  return bobo::mem::largest_free_block(bobo::mem::Internal | bobo::mem::Byte) >= bytes &&
         bobo::mem::free_size(bobo::mem::Internal | bobo::mem::Byte) >= bytes + 12 * 1024;
}

// Exact reserve to `need` rounded up to `step`, capped at `ceil`. Returns
// false (leaving the vector untouched) when the heap cannot fund it.
template <typename V>
bool reserveChecked(V& v, const size_t need, const size_t step, const size_t ceil) {
  if (v.capacity() >= need) return true;
  size_t newCap = ((need + step - 1) / step) * step;
  if (newCap > ceil) newCap = ceil;
  if (newCap < need) newCap = need;  // need may legitimately exceed ceil rounding
  if (!canGrow(newCap * sizeof(typename V::value_type))) return false;
  v.reserve(newCap);
  return true;
}
}  // namespace

void TtfEpdFont::buildInkLut() {
  const InkStyle& s = inkStyle_;
  for (int a = 0; a < 256; ++a) {
    const float c = a / 255.0f;
    float t;
    if (s.hi <= s.lo) {
      t = c >= s.lo ? 1.0f : 0.0f;
    } else {
      t = std::clamp((c - s.lo) / (s.hi - s.lo), 0.0f, 1.0f);
      if (s.gamma != 1.0f && t > 0.0f) t = powf(t, s.gamma);
    }
    inkLut_[a] = static_cast<uint8_t>(15.0f * t + 0.5f);
  }
  inkLutBuilt_ = true;
}

freeink::font::FtFont::RenderOptions TtfEpdFont::renderOptionsFor(const Face& f) const {
  freeink::font::FtFont::RenderOptions ro;
  if (f.fourBit) {
    ro.hinting = inkStyle_.hinting;
    ro.stemDarkening = inkStyle_.stemDarkening;
  } else {
    ro.hinting = freeink::font::FtFont::HintingMode::Auto;
    ro.stemDarkening = true;
  }
  return ro;
}

void TtfEpdFont::setInkStyle(const InkStyle& style) {
  inkStyle_ = style;
  buildInkLut();
  for (Face& f : faces_) {
    if (!f.inited) continue;
    if (f.ready) f.fte().setRenderOptions(renderOptionsFor(f));
    flushFace(f);
  }
}

void TtfEpdFont::addResidentSource(const uint8_t style, const uint8_t* data, const uint32_t len) {
  if (style >= 4 || data == nullptr || len == 0) return;
  Source& s = sources_[style];
  s = Source{};
  s.present = true;
  s.streamed = false;
  s.data = data;
  s.len = len;
}

void TtfEpdFont::addStreamSource(const uint8_t style, const freeink::font::FtFont::ReadFn read, void* ctx,
                                 const unsigned long fileSize) {
  if (style >= 4 || read == nullptr || fileSize == 0) return;
  Source& s = sources_[style];
  s = Source{};
  s.present = true;
  s.streamed = true;
  s.read = read;
  s.ctx = ctx;
  s.fileSize = fileSize;
}

void TtfEpdFont::setLayout(const uint16_t scalePermille, const uint16_t lineHeightPermille) {
  scalePermille_ = scalePermille == 0 ? 1000 : scalePermille;
  lineHeightPermille_ = lineHeightPermille;
}

void TtfEpdFont::addChainResidentSource(const uint8_t slot, const uint8_t style, const uint8_t* data,
                                        const uint32_t len) {
  if (slot >= kMaxChain || style >= 4 || data == nullptr || len == 0) return;
  Source& s = chain_[slot].sources[style];
  s = Source{};
  s.present = true;
  s.data = data;
  s.len = len;
}

void TtfEpdFont::addChainStreamSource(const uint8_t slot, const uint8_t style,
                                      const freeink::font::FtFont::ReadFn read, void* ctx,
                                      const unsigned long fileSize) {
  if (slot >= kMaxChain || style >= 4 || read == nullptr || fileSize == 0) return;
  Source& s = chain_[slot].sources[style];
  s = Source{};
  s.present = true;
  s.streamed = true;
  s.read = read;
  s.ctx = ctx;
  s.fileSize = fileSize;
}

void TtfEpdFont::setChainSlot(const uint8_t slot, const uint16_t scalePermille, const bool latinFirst,
                              const bool regularOnly) {
  if (slot >= kMaxChain) return;
  Chain& c = chain_[slot];
  c.scalePermille = scalePermille == 0 ? 1000 : scalePermille;
  c.latinFirst = latinFirst;
  c.regularOnly = regularOnly;
  c.used = c.sources[Regular].present;
  if (baseSize26_6_) c.size26_6 = scaled26_6(baseSize26_6_, c.scalePermille);
}

void TtfEpdFont::dropChainFace(Chain& c, const uint8_t style) {
  c.ft[style].reset();  // FtFont's destructor releases the FreeType face
  c.inited[style] = false;
}

void TtfEpdFont::clearChain() {
  for (Chain& c : chain_) {
    for (uint8_t st = 0; st < 4; ++st) dropChainFace(c, st);
    c = Chain{};
  }
  // Glyphs served by the old chain would outlive their face.
  for (Face& f : faces_) {
    if (f.inited) flushFace(f);
    f.advCps.clear();  // and so would their advances
    f.advVals.clear();
  }
}

bool TtfEpdFont::anyChainUsed() const {
  for (const Chain& c : chain_)
    if (c.used) return true;
  return false;
}

bool TtfEpdFont::isLatinCodepoint(const uint32_t cp) {
  return (cp >= 0x20 && cp < 0x250) || (cp >= 0x370 && cp < 0x530) || (cp >= 0x1E00 && cp < 0x1F00);
}

bool TtfEpdFont::measureResident(const uint8_t* data, const uint32_t len, FaceMetrics& out) {
  // Heap, not stack: FtFont carries ~200 bytes of state.
  std::unique_ptr<freeink::font::FtFont> ft(new (std::nothrow) freeink::font::FtFont());
  if (!ft || !ft->init(data, len, 64)) return false;
  return measureFace(*ft, out);
}

bool TtfEpdFont::measureStream(const freeink::font::FtFont::ReadFn read, void* ctx, const unsigned long fileSize,
                               FaceMetrics& out) {
  std::unique_ptr<freeink::font::FtFont> ft(new (std::nothrow) freeink::font::FtFont());
  if (!ft || !ft->initStream(read, ctx, fileSize, 64)) return false;
  return measureFace(*ft, out);
}

freeink::font::FtFont* TtfEpdFont::chainFace(const uint8_t slot, uint8_t style) {
  Chain& c = chain_[slot];
  if (!c.used || style >= 4) return nullptr;
  if (c.regularOnly) style = Regular;
  if (c.inited[style]) return c.ft[style] && c.ft[style]->ready() ? c.ft[style].get() : nullptr;
  c.inited[style] = true;
  // Same synthesis rules as resolveFaces(), over this slot's own files.
  const bool bold = (style & 1) != 0;
  const bool ital = (style & 2) != 0;
  uint8_t src = Regular;
  int weight = bold ? 700 : 400;
  bool wantItalic = ital;
  if (c.sources[style].present) {
    src = style;
    weight = 400;
    wantItalic = false;
  } else if (bold && c.sources[Bold].present) {
    src = Bold;
    weight = 400;
  }
  const Source& s = c.sources[src];
  std::unique_ptr<freeink::font::FtFont> ft(new (std::nothrow) freeink::font::FtFont());
  if (!ft) {
    LOG_ERR("TTF", "OOM: chain face %u/%u", slot, style);
    return nullptr;
  }
  const uint16_t px = static_cast<uint16_t>((c.size26_6 + 32) >> 6);
  const bool ok = s.streamed ? ft->initStream(s.read, s.ctx, s.fileSize, px, weight, wantItalic)
                             : ft->init(s.data, s.len, px, weight, wantItalic);
  if (!ok) {
    LOG_ERR("TTF", "Chain face %u/%u failed to init", slot, style);
    return nullptr;
  }
  ft->setRenderOptions(renderOptionsFor(faces_[style]));
  ft->setGposByteBudget(0);  // cross-font text gets no kerning; same-font pairs use legacy 'kern' only
  c.ft[style] = std::move(ft);
  return c.ft[style].get();
}

// Latin-first slots take Latin text ahead of the main sources; everything else
// tries the main sources, then each live slot in order.
bool TtfEpdFont::resolveGlyph(Face& f, const uint32_t cp, GlyphSource& out) {
  const uint8_t style = static_cast<uint8_t>(&f - faces_);
  const bool latin = isLatinCodepoint(cp);
  const auto tryChain = [&](const uint8_t slot) {
    freeink::font::FtFont* ft = chainFace(slot, style);
    if (!ft) return false;
    const auto gid = ft->glyphId(cp);
    if (gid == 0) return false;
    out = GlyphSource{ft, gid, chain_[slot].size26_6};
    return true;
  };
  if (latin) {
    for (uint8_t slot = 0; slot < kMaxChain; ++slot) {
      if (chain_[slot].used && chain_[slot].latinFirst && tryChain(slot)) return true;
    }
  }
  if (!f.inited) initFace(f);
  if (f.ready) {
    // cmap first, then the GSUB result for the ligature presentation
    // codepoints (whose glyphs commonly have no cmap entry at all).
    freeink::font::FtFont::GlyphId gid = f.fte().glyphId(cp);
    if (gid == 0 && cp >= 0xFB00u && cp <= 0xFB04u) gid = f.ligGid[cp - 0xFB00u];
    if (gid != 0) {
      out = GlyphSource{&f.fte(), gid, size26_6_};
      return true;
    }
  }
  for (uint8_t slot = 0; slot < kMaxChain; ++slot) {
    if (!chain_[slot].used || (latin && chain_[slot].latinFirst)) continue;
    if (tryChain(slot)) return true;
  }
  return false;
}

void TtfEpdFont::resolveFaces() {
  // Map each style face onto the best available source. Regular (0) anchors the
  // family; the others prefer an explicit file, then fall back to synthesizing
  // from a related source (wght axis / faux bold for weight, ital axis / oblique
  // for slant — all handled inside FtFont).
  const bool haveB = sources_[Bold].present;
  const bool haveI = sources_[Italic].present;
  const bool haveBI = sources_[BoldItalic].present;

  // regular
  faces_[Regular].srcIndex = Regular;
  faces_[Regular].weight = 400;
  faces_[Regular].wantItalic = false;

  // bold
  faces_[Bold].srcIndex = haveB ? Bold : Regular;
  faces_[Bold].weight = haveB ? 400 : 700;
  faces_[Bold].wantItalic = false;

  // italic
  faces_[Italic].srcIndex = haveI ? Italic : Regular;
  faces_[Italic].weight = 400;
  faces_[Italic].wantItalic = !haveI;  // oblique/axis only when using the roman source

  // bold-italic: dedicated file > bold-of-italic-file > italic-of-bold-file > roman
  Face& bi = faces_[BoldItalic];
  if (haveBI) {
    bi.srcIndex = BoldItalic;
    bi.weight = 400;
    bi.wantItalic = false;
  } else if (haveI) {
    bi.srcIndex = Italic;
    bi.weight = 700;  // wght axis / faux bold on the italic design
    bi.wantItalic = false;
  } else if (haveB) {
    bi.srcIndex = Bold;
    bi.weight = 400;
    bi.wantItalic = true;  // oblique on the bold design
  } else {
    bi.srcIndex = Regular;
    bi.weight = 700;
    bi.wantItalic = true;
  }
}

bool TtfEpdFont::load(const uint16_t pointSize, const bool twoBit, const size_t glyphCacheBytes,
                      const uint16_t maxGlyphs, const bool fourBit) {
  loaded_ = false;
  if (!sources_[Regular].present) return false;
  if (!inkLutBuilt_) buildInkLut();
  // CrossPoint speaks point-size-at-150-DPI (matching the .cpfont converter's
  // FT_Set_Char_Size(size, size, 150, 150)); FreeInkFont speaks pixels. Convert
  // so vector fonts match the on-glyph size and metrics of the bitmap fonts:
  //   ppem = pointSize * 150 / 72, kept in 26.6 so the fractional part survives
  // (glyphs raster and advance at the exact ppem; the per-face sizePx is the
  // rounded form for the integer-pixel Font API).
  baseSize26_6_ = (static_cast<uint32_t>(pointSize) * 150u * 64u + 36u) / 72u;
  size26_6_ = scaled26_6(baseSize26_6_, scalePermille_);
  const uint16_t sizePx = static_cast<uint16_t>((size26_6_ + 32u) >> 6);
  // Chain faces render at explicit 26.6 sizes, so a size change only rescales
  // them; the cached glyphs they produced are flushed with the faces below.
  for (Chain& c : chain_) c.size26_6 = scaled26_6(baseSize26_6_, c.scalePermille);
  resolveFaces();
  for (int i = 0; i < 4; ++i) {
    Face& f = faces_[i];
    f.owner = this;
    f.twoBit = twoBit;
    f.fourBit = fourBit;
    f.sizePx = sizePx;
    f.cap = glyphCacheBytes;
    f.maxGlyphs = maxGlyphs;
    f.inited = false;
    f.ready = false;
    f.initFailures = 0;
    // Flush the glyph/kern caches, not just the arena cursor: faultGlyph
    // consults the lookup tables before anything else, so entries rasterized
    // at a previous size would serve stale metrics — and their bitmaps get
    // overwritten as new-size glyphs refill the arena from offset 0.
    flushFace(f);
    f.advCps.clear();  // layout advances are per size
    f.advVals.clear();
    f.ligPairCount = 0;                  // re-resolved in initFace; stale pairs must not leak
    for (uint32_t& g : f.ligGid) g = 0;  // across a reload with new sources
  }
  initFace(faces_[0]);  // regular eagerly: validates the font + gives metrics
  if (!faces_[0].ready) return false;
  for (int i = 1; i < 4; ++i) setupFace(faces_[i]);  // handlers + placeholder metrics (regular's)
  loaded_ = true;
  return true;
}

void TtfEpdFont::shareFacesFrom(TtfEpdFont& owner) {
  for (int i = 0; i < 4; ++i) {
    faces_[i].sharedFt = &owner.faces_[i].ft;
    owner.faces_[i].lent = true;
  }
}

void TtfEpdFont::initFace(Face& f) {
  if (f.inited) return;
  // upstream 51e0baa2 (#4284): a FreeType init that fails under heap pressure is retried once after
  // evicting caches, and the face is left un-inited so a later fault retries; two failures in a row stop
  // retrying until the caches are released or the font reloads. Before, one failure left the style blank.
  if (f.initFailures >= 2) return;
  f.inited = true;
  const Source& s = sources_[f.srcIndex];
  if (!s.present) {
    f.ready = false;
  } else {
    const auto tryInit = [&]() {
      freeink::font::FtFont& ft = f.fte();
      if (f.sharedFt && ft.ready()) return true;  // opened by the face's owner (shareFacesFrom)
      return s.streamed ? ft.initStream(s.read, s.ctx, s.fileSize, f.sizePx, f.weight, f.wantItalic)
                        : ft.init(s.data, s.len, f.sizePx, f.weight, f.wantItalic);
    };
    f.ready = tryInit();
    if (!f.ready) {
      evictionLocked_ = true;
      freeink::MemoryManager::instance().ensureFree(16 * 1024);
      evictionLocked_ = false;
      f.ready = tryInit();
    }
    if (f.ready) {
      f.initFailures = 0;
    } else {
      f.inited = false;
      f.initFailures++;
      LOG_ERR("TTF", "face %u failed to init (%u in a row; PSRAM largest %u)", static_cast<unsigned>(&f - faces_),
              static_cast<unsigned>(f.initFailures),
              static_cast<unsigned>(bobo::mem::largest_free_block(bobo::mem::Psram)));
    }
  }
  if (f.ready) {
    // Full auto-hinting + stem darkening pair with the BW-aware quantizer in
    // faultGlyph: the 50% ink threshold needs stems snapped to full-coverage
    // pixels or strokes break up / vary per letter on BW page turns (see
    // platformio.ini's FREEINK_FONT_ENABLE_AUTOHINT note). Auto (both axes)
    // rather than Light (vertical only): Light leaves stem WIDTHS fractional,
    // so the ink threshold prints the same-width stem as 1px or 2px depending
    // on each glyph's horizontal phase — visibly uneven letter weights. Auto
    // equalizes stem widths across the face. Darkening nudges borderline-thin
    // strokes over the threshold.
    // A 16-level face (fourBit) takes its options from inkStyle_ instead.
    if (!f.fte().setRenderOptions(renderOptionsFor(f))) {
      LOG_ERR("TTF", "Auto hinting unavailable (FREEINK_FONT_ENABLE_AUTOHINT not compiled)");
    }
    // GPOS kerning for RESIDENT faces only (they borrow a view into the font
    // bytes — free). Unlike GSUB, GPOS must stay resident for render-time
    // pair queries, and a STREAMED face would need an owned DRAM copy exactly
    // when the C3 is poorest (a font big enough to stream, i.e. CJK, where
    // Latin pair kerning barely matters). Budget 0 = streamed faces skip it.
    f.fte().setGposByteBudget(0);
    resolveLigatures(f);
  }
  // Caches are NOT pre-reserved: the byte arena (f.bmp) and the glyph tables
  // grow on demand in faultGlyph and converge on the book's page needs (see the
  // header's memory note). f.cap is only the hard ceiling that triggers a flush.
  setupFace(f);
}

void TtfEpdFont::resolveLigatures(Face& f) {
  // One GSUB pass per face init: resolve the standard Latin ligatures to glyph
  // IDs, then drop the table — nothing else queries GSUB, so a streamed face
  // never keeps its (budgeted) table copy resident.
  static constexpr uint32_t kComps[5][3] = {
      {'f', 'f', 0}, {'f', 'i', 0}, {'f', 'l', 0}, {'f', 'f', 'i'}, {'f', 'f', 'l'}};
  f.fte().setGsubByteBudget(48 * 1024);  // C3 DRAM discipline: oversized GSUB → no ligatures, not OOM
  for (int i = 0; i < 5; ++i) f.ligGid[i] = f.fte().ligatureGlyphId(kComps[i], kComps[i][2] ? 3 : 2);
  f.fte().releaseLigatureTable();

  // Pair table for EpdFont::applyLigatures(), keyed on the U+FB00–FB04
  // presentation codepoints. A ligature is usable if GSUB named a glyph or the
  // cmap maps the presentation codepoint directly. Entries are appended in
  // ascending key order (the ff/fi/fl keys sort below the FB00-chained ones).
  auto avail = [&f](const int i) { return f.ligGid[i] != 0 || f.fte().hasGlyph(0xFB00u + i); };
  f.ligPairCount = 0;
  auto add = [&f](const uint32_t left, const uint32_t right, const uint32_t out) {
    f.ligPairs[f.ligPairCount++] = EpdLigaturePair{(left << 16) | right, out};
  };
  if (avail(0)) add('f', 'f', 0xFB00);
  if (avail(1)) add('f', 'i', 0xFB01);
  if (avail(2)) add('f', 'l', 0xFB02);
  if (avail(0)) {  // ffi/ffl chain through the ff result as the new left
    if (avail(3)) add(0xFB00, 'i', 0xFB03);
    if (avail(4)) add(0xFB00, 'l', 0xFB04);
  }
}

void TtfEpdFont::setupFace(Face& f) {
  // Metrics from this face once live, else borrow the (always-live) regular
  // face's — same font/size, so a fine placeholder until this face is faulted.
  freeink::font::FtFont& src = f.ready ? f.fte() : faces_[0].fte();
  // Fractional-ppem line metrics, rounded once here rather than per-call.
  freeink::font::FtFont::LineMetrics lm;
  int ascent, lineHeight;
  if (src.lineMetrics26_6(f.owner->size26_6_, lm)) {
    ascent = static_cast<int>((lm.ascender26_6 + 32) >> 6);
    lineHeight = static_cast<int>((lm.height26_6 + 32) >> 6);
  } else {
    ascent = src.ascent(f.sizePx);
    lineHeight = src.lineHeight(f.sizePx);
  }
  if (f.owner->lineHeightPermille_ != 0) {
    // Font-independent pitch: a share of the unscaled em. The face's own
    // ascent/descent box is centered in it so tall-hhea fonts don't sink.
    const int faceAscent = ascent;
    const int faceDescent = lineHeight - ascent > 0 ? lineHeight - ascent : 0;
    const uint64_t pitch26_6 = static_cast<uint64_t>(f.owner->baseSize26_6_) * f.owner->lineHeightPermille_ / 1000;
    lineHeight = static_cast<int>((pitch26_6 + 32) >> 6);
    if (src.lineMetrics26_6(f.owner->size26_6_, lm)) {
      const int a = static_cast<int>((lm.ascender26_6 + 32) >> 6);
      const int d = static_cast<int>((-lm.descender26_6 + 32) >> 6);
      ascent = (lineHeight + a - d + 1) / 2;
    } else {
      ascent = (lineHeight + faceAscent - faceDescent + 1) / 2;
    }
    ascent = std::clamp(ascent, 0, lineHeight);
  }
  f.data = EpdFontData{};
  f.data.advanceY = static_cast<uint8_t>(lineHeight > 255 ? 255 : (lineHeight < 0 ? 0 : lineHeight));
  f.data.ascender = ascent;
  f.data.descender = lineHeight - ascent > 0 ? lineHeight - ascent : 0;
  f.data.is2Bit = f.twoBit && !f.fourBit;
  f.data.is4Bit = f.fourBit;
  f.data.glyphMissHandler = &TtfEpdFont::missThunk;
  f.data.glyphMissCtx = &f;
  f.data.coverageHandler = &TtfEpdFont::coverageThunk;
  f.data.vectorBitmapHandler = &TtfEpdFont::bitmapThunk;
  // GSUB-derived ligature pairs (resolveLigatures). Empty until this face
  // inits — a lazy style renders its first pass ligature-free, then picks
  // them up once its glyphs fault the face in.
  f.data.ligaturePairs = f.ligPairCount ? f.ligPairs : nullptr;
  f.data.ligaturePairCount = f.ligPairCount;
  f.data.kernHandler = &TtfEpdFont::kernThunk;
}

void TtfEpdFont::flushFace(Face& f) {
  f.glyphs.clear();
  f.cps.clear();
  f.slot.clear();
  f.kernKeys.clear();
  f.kernVals.clear();
  f.bmp.reset();  // the slabs stay for the next page (oversize bitmaps' own blocks are freed)
  f.used = 0;
}

void TtfEpdFont::clearCache() {
  // Drop cached page glyphs on every inited face but keep the allocations: the
  // vectors keep capacity (clear() does not free) and f.bmp keeps its buffer, so
  // the next prewarm re-faults into buffers already sized to the book.
  for (Face& f : faces_) {
    if (f.inited) flushFace(f);
  }
}

void TtfEpdFont::releaseResidentCaches() {
  if (evictionLocked_) return;  // mid-fault: this font's faces are live
  ++g_ttfReleases;
  if (ttfDiagLog()) {
    LOG_INF("TTF", "caches released (#%lu; %u glyphs, %u KB in the regular face)",
            static_cast<unsigned long>(g_ttfReleases), static_cast<unsigned>(faces_[0].glyphs.size()),
            static_cast<unsigned>(faces_[0].used / 1024));
  }
  for (int i = 0; i < 4; ++i) {
    Face& f = faces_[i];
    f.initFailures = 0;  // upstream 51e0baa2: memory was just freed; a failed face may init now
    // Actually RELEASE the caches (swap-with-empty frees capacity; clear() alone
    // would not).
    flushFace(f);
    f.bmp.release();
    freeink::font::PsramVector<EpdGlyph>().swap(f.glyphs);
    freeink::font::PsramVector<uint32_t>().swap(f.cps);
    freeink::font::PsramVector<uint16_t>().swap(f.slot);
    freeink::font::PsramVector<uint64_t>().swap(f.kernKeys);
    freeink::font::PsramVector<int8_t>().swap(f.kernVals);
    freeink::font::PsramVector<uint32_t>().swap(f.advCps);
    freeink::font::PsramVector<uint16_t>().swap(f.advVals);
    // Keep the regular face's FreeType face live so coverage()/metrics still
    // answer without a reload (mirrors SD keeping its interval table resident).
    // Shed the lazy bold/italic/bold-italic faces entirely; they re-init on the
    // next glyph fault for that style. Chain faces follow the same rule.
    if (i == 0) continue;
    for (Chain& c : chain_) dropChainFace(c, static_cast<uint8_t>(i));
    if (f.inited && !f.sharedFt && !f.lent) {  // a shared face stays open (shareFacesFrom)
      f.ft.deinit();
      f.inited = false;
      f.ready = false;
    }
  }
}

const EpdGlyph* TtfEpdFont::faultGlyph(Face& f, const uint32_t cp) {
  if (!f.inited) initFace(f);
  if (!f.ready && !anyChainUsed()) return nullptr;
  {
    const auto it = std::lower_bound(f.cps.begin(), f.cps.end(), cp);
    if (it != f.cps.end() && *it == cp) return &f.glyphs[f.slot[static_cast<size_t>(it - f.cps.begin())]];
  }

  // The main sources, or the chain face that has this codepoint (see
  // resolveGlyph); the glyph caches below do not care which.
  GlyphSource gs;
  if (!resolveGlyph(f, cp, gs)) {
    ++g_ttfFailResolve;
    if (ttfDiagLog()) {
      LOG_ERR("TTF", "U+%04lX: in no face (style %u, main %s)", static_cast<unsigned long>(cp),
              static_cast<unsigned>(&f - faces_), f.ready ? "ready" : "not ready");
    }
    return nullptr;
  }

  // Glyph-ID render at the exact fractional ppem. The raster pass also yields
  // the unhinted 26.6 advance, which the 12.4 EpdGlyph.advanceX preserves for
  // the renderer's differential rounding (GlyphBitmap.advance is whole
  // pixels), so a MISS costs one glyph load; the metrics load only runs when
  // rasterizing fails.
  freeink::font::FtFont::GlyphMetrics gm;
  const freeink::font::GlyphBitmap* g = gs.ft->rasterizeGlyph26_6(gs.gid, gs.size26_6);
  ++g_ttfRasterCount;
  bool haveMetrics = g != nullptr;
  if (g) {
    gm.advance26_6 = gs.ft->lastAdvance26_6();
  } else {
    const auto why = gs.ft->lastGlyphFailure();
    const int err = gs.ft->lastGlyphError();
    haveMetrics = gs.ft->metricsGlyph26_6(gs.gid, gs.size26_6, gm);
    if (!inklessCodepoint(cp)) {
      ++g_ttfFailRaster;
      if (ttfDiagLog()) {
        LOG_ERR("TTF", "U+%04lX: raster failed (gid %lu, cause %d, FT error 0x%x, metrics %s) - drawn blank",
                static_cast<unsigned long>(cp), static_cast<unsigned long>(gs.gid), static_cast<int>(why), err,
                haveMetrics ? "ok" : "failed");
      }
    }
  }
  uint32_t px = (g && g->pixels) ? static_cast<uint32_t>(g->width) * g->height : 0;
  size_t bytes = px ? (f.fourBit ? (px + 1) / 2 : f.twoBit ? (px + 3) / 4 : (px + 7) / 8) : 0;
  if (bytes > f.cap) {
    ++g_ttfFailArena;
    if (ttfDiagLog()) LOG_ERR("TTF", "U+%04lX: %u B over the cache ceiling", static_cast<unsigned long>(cp),
                              static_cast<unsigned>(bytes));
    bytes = 0;
    px = 0;
  }
  // R-22: the slabs (whole blocks, a bitmap never straddles two) count against the ceiling as well.
  const bool slabCeiling =
      bytes != 0 && f.bmp.held() + f.bmp.growthFor(bytes) > std::max(f.cap, GlyphSlabArena::kSlabBytes);
  if (f.glyphs.size() >= f.maxGlyphs || f.used + bytes > f.cap || slabCeiling) {
    ++g_ttfFlushes;
    if (ttfDiagLog()) {
      LOG_INF("TTF", "cache full (%u glyphs, %u KB): flushed", static_cast<unsigned>(f.glyphs.size()),
              static_cast<unsigned>(f.used / 1024));
    }
    flushFace(f);
  }

  // All growth below is exact and heap-checked (see reserveChecked). On a
  // failed grow, ask the memory manager to evict rebuildable caches (render
  // glyph cache, other fonts' arenas — evictionLocked_ keeps THIS font's
  // faces alive) and retry once. After that: a failed table grow is an
  // uncached miss (caller skips the glyph this pass); a failed arena grow
  // degrades to an advance-only glyph so layout survives.
  static constexpr size_t kTableStep = 64;
  const auto growTables = [&]() {
    return reserveChecked(f.glyphs, f.glyphs.size() + 1, kTableStep, f.maxGlyphs) &&
           reserveChecked(f.cps, f.cps.size() + 1, kTableStep, f.maxGlyphs) &&
           reserveChecked(f.slot, f.slot.size() + 1, kTableStep, f.maxGlyphs);
  };
  const auto evictOthers = [&]() {
    evictionLocked_ = true;
    freeink::MemoryManager::instance().ensureFree(16 * 1024);
    evictionLocked_ = false;
  };
  // The cache cannot grow - PSRAM in pieces: every growth step needs ONE block of the whole new size (v1934 while
  // reading: 1.6 MB free, no piece over 466 KB) - so it starts over inside the capacity it already has, as at the
  // ceiling above. Before, from then on every glyph new to the book was cached advance-only and drawn blank, until
  // a chapter change released the cache: the first pages of each chapter whole, later ones missing characters
  // (SiFli, 11-24). The page's glyphs dropped here fault back in when they are drawn.
  const auto recycle = [&](const char* what) {
    if (!g_ttfRecycleOnGrowFail || f.glyphs.empty()) return false;
    ++g_ttfRecycles;
    if (ttfDiagLog()) {
      LOG_INF("TTF", "%s cannot grow (PSRAM largest %u): cache restarted in its %u KB / %u glyphs", what,
              static_cast<unsigned>(bobo::mem::largest_free_block(bobo::mem::Psram)),
              static_cast<unsigned>(f.bmp.held() / 1024), static_cast<unsigned>(f.glyphs.capacity()));
    }
    flushFace(f);
    return true;
  };
  // R-22: arena growth is one more slab (GlyphSlabArena::kSlabBytes), or a block of its own for a bitmap bigger than
  // a slab - never a copy of what the cache holds, never one block of the whole cache.
  const auto growArena = [&]() {
    if (f.bmp.fits(bytes)) return true;
    return canGrow(f.bmp.growthFor(bytes)) && f.bmp.reserve(bytes);
  };
  if (!growTables()) {
    evictOthers();
    if (!growTables() && !(recycle("glyph table") && growTables())) {
      ++g_ttfFailTable;
      if (ttfDiagLog()) {
        LOG_ERR("TTF", "U+%04lX: glyph table cannot grow past %u (PSRAM largest %u)", static_cast<unsigned long>(cp),
                static_cast<unsigned>(f.glyphs.capacity()),
                static_cast<unsigned>(bobo::mem::largest_free_block(bobo::mem::Psram)));
      }
      return nullptr;
    }
  }
  if (px && !growArena()) {
    evictOthers();
    if (!growArena() && !(recycle("bitmap arena") && growArena())) {
      ++g_ttfFailArena;
      if (ttfDiagLog()) {
        LOG_ERR("TTF", "U+%04lX: bitmap arena cannot grow to %u B (PSRAM largest %u) - drawn blank",
                static_cast<unsigned long>(cp), static_cast<unsigned>(f.used + bytes),
                static_cast<unsigned>(bobo::mem::largest_free_block(bobo::mem::Psram)));
      }
      bytes = 0;
      px = 0;
    }
  }

  EpdGlyph eg{};
  const int32_t adv12_4 = haveMetrics ? (gm.advance26_6 + 2) >> 2 : (g ? g->advance << 4 : 0);
  eg.advanceX = static_cast<uint16_t>(adv12_4 < 0 ? 0 : adv12_4);
  // The slab arena grew on demand above (growArena) toward the book's page high-water mark; the flush above keeps
  // it within the ceiling, and clearCache keeps the slabs across page turns. place() only fails when growArena did
  // not make room (it was then reported, and px is 0).
  uint32_t handle = 0;
  uint8_t* dst = (px && g && g->pixels) ? f.bmp.place(bytes, handle) : nullptr;
  if (dst != nullptr) {
    for (size_t i = 0; i < bytes; ++i) dst[i] = 0;
    for (uint32_t i = 0; i < px; ++i) {
      const uint8_t a = g->pixels[i];
      if (f.fourBit) {
        dst[i >> 1] |= static_cast<uint8_t>(inkLut_[a] << ((i & 1) ? 0 : 4));
      } else if (f.twoBit) {
        // Same 25/50/75% level thresholds as the .cpfont converter
        // (fontconvert_sdcard.py's 4-bit >=4/8/12 downsample), so a TTF face
        // prints at the same stroke weight as its .cpfont rendition. The BW
        // page-turn pass inks ANY nonzero level, so the 25% start is what
        // gives CJK strokes their full weight; starting at 50% rendered
        // visibly thinner than cpfont.
        const uint8_t v = a < 64 ? 0 : a < 128 ? 1 : a < 192 ? 2 : 3;
        dst[i >> 2] |= static_cast<uint8_t>(v << ((3 - (i & 3)) * 2));
      } else if (a >= 128) {
        dst[i >> 3] |= static_cast<uint8_t>(1u << (7 - (i & 7)));
      }
    }
    eg.width = static_cast<uint8_t>(g->width);
    eg.height = static_cast<uint8_t>(g->height);
    eg.left = g->xoff;
    // FreeInkFont's yoff is negative-above (top offset from baseline); CrossPoint's
    // EpdGlyph.top is positive-above (renderer computes screen Y = cursorY - top,
    // matching the .cpfont converter's top = FreeType bitmap_top). Flip the sign.
    eg.top = static_cast<int16_t>(-g->yoff);
    eg.dataOffset = handle;  // GlyphSlabArena handle: bitmapThunk resolves it
    eg.dataLength = static_cast<uint16_t>(bytes);
    f.used += bytes;
  } else {
    eg.dataOffset = 0;
    eg.dataLength = 0;
  }

  f.glyphs.push_back(eg);
  const uint16_t newIdx = static_cast<uint16_t>(f.glyphs.size() - 1);
  const auto it = std::lower_bound(f.cps.begin(), f.cps.end(), cp);
  const size_t pos = static_cast<size_t>(it - f.cps.begin());
  f.cps.insert(it, cp);
  f.slot.insert(f.slot.begin() + pos, newIdx);
  return &f.glyphs[newIdx];
}

int8_t TtfEpdFont::faultKern(Face& f, const uint32_t leftCp, const uint32_t rightCp) {
  if (leftCp == 0 || rightCp == 0) return 0;
  if (!f.inited) initFace(f);
  if (!f.ready && !anyChainUsed()) return 0;
  const uint64_t key = (uint64_t(leftCp) << 32) | rightCp;
  {
    const auto it = std::lower_bound(f.kernKeys.begin(), f.kernKeys.end(), key);
    if (it != f.kernKeys.end() && *it == key) return f.kernVals[static_cast<size_t>(it - f.kernKeys.begin())];
  }

  // 26.6 → 4.4 (round-half-away), clamped to the int8 contract (±8px, far
  // beyond any real kern at reader sizes).
  // Only a pair drawn from one face has a kern value; a pair straddling the
  // main font and a chain font sits at its plain advances.
  GlyphSource left;
  GlyphSource right;
  int32_t k26 = 0;
  if (resolveGlyph(f, leftCp, left) && resolveGlyph(f, rightCp, right) && left.ft == right.ft) {
    k26 = left.ft->kerningGlyphs26_6(left.gid, right.gid, left.size26_6);
  }
  int32_t k4 = (k26 + (k26 < 0 ? -2 : 2)) / 4;
  if (k4 < -128) k4 = -128;
  if (k4 > 127) k4 = 127;

  // Text uses few distinct pairs; the cap only guards against pathological
  // content churning the cache without bound.
#if defined(BOBO_LITE) && BOBO_LITE
  // BoBoLite (no PSRAM): the cache reserves its cap at once (9 B a pair), and CJK text makes nearly every
  // pair new: 512 held 9.8 KB of internal RAM on the E39P1 home screen. Past 64, pairs are looked up again.
  static constexpr size_t kKernCap = 64;
#else
  static constexpr size_t kKernCap = 512;
#endif
  if (f.kernKeys.size() >= kKernCap) {
    f.kernKeys.clear();
    f.kernVals.clear();
  }
  // One-time exact reserve: with capacity pinned at the cap, the sorted
  // inserts below never touch the allocator. Uncached result if the heap
  // cannot fund the cache at all.
  if (!reserveChecked(f.kernKeys, kKernCap, kKernCap, kKernCap) ||
      !reserveChecked(f.kernVals, kKernCap, kKernCap, kKernCap)) {
    return static_cast<int8_t>(k4);
  }
  const auto it = std::lower_bound(f.kernKeys.begin(), f.kernKeys.end(), key);
  const size_t pos = static_cast<size_t>(it - f.kernKeys.begin());
  f.kernKeys.insert(it, key);
  f.kernVals.insert(f.kernVals.begin() + pos, static_cast<int8_t>(k4));
  return static_cast<int8_t>(k4);
}

bool TtfEpdFont::layoutAdvance(const EpdFont* face, const uint32_t cp, uint16_t& advance12_4) {
  if (!loaded_ || face == nullptr) return false;
  Face* fp = nullptr;
  for (Face& candidate : faces_) {
    if (&candidate.font == face) fp = &candidate;
  }
  if (fp == nullptr) return false;
  Face& f = *fp;
  // Same gates as faultGlyph: a face that cannot serve any glyph measures as before.
  if (!f.inited) initFace(f);
  if (!f.ready && !anyChainUsed()) return false;
  {
    const auto it = std::lower_bound(f.cps.begin(), f.cps.end(), cp);
    if (it != f.cps.end() && *it == cp) {
      advance12_4 = f.glyphs[f.slot[static_cast<size_t>(it - f.cps.begin())]].advanceX;
      return true;
    }
  }
  {
    const auto it = std::lower_bound(f.advCps.begin(), f.advCps.end(), cp);
    if (it != f.advCps.end() && *it == cp) {
      advance12_4 = f.advVals[static_cast<size_t>(it - f.advCps.begin())];
      return true;
    }
  }
  GlyphSource gs;
  if (!resolveGlyph(f, cp, gs)) return false;
  // The glyph load faultGlyph does, minus the raster: the same linearHoriAdvance, rounded the same way.
  freeink::font::FtFont::GlyphMetrics gm;
  if (!gs.ft->metricsGlyph26_6(gs.gid, gs.size26_6, gm)) return false;
  const int32_t adv12_4 = (gm.advance26_6 + 2) >> 2;
  advance12_4 = static_cast<uint16_t>(adv12_4 < 0 ? 0 : adv12_4);
  static constexpr size_t kAdvCap = 4096;  // ~24 KB a face; a book's working set, restarted when full
  if (f.advCps.size() >= kAdvCap) {
    f.advCps.clear();
    f.advVals.clear();
  }
  if (reserveChecked(f.advCps, f.advCps.size() + 1, 256, kAdvCap) &&
      reserveChecked(f.advVals, f.advVals.size() + 1, 256, kAdvCap)) {
    const auto it = std::lower_bound(f.advCps.begin(), f.advCps.end(), cp);
    const size_t pos = static_cast<size_t>(it - f.advCps.begin());
    f.advCps.insert(it, cp);
    f.advVals.insert(f.advVals.begin() + pos, advance12_4);
  }
  return true;
}

const EpdGlyph* TtfEpdFont::missThunk(void* ctx, const uint32_t codepoint) {
  Face* f = static_cast<Face*>(ctx);
  return f->owner->faultGlyph(*f, codepoint);
}
int8_t TtfEpdFont::kernThunk(void* ctx, const uint32_t leftCp, const uint32_t rightCp) {
  Face* f = static_cast<Face*>(ctx);
  return f->owner->faultKern(*f, leftCp, rightCp);
}
const uint8_t* TtfEpdFont::bitmapThunk(void* ctx, const EpdGlyph* glyph) {
  if (glyph == nullptr || glyph->dataLength == 0) return nullptr;
  return static_cast<Face*>(ctx)->bmp.at(glyph->dataOffset);
}
bool TtfEpdFont::coverageThunk(void* ctx, const uint32_t codepoint) {
  // All styles share one file → coverage comes from the always-live regular face.
  TtfEpdFont* owner = static_cast<Face*>(ctx)->owner;
  Face& reg = owner->faces_[0];
  if (reg.fte().hasGlyph(codepoint)) return true;
  // Ligature presentation codepoints resolvable through GSUB despite no cmap
  // entry (some EPUBs carry literal U+FB01/U+FB02 in their text).
  if (codepoint >= 0xFB00u && codepoint <= 0xFB04u && reg.ligGid[codepoint - 0xFB00u] != 0) return true;
  for (uint8_t slot = 0; slot < kMaxChain; ++slot) {
    freeink::font::FtFont* ft = owner->chainFace(slot, 0);
    if (ft && ft->hasGlyph(codepoint)) return true;
  }
  return false;
}

EpdFontFamily TtfEpdFont::family() const {
  return EpdFontFamily(&faces_[0].font, &faces_[1].font, &faces_[2].font, &faces_[3].font);
}

EpdFontFamily TtfEpdFont::regularFamily() const { return EpdFontFamily(&faces_[0].font); }

bool TtfEpdFont::build(const char* utf8) {
  if (!loaded_) return false;
  flushFace(faces_[0]);
  return addCoverage(utf8);
}
bool TtfEpdFont::addCoverage(const char* utf8, const uint8_t styleMask) {
  if (!loaded_ || utf8 == nullptr) return false;
  for (uint8_t style = 0; style < 4; ++style) {
    if (!(styleMask & (1 << style))) continue;
    const auto* p = reinterpret_cast<const unsigned char*>(utf8);
    while (*p != '\0') faultGlyph(faces_[style], utf8NextCodepoint(&p));
  }
  return true;
}

#endif  // CROSSPOINT_VECTOR_FONTS
