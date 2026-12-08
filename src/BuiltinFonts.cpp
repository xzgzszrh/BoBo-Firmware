#include "BuiltinFonts.h"

#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <HalBuiltinFont.h>
#include <bobo/log.h>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <Memory.h>
#include <TtfEpdFont.h>
#include <VectorFontSupport.h>
#if FREEINK_DEVICE_METALIO_EINK4PLUS
#include <builtinFonts/bobo_digits_27.h>
#include <builtinFonts/bobo_digits_32.h>
#else
#include <builtinFonts/bobo_digits_19.h>
#include <builtinFonts/bobo_digits_23.h>
#endif

#include <iterator>
#include <memory>

#include "components/UiDensity.h"
#include "fontIds.h"

#if !CROSSPOINT_VECTOR_FONTS
#error "UI text renders from the embedded TrueType system font through TtfEpdFont, which needs a PSRAM board"
#endif

// UI text renders from the system font built into the firmware (HalBuiltinFont:
// BoBo 宋体, TrueType) through TtfEpdFont: glyphs are rasterized on first use
// into per-size PSRAM caches, 2-bit like the bitmap faces this replaced, so the
// 1-bit UI frame still inks them at 50% coverage. Only the big numerals stay
// pre-rendered. Reader fonts come from the cloud font library onto the SD
// card, with the system font as their last fallback.
//
// UI roles keep their historical IDs (SMALL / UI_10 / UI_12): 8 / 10 / 12 pt on
// the S3 screens and 10 / 12 / 15 pt with 112% glyph scaling on the Plus.
// CJK_UI_* name the same faces and are registered as the UI fonts' per-glyph
// fallbacks, which keeps GfxRenderer drawing a traditional character the font
// lacks as its simplified form (bobo_t2s.h).
// The thin digits faces (DIGITS_STAT / DIGITS_DATE) are 19 / 23 pt (~40 / 48 px
// em) on the S3 screens and 27 / 32 pt on the Plus.
namespace {
struct UiFace {
  int fontId;
  int aliasId;
  uint8_t pointSize;
  uint32_t cacheBytes;  // ceiling of the PSRAM glyph arena, which grows on demand
  uint16_t maxGlyphs;
};

#if FREEINK_DEVICE_METALIO_EINK4PLUS
constexpr UiFace kUiFaces[] = {
    {SMALL_FONT_ID, CJK_UI_8_FONT_ID, 10, 128 * 1024, 768},
    {UI_10_FONT_ID, CJK_UI_10_FONT_ID, 12, 192 * 1024, 1024},
    {UI_12_FONT_ID, CJK_UI_12_FONT_ID, 15, 192 * 1024, 768},
};
#define BOBO_DIGITS_STAT bobo_digits_27
#define BOBO_DIGITS_DATE bobo_digits_32
#elif defined(BOBO_LITE) && BOBO_LITE
// No PSRAM: the arenas live in internal DRAM, next to the framebuffer, the
// reader's section build and Wi-Fi. A UI page uses a few hundred glyphs; past
// the ceiling the arena restarts within it (TtfEpdFont), it does not grow.
// Measured on the E39P1 (11-25): about 59 KB of heap is left once the fonts are set
// up, and 16/24/16 KB arenas starved FreeType's own glyph loading (FT error 0x40,
// blank text) - so 8/12/8 KB: a page redraw may re-rasterize some glyphs.
constexpr UiFace kUiFaces[] = {
    {SMALL_FONT_ID, CJK_UI_8_FONT_ID, 8, 8 * 1024, 128},
    {UI_10_FONT_ID, CJK_UI_10_FONT_ID, 10, 12 * 1024, 160},
    {UI_12_FONT_ID, CJK_UI_12_FONT_ID, 12, 8 * 1024, 96},
};
#define BOBO_DIGITS_STAT bobo_digits_19
#define BOBO_DIGITS_DATE bobo_digits_23
#else
constexpr UiFace kUiFaces[] = {
    {SMALL_FONT_ID, CJK_UI_8_FONT_ID, 8, 96 * 1024, 768},
    {UI_10_FONT_ID, CJK_UI_10_FONT_ID, 10, 128 * 1024, 1024},
    {UI_12_FONT_ID, CJK_UI_12_FONT_ID, 12, 128 * 1024, 768},
};
#define BOBO_DIGITS_STAT bobo_digits_19
#define BOBO_DIGITS_DATE bobo_digits_23
#endif

// Live for the whole run: the renderer keeps their families and font pointers.
std::unique_ptr<TtfEpdFont> uiFonts[std::size(kUiFaces)];
}  // namespace

