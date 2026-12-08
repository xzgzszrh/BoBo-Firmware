#include "WeReadTextActivity.h"

#include <I18n.h>

#include "HapticFeedback.h"
#include "components/UITheme.h"
#include "components/UiDensity.h"
#include "components/WeReadTypography.h"
#include "fontIds.h"

namespace {
constexpr int kSide = ui::px(24);
// Bottom band: tap the left half for the previous page, the right half for the next.
constexpr int kPagerHeight = ui::px(64);
}  // namespace

void WeReadTextActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return;
  }
  int x = 0, y = 0, step = 0;
  const bool touchPage = mappedInput.wasScreenTapped(x, y) && y >= renderer.getScreenHeight() - kPagerHeight;
  if (touchPage) step = x < renderer.getScreenWidth() / 2 ? -1 : 1;
  if (mappedInput.wasReleased(MappedInputManager::Button::Down) ||
      mappedInput.wasReleased(MappedInputManager::Button::Right))
    step = 1;
  if (mappedInput.wasReleased(MappedInputManager::Button::Up) ||
      mappedInput.wasReleased(MappedInputManager::Button::Left))
    step = -1;
  if (step) {
    const int previousPage = page_;
    page_ = std::clamp(page_ + step, 0, std::max(0, (static_cast<int>(lines_.size()) + rows_ - 1) / rows_ - 1));
    if (touchPage && page_ != previousPage) haptic_feedback::touchAction();
    requestUpdate();
  }
}
void WeReadTextActivity::render(RenderLock&&) {
  const int w = renderer.getScreenWidth(), h = renderer.getScreenHeight();
  const auto& m = UITheme::getInstance().getMetrics();
  if (width_ != w) {
    width_ = w;
    lines_ = wrapReadingText(renderer, UI_10_FONT_ID, text_, w - kSide * 2, 512);
  }
  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, m.topPadding, w, m.headerHeight}, title_.c_str(), nullptr, true);
  const int top = m.topPadding + m.headerHeight + ui::px(16), lineH = renderer.getLineHeight(UI_10_FONT_ID) + ui::px(5);
  rows_ = std::max(1, (h - top - kPagerHeight) / lineH);
  for (int i = 0; i < rows_ && page_ * rows_ + i < static_cast<int>(lines_.size()); ++i)
    renderer.drawText(UI_10_FONT_ID, kSide, top + i * lineH, lines_[page_ * rows_ + i].c_str());
  char page[40];
  snprintf(page, sizeof(page), "<    %d / %d    >", page_ + 1,
           std::max(1, (static_cast<int>(lines_.size()) + rows_ - 1) / rows_));
  renderer.drawCenteredText(SMALL_FONT_ID,
                            h - kPagerHeight + (kPagerHeight - renderer.getLineHeight(SMALL_FONT_ID)) / 2, page);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
