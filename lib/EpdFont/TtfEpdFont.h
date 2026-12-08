#pragma once

// CrossPoint <- FreeInkFont adapter (FreeType, 4-style, lazy, streaming).
//
// Renders one or more TrueType/OpenType files — including OpenType VARIABLE
// fonts — as a CrossPoint EpdFontFamily with regular / bold / italic /
// bold-italic via the FreeInkFont FreeType backend.
//
// STYLE SOURCES. A family can be built from up to four source files, one per
// style role (0=regular, 1=bold, 2=italic, 3=bold-italic); only regular is
// required. Each face resolves to the best available source:
//   * an explicit file for that style, if supplied (e.g. a separate
//     Family-Italic.ttf → true italic letterforms, or a static Family-Bold.ttf);
//   * else the regular source with the wght axis pushed to bold (variable
//     fonts) or a per-glyph outline embolden (static) for bold;
//   * else the regular source with an ital/slnt axis or an oblique shear for
//     italic. Bold-italic combines the two, preferring an italic source's bold.
// So a single variable file yields all four styles, and dropping in dedicated
// Bold/Italic files upgrades those styles to the real designs.
//
// Memory-lean:
//   * STREAMING (addStreamSource) — FreeType pulls bytes from SD on demand, so a
//     multi-MB variable/CJK file never sits in RAM. Use addResidentSource() only
//     for small fonts already held in RAM.
//   * LAZY per-style faces — only the regular face is built up front; bold /
//     italic / bold-italic (and their glyph caches) are created on first use, so
//     a book with no bold pays nothing for it.
//   * per-face glyph caches that GROW TO CONVERGE (no worst-case pre-reserve):
//     the byte arena and glyph tables start empty and grow only to the book's
//     actual page needs, then stop touching the allocator (clearCache keeps the
//     capacity across page turns). Bounded by a hard byte cap that flushes when
//     full, and shed entirely by releaseResidentCaches() on heap-critical
//     transitions — on par with the SD (.cpfont) font system's discipline.
//   * caches live in PSRAM when the board has it (FontPsram / FontAlloc), so
//     glyph arenas don't consume scarce internal SRAM.
//
// Lifetime: every configured source (resident bytes or streamed read source,
// e.g. an open SD file) is BORROWED and must outlive this object, which must
// outlive any GfxRenderer registration.
//
// SIZE NORMALIZATION. setLayout() scales the main sources' ppem so a family's
// visible size (CJK body / x-height, see measure*()) matches the reference
// face at the same size number, and can pin the line pitch to a share of the
// unscaled em so line spacing no longer follows each font's hhea height.
//
// PER-GLYPH CHAIN. Up to kMaxChain extra fonts answer codepoints the main
// sources lack (e.g. the built-in CJK face behind a Latin-only family). A
// latinFirst slot instead takes Latin/Greek/Cyrillic/digits ahead of the main
// sources (a separate 西文 font). Chain glyphs land in the same per-style
// caches; their FreeType faces init lazily on the first miss.

#include "VectorFontSupport.h"

#if CROSSPOINT_VECTOR_FONTS

#include <FontPsram.h>
#include <FtFont.h>

#include <cstddef>
#include <cstdint>
#include <memory>

#include "EpdFont.h"
#include "EpdFontData.h"
#include "EpdFontFamily.h"
#include "GlyphSlabArena.h"

class TtfEpdFont {
 public:
  // Style roles for source slots.
  enum Style : uint8_t { Regular = 0, Bold = 1, Italic = 2, BoldItalic = 3 };

  // Configure a source file for a style role BEFORE calling load(). Regular is
  // required; the rest are optional and upgrade their style to a real design.
  // Resident: bytes borrowed. Streamed: read source borrowed.
  void addResidentSource(uint8_t style, const uint8_t* data, uint32_t len);
  void addStreamSource(uint8_t style, freeink::font::FtFont::ReadFn read, void* ctx, unsigned long fileSize);

