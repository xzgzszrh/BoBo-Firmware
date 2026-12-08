#include "PlannerListActivity.h"

#include <I18n.h>

#include "components/UITheme.h"
#include "components/UiAppHelpers.h"
#include "components/UiDensity.h"

namespace fui = freeink::ui;

namespace {
constexpr int kMessage = -2;
}

void PlannerListActivity::onEnter() {
  UiListActivity::onEnter();
  reload();
}

void PlannerListActivity::onExit() {
  feed_.release(renderer);
  UiListActivity::onExit();
}

void PlannerListActivity::reload() {
  feed_.load(path_, cacheName_.empty() ? nullptr : cacheName_.c_str());
  rebuild();
}

void PlannerListActivity::rebuild() {
  RenderLock lock;
  rows_.clear();
  if (feed_.hasData()) fill(feed_.data());
  if (rows_.entries.empty()) {
    const bool failed = feed_.state() == PlannerFeed::State::Failed;
    const bool loading = feed_.state() == PlannerFeed::State::Loading && !feed_.hasData();
    rows_.add(failed ? feed_.error() : std::string(loading ? tr(STR_LOADING) : emptyText())).ref = kMessage;
  }
  rows_.bind();
  requestUpdate();
}

void PlannerListActivity::loop() {
  if (feed_.poll()) rebuild();
  UiListActivity::loop();
}

void PlannerListActivity::activateIndex(const int index) {
  app.clearTapFlash();
  if (index < 0 || index >= rows_.count()) return;
  const auto& entry = rows_.entries[index];
  if (entry.ref == kMessage) {
    reload();
    return;
  }
  if (entry.ref >= 0) open(entry);
}

void PlannerListActivity::buildScreen(UiScreen& screen) {
  const auto& m = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(m.topPadding + m.headerHeight), 0,
                                                static_cast<int16_t>(m.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(m.verticalSpacing));
  fui::ListProps props;
  props.items = rows_.items.data();
  props.count = static_cast<uint16_t>(rows_.count());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  props.valueInset = ui::pick(8, 10);
  props.labelText = screen.theme().titleText;
  props.labelText.maxLines = 2;
  props.subtitleText = screen.theme().smallText;
  props.subtitleText.maxLines = 2;
  props.valueText = screen.theme().smallText;
  props.headerText = screen.theme().smallText;
  props.headerText.bold = true;
  props.rowPaddingY = ui::pick(8, 10);
  props.separatorPaint = fui::Paint::solid(fui::Color::Black);
  props.rowStyles = fui::selectedPlainListRowStyles();
  syncListViewport(screen, props);
  if (mappedInput.hasTouch()) {
    props.selectedIndex = -1;
    activeNav().followPending = false;
  }
  screen.list(props);
}