// Digits-only BoBo 宋体. Bold is the same
// face: numeral hierarchy comes from size, not weight.
EpdFont digitsDateRegularFont(&BOBO_DIGITS_DATE);
EpdFont digitsDateBoldFont(&BOBO_DIGITS_DATE);
EpdFontFamily digitsDateFontFamily(&digitsDateRegularFont, &digitsDateBoldFont);

EpdFont digitsStatRegularFont(&BOBO_DIGITS_STAT);
EpdFont digitsStatBoldFont(&BOBO_DIGITS_STAT);
EpdFontFamily digitsStatFontFamily(&digitsStatRegularFont, &digitsStatBoldFont);

void registerBuiltinFonts(GfxRenderer& renderer) {
  for (size_t i = 0; i < std::size(kUiFaces); ++i) {
    const UiFace& face = kUiFaces[i];
    auto font = makeUniqueNoThrow<TtfEpdFont>();
    if (!font) {
      LOG_ERR("FONT", "OOM: UI face %u pt", static_cast<unsigned>(face.pointSize));
      continue;
    }
    font->addResidentSource(TtfEpdFont::Regular, HalBuiltinFont::data(), HalBuiltinFont::size());
    if constexpr (ui::kLargeScreen) font->setLayout(ui::kPlusScalePermille, 0);
#if defined(BOBO_LITE) && BOBO_LITE
    // BoBoLite (no PSRAM): every UI size rasterizes through the first size's FreeType face. One face per
    // size held about 17 KB of internal RAM each on the E39P1 (FreeType's own allocations), and the home
    // screen then ran FreeType out of memory (FT error 0x40, blank text).
    if (i > 0 && uiFonts[0]) font->shareFacesFrom(*uiFonts[0]);
#endif
    if (!font->load(face.pointSize, /*twoBit=*/true, face.cacheBytes, face.maxGlyphs)) {
      LOG_ERR("FONT", "System font failed to load at %u pt", static_cast<unsigned>(face.pointSize));
      continue;
    }
    // The regular face serves every style, as the bitmap faces did: UI
    // hierarchy comes from size, and a synthesized bold would thicken strokes.
    const EpdFontFamily family = font->regularFamily();
    renderer.insertFont(face.fontId, family);
    renderer.registerTtfFont(face.fontId, font.get());
    renderer.insertFont(face.aliasId, family);
    renderer.registerTtfFont(face.aliasId, font.get());
    renderer.setFallbackFont(face.fontId, face.aliasId);
    uiFonts[i] = std::move(font);
  }
  renderer.insertFont(DIGITS_DATE_FONT_ID, digitsDateFontFamily);
  renderer.insertFont(DIGITS_STAT_FONT_ID, digitsStatFontFamily);
}

TtfEpdFont* builtinUiFont(const int fontId) {
  for (size_t i = 0; i < std::size(kUiFaces); ++i)
    if (kUiFaces[i].fontId == fontId) return uiFonts[i].get();
  return nullptr;
}

void setUiSystemFallback(const UiFallbackRead read, void* ctx, const unsigned long fileSize) {
  for (auto& font : uiFonts) {
    if (!font) continue;
    // Chain slot 0 (the UI faces have no other chain). Same design and metrics as
    // the base, so it uses the same scale. The face is built on the first miss.
    // Detaching (callers hold the RenderLock) clears and flushes; attaching only adds
    // the slot, so a paint in progress never loses a cached glyph.
    if (!read || fileSize == 0) {
      font->clearChain();
      continue;
    }
    font->addChainStreamSource(0, TtfEpdFont::Regular, read, ctx, fileSize);
    font->setChainSlot(0, ui::pick(1000, ui::kPlusScalePermille), /*latinFirst=*/false, /*regularOnly=*/true);
  }
}