  // Build the family at the given reader point size from the configured sources.
  // Returns false if the regular source is missing or unparseable.
  // How a 16-level (fourBit) face turns outlines into ink: the hinting, stem
  // darkening, and the curve from 8-bit coverage to the 0-15 ink level.
  // Coverage below lo stays paper and above hi is full ink; the linear ramp
  // between is raised to gamma (>1 lightens partial coverage: crisper, thinner
  // edges). lo == hi is a hard threshold.
  struct InkStyle {
    freeink::font::FtFont::HintingMode hinting = freeink::font::FtFont::HintingMode::Auto;
    bool stemDarkening = true;
    float lo = 0.0f;
    float hi = 1.0f;
    float gamma = 1.0f;
  };
  // Takes effect at once: live faces get the new options and drop their
  // cached glyphs. Callable before load().
  void setInkStyle(const InkStyle& style);

  // fourBit keeps 16 coverage levels per pixel (EpdFontData::is4Bit) for panels
  // that can show them; it doubles the arena bytes per glyph.
  // Rasterize through `owner`'s FreeType faces, style by style, instead of opening this font's own: the
  // UI sizes of one family then hold a single face set (BoBoLite: about 17 KB of internal RAM per face
  // on the E39P1). Call before load(), with the same sources; `owner` must outlive this font.
  void shareFacesFrom(TtfEpdFont& owner);

  bool load(uint16_t pointSize, bool twoBit = true, size_t glyphCacheBytes = 32 * 1024, uint16_t maxGlyphs = 768,
            bool fourBit = false);

  // Applied by the next load(). scalePermille multiplies the main sources'
  // ppem (1000 = as designed). lineHeightPermille > 0 fixes advanceY to that
  // share of the unscaled em, with the face's own ascent/descent box centered
  // in it; 0 keeps the face's hhea line height.
  void setLayout(uint16_t scalePermille, uint16_t lineHeightPermille);

  // Slot 0: a 西文 family (latinFirst); slot 1: the SD system font (BoBo 宋体);
  // slot 2: the built-in base face (SdCardFontSystem). An unused slot costs ~200 bytes.
  static constexpr uint8_t kMaxChain = 3;
  // Chain sources, configured before load() like the main ones. A slot is
  // live once setChainSlot() ran and its regular (style 0) source is present.
  void addChainResidentSource(uint8_t slot, uint8_t style, const uint8_t* data, uint32_t len);
  void addChainStreamSource(uint8_t slot, uint8_t style, freeink::font::FtFont::ReadFn read, void* ctx,
                            unsigned long fileSize);
  // regularOnly: every style draws this slot's regular face (one FreeType face for
  // the slot instead of up to four; a rare fallback glyph in bold text is regular).
  void setChainSlot(uint8_t slot, uint16_t scalePermille, bool latinFirst, bool regularOnly = false);
  void clearChain();

  // Visible size of a face, in permille of the em: the mean outline height of
  // 国/永/中 (0 when fewer than two exist) and of 'x' (0 when absent).
  // Measured unhinted at 512 ppem through a temporary FreeType face.
  struct FaceMetrics {
    uint16_t cjkBodyPermille = 0;
    uint16_t xHeightPermille = 0;
  };
  static bool measureResident(const uint8_t* data, uint32_t len, FaceMetrics& out);
  static bool measureStream(freeink::font::FtFont::ReadFn read, void* ctx, unsigned long fileSize, FaceMetrics& out);
  // True for codepoints a latinFirst chain slot takes: Latin (incl. extended
  // and additional), Greek, Cyrillic, ASCII punctuation and digits.
  static bool isLatinCodepoint(uint32_t cp);

  EpdFontFamily family() const;
  // The regular face alone: every style draws it, with no synthesized bold
  // or italic (the UI faces, src/BuiltinFonts.cpp).
  EpdFontFamily regularFamily() const;

  // Explicit invalidation: drop cached glyphs but retain allocations.
  // Render/prewarm scopes keep these bounded caches across page turns.
  void clearCache();

