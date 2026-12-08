#include "UpdatePromptActivity.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <GfxRenderer.h>
#include <I18n.h>
#include <Memory.h>
#include <bobo/net_wifi.h>

#include <algorithm>

#include "CrossPointSettings.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include <bobo/net.h>
#include "OtaUpdateActivity.h"
#include "components/UITheme.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include "network/BoBoCloud.h"
#include <bobo/time.h>
namespace {
// status() takes a mutex and copies a few strings; no need to do it every pass.
constexpr uint32_t kPollIntervalMs = 2000;
}  // namespace

UpdatePromptActivity::UpdatePromptActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                           std::string version, const int build)
    : Activity("UpdatePrompt", renderer, mappedInput), version(std::move(version)), build(build) {}

void UpdatePromptActivity::tick(GfxRenderer& renderer, MappedInputManager& mappedInput) {
  static uint32_t lastPollMs = 0;
  static int promptedBuild = 0;  // shown (or dismissed with "Later") this boot
  if (!SETTINGS.autoCheckUpdates) return;
  const uint32_t now = bobo::time::millis();
  if (now - lastPollMs < kPollIntervalMs) return;
  lastPollMs = now;

  const auto st = bobocloud::status();
  if (!st.updateAvailable || st.updateBuild <= bobocloud::firmwareBuild()) return;
  if (st.updateBuild == promptedBuild || static_cast<uint32_t>(st.updateBuild) == SETTINGS.skippedUpdateBuild) return;
  if (!activityManager.canShowSystemPrompt()) return;

  auto prompt = makeUniqueNoThrow<UpdatePromptActivity>(renderer, mappedInput, st.updateVersion, st.updateBuild);
  if (!prompt) return;
  promptedBuild = st.updateBuild;
  LOG_INF("OTA", "New version prompt: %s (%d)", st.updateVersion.c_str(), st.updateBuild);
  activityManager.pushActivity(std::move(prompt));
}

void UpdatePromptActivity::onEnter() {
  Activity::onEnter();
  selected.store(ACTION_UPDATE);
  requestUpdate();
}

void UpdatePromptActivity::fetchNotes() {
  fetchPending = false;
  if (!bobo::net::online()) {
    {
      RenderLock lock(*this);
      fetching = false;
    }
    requestUpdate();
    return;
  }
  // Blocking; the prompt is already on screen (onEnter's render) with a
  // "loading release notes" line in the notes area.
  bobocloud::UpdateInfo info;
  const int found = bobocloud::checkUpdate(info);
  if (found == 0) {
    // The server withdrew it since the check-in; nothing to offer.
    LOG_INF("OTA", "Prompted update no longer offered");
    finish();
    return;
  }
  {
    RenderLock lock(*this);
    if (found > 0) {
      version = info.version;
      build = info.build;
      title = info.title;
      notes.setText(info.notes);
    }
    fetching = false;
  }
  requestUpdate();
}

void UpdatePromptActivity::activate(const int action) {
  switch (action) {
    case ACTION_UPDATE: {
      auto page = makeUniqueNoThrow<OtaUpdateActivity>(renderer, mappedInput, OtaUpdateActivity::Entry::Update);
      if (!page) {
        LOG_ERR("OTA", "OOM: OtaUpdateActivity");
        finish();
        return;
      }
      // The prompt stays underneath and closes itself when the update page does.
      startActivityForResult(std::move(page), [](const ActivityResult&) { Activity::finish(); });
      return;
    }
    case ACTION_SKIP:
      SETTINGS.skippedUpdateBuild = static_cast<uint32_t>(build);
      SETTINGS.saveToFile();
      LOG_INF("OTA", "Skipping build %d", build);
      finish();
      return;
    case ACTION_LATER:
    default:
      finish();
      return;
  }
}

UpdatePromptActivity::Layout UpdatePromptActivity::layout() const {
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
  int y = bottom - btnH * ACTION_COUNT - gap * (ACTION_COUNT - 1);
  for (int i = 0; i < ACTION_COUNT; i++) {
    out.buttons[i] = Rect{side, y, w - side * 2, btnH};
    y += btnH + gap;
  }
  const int bodyTop = top + lh12 + ui::pick(8, 10) + lh10 * 2 + ui::pick(14, 18);
  const int bodyBottom = out.buttons[0].y - ui::pick(16, 20);
  out.body = Rect{side, bodyTop, w - side * 2, std::max(lh10, bodyBottom - bodyTop)};
  return out;
}

void UpdatePromptActivity::loop() {
  if (fetchPending) {
    fetchNotes();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    activate(ACTION_LATER);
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
      const bool moved = y < l.body.y + l.body.height / 2 ? notes.previousPage() : notes.nextPage();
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

void UpdatePromptActivity::render(RenderLock&&) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int side = m.contentSidePadding;
  const int top = m.topPadding + m.headerHeight + ui::pick(14, 18);
  const int lh12 = renderer.getLineHeight(UI_12_FONT_ID);
  const int lh10 = renderer.getLineHeight(UI_10_FONT_ID);
  const auto l = layout();

  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, m.topPadding, w, m.headerHeight}, tr(STR_OTA_TITLE));

  const std::string headline = std::string(tr(STR_OTA_NEW_VERSION_FOUND)) + " " + version;
  const std::string fitted =
      renderer.truncatedText(UI_12_FONT_ID, headline.c_str(), w - side * 2, EpdFontFamily::BOLD);
  renderer.drawText(UI_12_FONT_ID, side, top, fitted.c_str(), true, EpdFontFamily::BOLD);
  int y = top + lh12 + ui::pick(8, 10);
  for (const auto& line : renderer.wrappedText(UI_10_FONT_ID, title.c_str(), w - side * 2, 2)) {
    renderer.drawText(UI_10_FONT_ID, side, y, line.c_str());
    y += lh10;
  }
  const int ruleY = l.body.y - ui::pick(8, 10);
  renderer.drawLine(side, ruleY, w - side, ruleY);

  if (fetching)
    renderer.drawText(UI_10_FONT_ID, l.body.x, l.body.y, tr(STR_OTA_FETCHING_NOTES));
  else
    notes.draw(renderer, l.body, tr(STR_OTA_NO_NOTES));

  static constexpr StrId kLabels[ACTION_COUNT] = {StrId::STR_OTA_UPDATE_NOW, StrId::STR_OTA_LATER,
                                                  StrId::STR_OTA_SKIP_VERSION};
  const int focus = selected.load();
  for (int i = 0; i < ACTION_COUNT; i++) {
    UpdateNotesView::drawButton(renderer, l.buttons[i], I18N.get(kLabels[i]), i == focus);
  }

  const auto labels = mappedInput.mapLabels(tr(STR_OTA_LATER), tr(STR_SELECT), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer();
}
