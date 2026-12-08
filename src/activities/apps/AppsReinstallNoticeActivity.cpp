#include "AppsReinstallNoticeActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>
#include <bobo/log.h>
#include <utility>
#include <Memory.h>

#include <algorithm>
#include <string>

#include "AppStoreActivity.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include "util/DataDirMigration.h"

namespace {
constexpr int kHeadlineLines = 3;
}  // namespace

AppsReinstallNoticeActivity::AppsReinstallNoticeActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("AppsReinstallNotice", renderer, mappedInput) {}

void AppsReinstallNoticeActivity::tick(GfxRenderer& renderer, MappedInputManager& mappedInput) {
  static bool shown = false;  // once a start; an unanswered notice is still on the card next time
  if (shown || !datadir::noticePending() || !activityManager.canShowSystemPrompt()) return;
  auto notice = makeUniqueNoThrow<AppsReinstallNoticeActivity>(renderer, mappedInput);
  if (!notice) return;
  shown = true;
  LOG_INF("APPS", "Apps reinstall notice");
  activityManager.pushActivity(std::move(notice));
}

void AppsReinstallNoticeActivity::onEnter() {
  Activity::onEnter();
  std::string text = tr(STR_APPS_REINSTALL_LIST);
  for (const auto& app : datadir::noticeApps()) {
    const std::string& label =
        !app.nameEn.empty() && !I18N.isChinese() ? app.nameEn : (!app.name.empty() ? app.name : app.id);
    text += "\n\xC2\xB7 ";  // U+00B7 middle dot
    text += label;
  }
  list.setText(text);
  selected.store(ACTION_STORE);
  requestUpdate();
}

void AppsReinstallNoticeActivity::activate(const int action) {
  datadir::dismissNotice();
  if (action == ACTION_STORE) {
    auto store = makeUniqueNoThrow<AppStoreActivity>(renderer, mappedInput);
    if (store) {
      // The notice stays underneath and closes itself when the store does.
      startActivityForResult(std::move(store), [](const ActivityResult&) { Activity::finish(); });
      return;
    }
    LOG_ERR("APPS", "OOM: AppStoreActivity");
  }
  finish();
}

AppsReinstallNoticeActivity::Layout AppsReinstallNoticeActivity::layout() const {
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  const int side = m.contentSidePadding;
  const int top = m.topPadding + m.headerHeight + ui::pick(14, 18);
  const int bottom = h - m.buttonHintsHeight - ui::pick(14, 18);
  const int btnH = ui::pick(52, 64);
  const int gap = ui::pick(10, 12);
  const int lh12 = renderer.getLineHeight(UI_12_FONT_ID);
  const int lh10 = renderer.getLineHeight(UI_10_FONT_ID);

  Layout out;
  out.headlineY = top;
  int y = bottom - btnH * ACTION_COUNT - gap * (ACTION_COUNT - 1);
  for (int i = 0; i < ACTION_COUNT; i++) {
    out.buttons[i] = Rect{side, y, w - side * 2, btnH};
    y += btnH + gap;
  }
  const int bodyTop = top + lh12 * kHeadlineLines + ui::pick(14, 18);
  const int bodyBottom = out.buttons[0].y - ui::pick(16, 20);
  out.body = Rect{side, bodyTop, w - side * 2, std::max(lh10, bodyBottom - bodyTop)};
  return out;
}

void AppsReinstallNoticeActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    activate(ACTION_DISMISS);
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    activate(selected.load());
    return;
  }
  int x = 0;
  int y = 0;
  if (mappedInput.wasScreenTapped(x, y)) {
    const auto l = layout();
    for (int i = 0; i < ACTION_COUNT; i++) {
      if (UpdateNotesView::contains(l.buttons[i], x, y)) {
        haptic_feedback::touchAction();
        selected.store(i);
        activate(i);
        return;
      }
    }
    if (UpdateNotesView::contains(l.body, x, y)) {
      const bool moved = y < l.body.y + l.body.height / 2 ? list.previousPage() : list.nextPage();
      if (moved) {
        haptic_feedback::touchAction();
        requestUpdate();
      }
    }
    return;
  }
  buttonNavigator.onNext([this] {
    selected.store((selected.load() + 1) % ACTION_COUNT);
    requestUpdate();
  });
  buttonNavigator.onPrevious([this] {
    selected.store((selected.load() + ACTION_COUNT - 1) % ACTION_COUNT);
    requestUpdate();
  });
}

void AppsReinstallNoticeActivity::render(RenderLock&&) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int side = m.contentSidePadding;
  const int lh12 = renderer.getLineHeight(UI_12_FONT_ID);
  const auto l = layout();

  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, m.topPadding, w, m.headerHeight}, tr(STR_APPS_REINSTALL_TITLE));

  int y = l.headlineY;
  for (const auto& line : renderer.wrappedText(UI_12_FONT_ID, tr(STR_APPS_REINSTALL_HEADLINE), w - side * 2,
                                               kHeadlineLines, EpdFontFamily::BOLD)) {
    renderer.drawText(UI_12_FONT_ID, side, y, line.c_str(), true, EpdFontFamily::BOLD);
    y += lh12;
  }
  const int ruleY = l.body.y - ui::pick(8, 10);
  renderer.drawLine(side, ruleY, w - side, ruleY);
  list.draw(renderer, l.body, nullptr);

  static constexpr StrId kLabels[ACTION_COUNT] = {StrId::STR_APPS_REINSTALL_OPEN_STORE,
                                                  StrId::STR_APPS_REINSTALL_DISMISS};
  const int focus = selected.load();
  for (int i = 0; i < ACTION_COUNT; i++) {
    UpdateNotesView::drawButton(renderer, l.buttons[i], I18N.get(kLabels[i]), i == focus);
  }

  const auto labels =
      mappedInput.mapLabels(tr(STR_APPS_REINSTALL_DISMISS), tr(STR_SELECT), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer();
}