  // Heap-critical teardown (mirrors SdCardFont::releaseResidentCaches): free
  // every rebuildable cache — the byte arenas, glyph tables, and the lazy bold/
  // italic/bold-italic FreeType faces — keeping only the regular face live so
  // coverage() still answers without a reload. Everything faults back in on
  // demand. Driven by FontCacheManager::releaseSdFontCaches() before heap-hungry
  // transitions (WiFi + web server, image decode, dictionary, sleep).
  void releaseResidentCaches();

  // Explicit rebuild of the regular face; normal prewarm adds to each style.
  bool build(const char* utf8);
  bool addCoverage(const char* utf8, uint8_t styleMask = 0x01);

  // Layout's advance of `codepoint` in `face` (the EpdFont a family of this font resolved the style to:
  // EpdFontFamily::faceFor), 12.4 fixed point - the value the glyph that draws it carries (same FreeType load,
  // linearHoriAdvance) - without rasterizing it or putting
  // a bitmap in the glyph cache: a chapter's layout measures its whole text (a thousand and more CJK glyphs), and
  // caching all of them as bitmaps pushed the page on screen and the prewarmed next page out of the cache (SiFli,
  // 11-24: every turn after it re-rasterized the page). False when the main faces and the chain have no glyph for
  // it, FreeType cannot load it, or `face` is not one of this font's: the caller then measures through getGlyph()
  // as before (the replacement glyph).
  bool layoutAdvance(const EpdFont* face, uint32_t codepoint, uint16_t& advance12_4);

 private:
  // A borrowed source file (one per style role that the caller supplies).
  struct Source {
    bool present = false;
    bool streamed = false;
    const uint8_t* data = nullptr;  // resident form
    uint32_t len = 0;
    freeink::font::FtFont::ReadFn read = nullptr;  // streamed form
    void* ctx = nullptr;
    unsigned long fileSize = 0;
  };

  struct Face {
    TtfEpdFont* owner = nullptr;
    freeink::font::FtFont ft;
    // Another instance's FreeType face for this style (shareFacesFrom): the same source at another size.
    // FtFont takes the pixel size with every call, so one face serves every size. `lent`: this face is
    // shared out, so its owner keeps it open.
    freeink::font::FtFont* sharedFt = nullptr;
    bool lent = false;
    freeink::font::FtFont& fte() { return sharedFt ? *sharedFt : ft; }
    const freeink::font::FtFont& fte() const { return sharedFt ? *sharedFt : ft; }
    // Glyph bitmaps in fixed-size slabs (R-22, GlyphSlabArena.h): growing never needs one big free block
    // (a long-running SiFli board's PSRAM is in pieces; the same arena on every board).
    GlyphSlabArena bmp;
    size_t used = 0;  // bitmap bytes placed since the last flush (the f.cap ceiling counts these)
    size_t cap = 0;
    uint16_t maxGlyphs = 0;
    bool twoBit = true;
    bool fourBit = false;
    uint16_t sizePx = 0;
    uint8_t srcIndex = 0;     // which Source this face initializes from
    int weight = 400;         // design weight requested (wght axis / faux bold)
    bool wantItalic = false;  // request italic from the source (axis or oblique)
    bool inited = false;      // init attempted (lazy)
    bool ready = false;       // FreeType face live
    uint8_t initFailures = 0;  // consecutive failed initFace attempts (upstream 51e0baa2)
    // GSUB 'liga' resolution (fi fl ff ffi ffl), resolved once at initFace():
    // ligGid[i] is the raw glyph ID for U+FB00+i (0 = none), and ligPairs is
    // the EpdFont pair table (sorted by key) that routes applyLigatures() to
    // those presentation codepoints; faultGlyph() then rasterizes them by
    // glyph ID even when the face's cmap has no entry for them.
    uint32_t ligGid[5] = {0, 0, 0, 0, 0};
    EpdLigaturePair ligPairs[5] = {};
    uint8_t ligPairCount = 0;
    freeink::font::PsramVector<EpdGlyph> glyphs;
    freeink::font::PsramVector<uint32_t> cps;
    freeink::font::PsramVector<uint16_t> slot;
    // Kern pair cache ((left<<32)|right → 4.4 value), sorted by key. Kerning
    // resolves through FtFont (legacy 'kern' table, then the GPOS 'kern'
    // feature) once per pair, then serves from here — getKerning runs for
    // every adjacent glyph pair on every draw/measure pass.
    freeink::font::PsramVector<uint64_t> kernKeys;
    freeink::font::PsramVector<int8_t> kernVals;
    // layoutAdvance()'s cache (codepoint -> 12.4 advance, sorted by codepoint): metrics only, no bitmaps. Kept
    // when the glyph cache flushes or restarts; dropped with the size (load) or the chain (clearChain).
    freeink::font::PsramVector<uint32_t> advCps;
    freeink::font::PsramVector<uint16_t> advVals;
    EpdFontData data{};
    EpdFont font{&data};
  };

