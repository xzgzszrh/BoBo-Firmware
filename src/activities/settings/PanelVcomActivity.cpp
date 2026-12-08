#include "PanelVcomActivity.h"

#if FREEINK_DEVICE_METALIO_EINK4PLUS
#include <HalDisplay.h>
#include <I18n.h>
#include <bobo/log.h>
#include <cstdint>
#include <Memory.h>

#include <cstdio>

#include "CrossPointSettings.h"
#include "components/PlannerUi.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "fontIds.h"
#include "util/PanelBlackDepth.h"

void PanelVcomActivity::onEnter() {
  Activity::onEnter();
  requestUpdate();
}

// As the vendor firmware: the choice is saved at once and the next frame is a full
// refresh at the new voltage (its refresh task sets profile_full after a depth change).
void PanelVcomActivity::choose(const uint8_t depth) {
  if (depth >= panelvcom::kDepthCount) return;  // the five levels only
  bool changed = false;
  {
    RenderLock lock(*this);
    const bool same = depth == SETTINGS.panelBlackDepth && depth == panelvcom::activeDepth();
    unavailable_ = !same && !panelvcom::apply(depth);
    changed = !same && !unavailable_;
    if (changed) {
      SETTINGS.panelBlackDepth = depth;
      fullNext_ = true;
    }
  }
  if (changed) {
    SETTINGS.saveToFile();
    LOG_INF("VCOM", "black depth %u (-%d mV)", static_cast<unsigned>(depth), panelvcom::depthMv(depth));
  }
  requestUpdate();
}

void PanelVcomActivity::loop() {
  using Button = MappedInputManager::Button;
  if (mappedInput.wasReleased(Button::Back)) {
    if (!page_) {
      finish();
      return;
    }
    {
      RenderLock lock(*this);
      page_ = 0;
    }
    requestUpdate();
    return;
  }
  int x = 0, y = 0;
  const bool tapped = mappedInput.wasScreenTapped(x, y);
  if (page_) {
    if (!tapped && !mappedInput.wasReleased(Button::Confirm) && !mappedInput.wasPressed(Button::NavNext) &&
        !mappedInput.wasPressed(Button::NavPrevious))
      return;
    {
      RenderLock lock(*this);
      page_ = 3 - page_;
    }
    requestUpdate();
    return;
  }
  // Keys: previous / next step through the five levels (no wrap).
  if (mappedInput.wasPressed(Button::NavNext) || mappedInput.wasPressed(Button::NavPrevious)) {
    const int step = mappedInput.wasPressed(Button::NavNext) ? 1 : -1;
    const int next = static_cast<int>(SETTINGS.panelBlackDepth) + step;
    if (next >= 0 && next < panelvcom::kDepthCount) choose(static_cast<uint8_t>(next));
    return;
  }
  if (!tapped) return;
  Action action = Count;
  {
    RenderLock lock(*this);
    for (int i = 0; i < Count; ++i) {
      const Rect& b = buttons_[i];
      if (b.width > 0 && x >= b.x && x < b.x + b.width && y >= b.y && y < b.y + b.height)
        action = static_cast<Action>(i);
    }
  }
  if (action < panelvcom::kDepthCount) {
    choose(static_cast<uint8_t>(action));
  } else if (action == Reset) {
    choose(0);
  } else if (action == Test) {
    {
      RenderLock lock(*this);
      page_ = 1;
    }
    requestUpdate();
  }
}

void PanelVcomActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth(), h = renderer.getScreenHeight();
  const int side = m.contentSidePadding, cw = w - 2 * side;
  GUI.drawHeader(renderer, Rect{0, m.topPadding, w, m.headerHeight}, tr(STR_VCOM_TITLE), nullptr, true);
  int y = m.topPadding + m.headerHeight + ui::px(16);
  const int lineH = renderer.getLineHeight(SMALL_FONT_ID);
  const uint8_t depth = SETTINGS.panelBlackDepth < panelvcom::kDepthCount ? SETTINGS.panelBlackDepth : 0;
  static_assert(Reset == panelvcom::kDepthCount, "one button per level, then Reset and Test");
  char names[panelvcom::kDepthCount][16];
  for (int i = 0; i < panelvcom::kDepthCount; ++i) {
    const int mv = panelvcom::depthMv(static_cast<uint8_t>(i));
    snprintf(names[i], sizeof(names[i]), tr(STR_VCOM_LEVEL_FMT), mv / 1000, (mv % 1000) / 100);
  }
  for (auto& b : buttons_) b = Rect{};
  if (page_) {
    renderer.drawCenteredText(UI_12_FONT_ID, y, names[depth]);
    y += renderer.getLineHeight(UI_12_FONT_ID) + ui::px(12);
    y += plannerui::wrapped(renderer, SMALL_FONT_ID, side, y, cw, tr(STR_VCOM_TEST_HINT), 4) + ui::px(20);
    renderer.drawCenteredText(UI_12_FONT_ID, y, page_ == 1 ? "A" : "B");
    // A drives the bottom band black; B leaves that band white and blackens one
    // in the middle instead: turning A -> B shows how cleanly black is erased.
    renderer.fillRect(side, page_ == 1 ? h - h / 8 : h / 2, cw, h / 8, true);
  } else {
    y += plannerui::wrapped(renderer, SMALL_FONT_ID, side, y, cw, tr(STR_VCOM_HINT), 6) + ui::px(16);
    // 1.2 V .. 1.6 V in one row, the current one solid.
    const int gap = ui::px(8);
    const int bw = (cw - (panelvcom::kDepthCount - 1) * gap) / panelvcom::kDepthCount, bh = ui::px(56);
    for (int i = 0; i < panelvcom::kDepthCount; ++i) {
      buttons_[i] = Rect{side + i * (bw + gap), y, bw, bh};
      ui::chrome::pill(renderer, buttons_[i], UI_12_FONT_ID, names[i], i == depth);
    }
    y += bh + ui::px(14);
    if (depth != 0) {
      y += plannerui::wrapped(renderer, SMALL_FONT_ID, side, y, cw, tr(STR_VCOM_WARN), 4) + ui::px(8);
    }
    if (unavailable_) {
      renderer.drawCenteredText(SMALL_FONT_ID, y, tr(STR_VCOM_UNAVAILABLE));
      y += lineH + ui::px(8);
    }
    y += ui::px(8);
    if (depth != 0) {
      buttons_[Reset] = Rect{side, y, cw, ui::px(50)};
      ui::chrome::pill(renderer, buttons_[Reset], UI_10_FONT_ID, tr(STR_VCOM_RESET), false);
      y += buttons_[Reset].height + ui::px(12);
    }
    buttons_[Test] = Rect{side, y, cw, ui::px(50)};
    ui::chrome::pill(renderer, buttons_[Test], UI_10_FONT_ID, tr(STR_VCOM_TEST), false);
  }
  const bool full = fullNext_;
  fullNext_ = false;
  renderer.displayBuffer(full ? HalDisplay::FULL_REFRESH : HalDisplay::FAST_REFRESH);
}
#endif
