#include "LanguageSelectActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>

#include <algorithm>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "components/UiDensity.h"
#include "fontIds.h"

namespace {

bool hit(const Rect& r, const int x, const int y) {
  return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}

}  // namespace

void LanguageSelectActivity::onEnter() {
  Activity::onEnter();
  requestUpdate();
}

void LanguageSelectActivity::choose(const int index) {
  const Language language = langui::at(index);
  if (I18N.getLanguage() == language) return;
  {
    // The page in front (this one, then the settings) changes language at once.
    RenderLock lock(*this);
    I18N.setLanguage(language);
  }
  SETTINGS.language = static_cast<uint8_t>(language);
  SETTINGS.saveToFile();
}

void LanguageSelectActivity::loop() {
  using Button = MappedInputManager::Button;
  // Back: the key, the header's back arrow (HeaderBackTapTarget) or the edge swipe.
  if (mappedInput.wasReleased(Button::Back) || mappedInput.wasReleased(Button::Confirm)) {
    finish();
    return;
  }
  int x = 0;
  int y = 0;
  if (mappedInput.wasScreenTapped(x, y)) {
    Rect rows[langui::kCount];
    {
      RenderLock lock(*this);
      std::copy(std::begin(rows_), std::end(rows_), std::begin(rows));
    }
    for (int i = 0; i < langui::kCount; ++i) {
      if (!hit(rows[i], x, y)) continue;
      choose(i);
      finish();
      return;
    }
    return;
  }
  const int delta = mappedInput.wasPressed(Button::NavPrevious) ? -1 : mappedInput.wasPressed(Button::NavNext) ? 1 : 0;
  if (delta) {
    const int current = std::max(0, langui::indexOf(I18N.getLanguage()));
    choose(std::clamp(current + delta, 0, langui::kCount - 1));
    requestUpdate();
  }
}

void LanguageSelectActivity::render(RenderLock&&) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, m.topPadding, w, m.headerHeight}, tr(STR_LANGUAGE), nullptr, true);
  int y = m.topPadding + m.headerHeight + ui::px(20);
  // The prompt in all three languages: readable whichever one is set now.
  renderer.drawCenteredText(SMALL_FONT_ID, y, tr(STR_GUIDE_LANGUAGE_PROMPT));
  y += renderer.getLineHeight(SMALL_FONT_ID) + ui::px(20);
  const Rect area{ui::px(24), y, w - ui::px(48), langui::kCount * langui::rowHeight()};
  langui::draw(renderer, area, langui::indexOf(I18N.getLanguage()), rows_);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
