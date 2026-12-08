#include "ReaderEnginesActivity.h"

#include <I18n.h>
#include <Memory.h>

#include <algorithm>
#include <variant>

#include "components/UITheme.h"
#include "components/UiDensity.h"
#include "reading/ChoiceActivity.h"

namespace fui = freeink::ui;

ReaderEnginesActivity::ReaderEnginesActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiListActivity("ReaderEngines", renderer, mappedInput) {}

void ReaderEnginesActivity::onEnter() {
  load();
  UiListActivity::onEnter();
}

const char* ReaderEnginesActivity::headerTitle() const { return tr(STR_ENGINE_SETTINGS); }

void ReaderEnginesActivity::load() {
  engines_ = apps::engines::installed();
  formats_ = apps::engines::formatsWithEngines(engines_);
  if (formats_.size() > kMaxRows) formats_.resize(kMaxRows);
  revision_ = apps::engines::catalogRevision();
  for (int i = 0; i < listCount(); ++i) {
    if (formats_.empty()) {
      rowLabels_[i] = tr(STR_ENGINE_NONE);
      rowValues_[i].clear();
      break;
    }
    const auto& f = formats_[i];
    rowLabels_[i] = apps::engines::formatLabel(f);
    const auto route = apps::engines::pick(f, "", apps::engines::choiceFor(f), engines_);
    rowValues_[i] = route.route == apps::engines::Route::System ? tr(STR_ENGINE_SYSTEM) : tr(STR_ENGINE_OPEN_WITH);
    for (const auto& e : engines_)
      if (e.appId == route.appId) rowValues_[i] = e.label;
  }
}

bool ReaderEnginesActivity::handleCustomInput() {
  if (revision_ == apps::engines::catalogRevision()) return false;
  RenderLock lock;
  load();
  moveSelectionTo(0);
  requestUpdate();
  return true;
}

int ReaderEnginesActivity::listCount() const { return formats_.empty() ? 1 : static_cast<int>(formats_.size()); }

void ReaderEnginesActivity::activateIndex(const int index) {
  app.clearTapFlash();
  if (index < 0 || index >= static_cast<int>(formats_.size())) return;
  choose(static_cast<size_t>(index));
}

void ReaderEnginesActivity::choose(const size_t row) {
  const std::string format = formats_[row];
  std::vector<std::string> options;
  std::vector<std::string> ids;
  // An empty preference means System only for native formats. With several
  // engine-only handlers it means ask on open; with one it is unambiguous.
  if (apps::engines::systemFormat(format)) {
    options.emplace_back(tr(STR_ENGINE_SYSTEM));
    ids.emplace_back();
  } else if (apps::engines::pick(format, "", "", engines_).route == apps::engines::Route::Choose) {
    options.emplace_back(tr(STR_ENGINE_OPEN_WITH));
    ids.emplace_back();
  }
  const std::string current = apps::engines::choiceFor(format);
  int selected = 0;
  for (const auto& e : engines_) {
    if (!e.usable || !e.handles(format)) continue;
    if (e.appId == current) selected = static_cast<int>(options.size());
    options.push_back(e.label);
    ids.push_back(e.appId);
  }
  auto menu = makeUniqueNoThrow<ChoiceActivity>(renderer, mappedInput, apps::engines::formatLabel(format),
                                                tr(STR_ENGINE_PICK_HINT), std::move(options), selected);
  if (!menu) return;
  startActivityForResult(std::move(menu), [this, format, ids = std::move(ids)](const ActivityResult& result) {
    RenderLock lock;
    if (!result.isCancelled && std::holds_alternative<MenuResult>(result.data)) {
      const int pick = std::get<MenuResult>(result.data).action;
      if (pick >= 0 && pick < static_cast<int>(ids.size())) apps::engines::setChoice(format, ids[pick]);
    }
    load();
    requestUpdate();
  });
}

void ReaderEnginesActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));
  const int count = std::min(listCount(), kMaxRows);
  for (int i = 0; i < count; ++i) {
    rowItems_[i].label = rowLabels_[i].c_str();
    rowItems_[i].value = rowValues_[i].empty() ? nullptr : rowValues_[i].c_str();
    rowItems_[i].actionValue = static_cast<int16_t>(i);
  }
  fui::ListProps props;
  props.items = rowItems_;
  props.count = static_cast<uint16_t>(count);
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  props.valueInset = ui::pick(8, 10);
  props.labelText = screen.theme().smallText;
  props.labelText.maxLines = 3;
  syncListViewport(screen, props);
  screen.list(props);
}
