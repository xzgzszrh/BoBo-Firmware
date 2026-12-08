#include "AiVoiceSelectActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>

#include <utility>

#include "CrossPointSettings.h"
#include "ai/AiVoices.h"
#include "components/UITheme.h"
#include "components/UiDensity.h"

namespace fui = freeink::ui;

AiVoiceSelectActivity::AiVoiceSelectActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                             std::string service, voice::settings::AccountScope scope,
                                             std::vector<bobocloud::AiVoice> options)
    : UiListActivity("AiVoiceSelect", renderer, mappedInput),
      service_(std::move(service)),
      scope_(std::move(scope)),
      options_(std::move(options)) {}

bool AiVoiceSelectActivity::current() const {
  return scope_.generation == bobocloud::ownerEpoch() && service_ == voice::selectedService();
}

void AiVoiceSelectActivity::loop() {
  if (!current())
    finish();
  else
    UiListActivity::loop();
}

void AiVoiceSelectActivity::onEnter() {
  RenderLock lock;
  UiListActivity::onEnter();
  options_.insert(options_.begin(), bobocloud::AiVoice{"", tr(STR_AI_VOICE_DEFAULT)});
  items_.assign(options_.size(), fui::ListItem{});
  nav.selected = 0;
  for (size_t i = 0; i < options_.size(); ++i) {
    items_[i].label = options_[i].name.c_str();
    items_[i].actionValue = static_cast<int16_t>(i);
    items_[i].enabled = options_[i].id.size() < sizeof(SETTINGS.aiVoice);
    if (options_[i].id == SETTINGS.aiVoice) {
      items_[i].value = tr(STR_SELECTED);
      nav.selected = static_cast<int>(i);
    }
  }
}

const char* AiVoiceSelectActivity::headerTitle() const { return tr(STR_AI_VOICE); }

void AiVoiceSelectActivity::activateIndex(const int index) {
  app.clearTapFlash();
  if (!current() || index < 0 || index >= static_cast<int>(options_.size())) return;
  const auto& option = options_[index];
  if (!voice::settings::chooseVoice(SETTINGS, service_, option.id, option.name)) return;
  SETTINGS.saveToFile();
  finish();
}

void AiVoiceSelectActivity::buildScreen(UiScreen& screen) {
  if (!current()) return;
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  screen.setContentMarginFromScreen(fui::Insets{
      static_cast<int16_t>(safe.y + metrics.topPadding + metrics.headerHeight),
      static_cast<int16_t>(renderer.getScreenWidth() - (safe.x + safe.width)),
      static_cast<int16_t>(renderer.getScreenHeight() - (safe.y + safe.height)), static_cast<int16_t>(safe.x)});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));
  fui::ListProps props;
  props.items = items_.data();
  props.count = static_cast<uint16_t>(items_.size());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  props.labelText = screen.theme().smallText;
  props.labelText.maxLines = 2;
  props.rowPaddingY = ui::pick(8, 10);
  props.rowStyles = fui::selectedPlainListRowStyles();
  syncListViewport(screen, props);
  props.separatorPaint = fui::Paint::none();
  fui::list(screen.frame(), screen.contentRect(), props);
}