  struct Chain {
    Source sources[4];
    uint16_t scalePermille = 1000;
    bool latinFirst = false;
    bool regularOnly = false;
    bool used = false;
    uint32_t size26_6 = 0;
    // Per-style faces, built on the first glyph this slot serves. Heap-held
    // so an unused slot costs only these pointers.
    std::unique_ptr<freeink::font::FtFont> ft[4];
    bool inited[4] = {false, false, false, false};
  };
  // Where one codepoint renders from: a FreeType face, its glyph id there, and
  // the 26.6 ppem that face draws at.
  struct GlyphSource {
    freeink::font::FtFont* ft = nullptr;
    uint32_t gid = 0;
    uint32_t size26_6 = 0;
  };
  bool resolveGlyph(Face& f, uint32_t codepoint, GlyphSource& out);
  bool anyChainUsed() const;
  freeink::font::FtFont* chainFace(uint8_t slot, uint8_t style);
  void dropChainFace(Chain& c, uint8_t style);

  static const EpdGlyph* missThunk(void* ctx, uint32_t codepoint);
  static const uint8_t* bitmapThunk(void* ctx, const EpdGlyph* glyph);
  static bool coverageThunk(void* ctx, uint32_t codepoint);
  static int8_t kernThunk(void* ctx, uint32_t leftCp, uint32_t rightCp);

  void resolveFaces();             // map the 4 faces onto the configured sources
  void initFace(Face& f);          // lazy: create the FT face on first use
  void setupFace(Face& f);         // wire data handlers + metrics
  void resolveLigatures(Face& f);  // query GSUB once, build ligGid/ligPairs
  const EpdGlyph* faultGlyph(Face& f, uint32_t codepoint);
  int8_t faultKern(Face& f, uint32_t leftCp, uint32_t rightCp);
  static void flushFace(Face& f);

  Source sources_[4];      // indexed by Style role
  Face faces_[4];          // 0=regular 1=bold 2=italic 3=bold-italic
  Chain chain_[kMaxChain];
  uint32_t size26_6_ = 0;  // main sources' 26.6 ppem: pt @150DPI x scalePermille_, no whole-pixel rounding
  uint32_t baseSize26_6_ = 0;  // unscaled pt @150DPI (the em the line pitch is measured against)
  uint16_t scalePermille_ = 1000;
  uint16_t lineHeightPermille_ = 0;
  bool loaded_ = false;
  InkStyle inkStyle_{};
  uint8_t inkLut_[256] = {};  // coverage -> 4bpp ink for fourBit faces, from inkStyle_
  bool inkLutBuilt_ = false;
  void buildInkLut();
  freeink::font::FtFont::RenderOptions renderOptionsFor(const Face& f) const;
  // Set while a glyph fault runs MemoryManager::ensureFree(): the eviction
  // sink calls releaseResidentCaches() on every TTF font, and tearing down
  // the very faces mid-fault would be use-after-free.
  bool evictionLocked_ = false;
};

#endif  // CROSSPOINT_VECTOR_FONTS
