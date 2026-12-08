// Host test of the reader's 主题与设置 themes (src/activities/reader/ReaderThemes.h).
#include "activities/reader/ReaderThemes.h"

#include <cassert>
#include <cstdio>
#include <cstring>

namespace t = readerthemes;

namespace {
// The fields ReaderTextDraft has for a theme.
struct Draft {
  uint8_t fontPointSize = 16;
  uint8_t lineSpacing = 1;
  uint8_t screenMargin = 6;
  uint8_t paragraphIndentSpaces = 2;
  uint8_t paragraphSpacingLevel = 2;
  uint8_t textRuledLines = 0;
  char sdFontFamilyName[64] = "BoBo 宋体 基础版";
  uint8_t paragraphAlignment = 0;
  uint8_t characterSpacing = 2;
  uint8_t wordSpacing = 100;
  uint8_t boldText = 0;
  uint8_t focusChrome = 0;
  uint8_t theme = 0;
  uint8_t publisherFonts = 0;
};
// The family "ships" 12, 16, 20 and 24.
uint8_t snap(const Draft&, const uint8_t want) { return want < 14 ? 12 : want < 18 ? 16 : want < 22 ? 20 : 24; }
}  // namespace

int main() {
  // The presets leave the family, the size, 文字下划线 and 使用出版方字体 as they are.
  {
    Draft d;
    d.fontPointSize = 20;
    d.textRuledLines = 1;
    d.publisherFonts = 1;
    t::applyText(t::preset(t::Quiet), d, snap);
    assert(d.fontPointSize == 20 && d.textRuledLines == 1 && d.publisherFonts == 1);
    assert(strcmp(d.sdFontFamilyName, "BoBo 宋体 基础版") == 0);
    assert(d.lineSpacing == t::kWide && d.screenMargin == 18 && d.focusChrome == 1 && d.boldText == 0);
    assert(t::matchesText(t::preset(t::Quiet), d));
    assert(!t::matchesText(t::preset(t::Original), d));
    t::applyText(t::preset(t::Bold), d, snap);
    assert(d.boldText == 1 && d.lineSpacing == t::kNormal && d.screenMargin == 6 && d.focusChrome == 0);
    assert(t::matchesText(t::preset(t::Bold), d));
    d.screenMargin = 12;  // 自定义 changed it: 已修改
    assert(!t::matchesText(t::preset(t::Bold), d));
  }
  // Only 安静 touches the light; none touches night mode.
  assert(t::preset(t::Original).light == t::Tri::Keep && t::preset(t::Bold).light == t::Tri::Keep);
  assert(t::preset(t::Quiet).light == t::Tri::On && t::preset(t::Quiet).warmth > 50);
  for (int i = 0; i < t::kPresets; ++i) assert(t::preset(static_cast<t::Theme>(i)).night == t::Tri::Keep);

  // A slot captures everything and gives it back, the size snapped into the family.
  {
    Draft d;
    snprintf(d.sdFontFamilyName, sizeof(d.sdFontFamilyName), "%s", "霞鹜文楷");
    d.fontPointSize = 21;
    d.textRuledLines = 1;
    d.lineSpacing = 3;
    d.characterSpacing = 3;
    t::Slot slots[t::kSlots];
    t::captureText(d, slots[1].look);
    slots[1].defined = true;
    Draft e;
    t::applyText(t::lookOf(t::Slot2, slots), e, snap);
    assert(strcmp(e.sdFontFamilyName, "霞鹜文楷") == 0 && e.fontPointSize == 20 && e.textRuledLines == 1);
    assert(e.lineSpacing == 3 && e.characterSpacing == 3);
    // An empty slot is 原始.
    Draft f;
    f.boldText = 1;
    t::applyText(t::lookOf(t::Slot1, slots), f, snap);
    assert(f.boldText == 0 && t::matchesText(t::preset(t::Original), f));
  }

  // Light / night: saved once when a theme first takes them over, given back when one keeps them.
  assert(t::step(false, t::Tri::On) == t::Step::SaveAndSet);
  assert(t::step(true, t::Tri::Off) == t::Step::Set);
  assert(t::step(true, t::Tri::Keep) == t::Step::Restore);
  assert(t::step(false, t::Tri::Keep) == t::Step::Nothing);

  assert(t::isSlot(t::Slot1) && t::isSlot(t::Slot3) && !t::isSlot(t::Bold) && t::slotOf(t::Slot3) == 2);
  assert(t::clampTheme(9) == t::Original && t::clampTri(2) == t::Tri::Off && t::clampTri(7) == t::Tri::Keep);
  std::printf("reader themes: ok\n");
  return 0;
}
