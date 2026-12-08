#include "LanguagePickerUi.h"

#include <GfxRenderer.h>

#include <algorithm>

#include "components/PlannerUi.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "fontIds.h"

namespace langui {
namespace {

namespace chrome = ui::chrome;

constexpr Language kLanguages[kCount] = {Language::ZH_CN, Language::ZH_TW, Language::EN};
// Each row's second line, in that row's own language: not translations.
constexpr const char* kGreetings[kCount] = {"欢迎使用 BoBo", "歡迎使用 BoBo", "Welcome to BoBo"};
constexpr int kRowH = ui::px(84);
constexpr int kPadX = ui::px(22);
constexpr int kRadioD = ui::px(26);
constexpr int kRadioDot = ui::px(10);

}  // namespace

Language at(const int index) { return kLanguages[std::clamp(index, 0, kCount - 1)]; }

int indexOf(const Language language) {
  for (int i = 0; i < kCount; ++i)
    if (kLanguages[i] == language) return i;
  return -1;
}

int rowHeight() { return kRowH; }

void draw(const GfxRenderer& r, const Rect& area, const int selected, Rect* rows) {
  chrome::card(r, Rect{area.x, area.y, area.width, kRowH * kCount});
  const int nameH = r.getLineHeight(UI_12_FONT_ID);
  const int subH = r.getLineHeight(SMALL_FONT_ID);
  const int gap = ui::px(4);
  for (int i = 0; i < kCount; ++i) {
    const Rect row{area.x, area.y + i * kRowH, area.width, kRowH};
    if (rows) rows[i] = row;
    if (i > 0) chrome::rule(r, row.x + kPadX, row.y, row.width - 2 * kPadX);
    const int radioX = row.x + row.width - kPadX - kRadioD;
    const int radioY = row.y + (kRowH - kRadioD) / 2;
    if (i == selected) {
      chrome::fillCircle(r, radioX, radioY, kRadioD);
      chrome::fillCircle(r, radioX + (kRadioD - kRadioDot) / 2, radioY + (kRadioD - kRadioDot) / 2, kRadioDot, false);
    } else {
      chrome::strokeCircle(r, radioX, radioY, kRadioD);
    }
    const int textX = row.x + kPadX;
    const int textW = radioX - ui::px(12) - textX;
    const int top = row.y + (kRowH - nameH - gap - subH) / 2;
    plannerui::line(r, UI_12_FONT_ID, textX, top, textW, I18N.getLanguageName(kLanguages[i]));
    plannerui::line(r, SMALL_FONT_ID, textX, top + nameH + gap, textW, kGreetings[i]);
  }
}

}  // namespace langui
