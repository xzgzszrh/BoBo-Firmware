#include "BoBoTitleFont.h"

#include <GfxRenderer.h>
#include <HalBuiltinFont.h>
#include <Memory.h>
#include <VectorFontSupport.h>
#include <bobo/log.h>
#if CROSSPOINT_VECTOR_FONTS
#include <TtfEpdFont.h>
#endif

#include <memory>
#include <utility>

#include "BuiltinFonts.h"
#include "components/UiDensity.h"
#include "fontIds.h"

namespace boboread {
namespace {
#if CROSSPOINT_VECTOR_FONTS && !(defined(BOBO_LITE) && BOBO_LITE)
// Renderer id "BBT" + 1: fixed, non-zero, outside the generated font-id hashes.
constexpr int kTitleId = 0x42425401;
constexpr uint8_t kTitlePt = ui::pick(17, 23);
std::unique_ptr<TtfEpdFont> s_title;
bool s_tried = false;
#endif
}  // namespace

void attachTitleFont(GfxRenderer& renderer) {
#if CROSSPOINT_VECTOR_FONTS && !(defined(BOBO_LITE) && BOBO_LITE)
  if (s_title || s_tried) return;
  s_tried = true;
  TtfEpdFont* owner = builtinUiFont(UI_12_FONT_ID);
  if (!owner || !HalBuiltinFont::data()) return;
  auto font = makeUniqueNoThrow<TtfEpdFont>();
  if (!font) return;
  font->addResidentSource(TtfEpdFont::Regular, HalBuiltinFont::data(), HalBuiltinFont::size());
  font->shareFacesFrom(*owner);
  // A title page shows a handful of characters: a small arena.
  if (!font->load(kTitlePt, /*twoBit=*/true, 16 * 1024, 64)) {
    LOG_ERR("BOBOREAD", "Title face %upt did not load", static_cast<unsigned>(kTitlePt));
    return;
  }
  renderer.insertFont(kTitleId, font->regularFamily());
  renderer.registerTtfFont(kTitleId, font.get());
  s_title = std::move(font);
#else
  (void)renderer;
#endif
}

void releaseTitleFont(GfxRenderer& renderer) {
#if CROSSPOINT_VECTOR_FONTS && !(defined(BOBO_LITE) && BOBO_LITE)
  if (s_title) {
    renderer.unregisterTtfFont(kTitleId);
    renderer.removeFont(kTitleId);
    s_title.reset();
  }
  s_tried = false;
#else
  (void)renderer;
#endif
}

int titleFont() {
#if CROSSPOINT_VECTOR_FONTS && !(defined(BOBO_LITE) && BOBO_LITE)
  return s_title ? kTitleId : UI_12_FONT_ID;
#else
  return UI_12_FONT_ID;
#endif
}

}  // namespace boboread
