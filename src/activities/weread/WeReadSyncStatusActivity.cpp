#include "WeReadSyncStatusActivity.h"

#include <I18n.h>
#include <Memory.h>

#include "CrossPointSettings.h"
#include "WeReadBackground.h"
#include "WeReadReadingSync.h"
#include "WeReadTextActivity.h"
#include "WifiConfirmActivity.h"
#include "components/UITheme.h"
#include "components/UiDensity.h"

namespace fui = freeink::ui;
void WeReadSyncStatusActivity::onEnter() {
  WeReadReadingSync::refreshPending();
  UiListActivity::onEnter();
}
void WeReadSyncStatusActivity::onExit() {
  if (working_) WeReadBackground::instance().cancel(generation_);
  Activity::onExit();
}
const char* WeReadSyncStatusActivity::headerTitle() const { return tr(STR_CFG_SYNC_TITLE); }
bool WeReadSyncStatusActivity::handleCustomInput() {
  auto& worker = WeReadBackground::instance();
  if (working_ && (worker.generation() != generation_ || !worker.busy())) {
    if (worker.generation() == generation_ && worker.ready()) worker.takeResult();
    working_ = false;
    WeReadReadingSync::refreshPending();
    requestUpdate();
  }
  return false;
}
void WeReadSyncStatusActivity::synchronize(bool approved) {
  if (working_) return;
  if (!approved && SETTINGS.wereadNetworkMode != CrossPointSettings::WEREAD_NETWORK_ONLINE) {
    if (auto page = makeUniqueNoThrow<WifiConfirmActivity>(renderer, mappedInput))
      startActivityForResult(std::move(page), [this](const ActivityResult& result) {
        if (!result.isCancelled) synchronize(true);
      });
    return;
  }
  auto& worker = WeReadBackground::instance();
  working_ = worker.start(WeReadBackground::Job::ReadingSync, {}, 1, nullptr, approved);
  if (working_) generation_ = worker.generation();
  requestUpdate();
}
void WeReadSyncStatusActivity::activateIndex(int index) {
  app.clearTapFlash();
  if (index == 2) {
    synchronize();
    return;
  }
  const std::string body = index == 1 ? tr(STR_CFG_TIME_EXPLAIN) : WeReadReadingSync::pendingDescription();
  auto page = makeUniqueNoThrow<WeReadTextActivity>(
      renderer, mappedInput, index == 1 ? tr(STR_CFG_TIME_TITLE) : tr(STR_CFG_QUEUE_TITLE), body);
  if (page) startActivityForResult(std::move(page), [this](const ActivityResult&) { requestUpdate(); });
}
void WeReadSyncStatusActivity::buildScreen(UiScreen& screen) {
  const auto& m = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen({static_cast<int16_t>(m.topPadding + m.headerHeight + ui::pick(12, 14)), 0,
                                     static_cast<int16_t>(m.buttonHintsHeight), 0});
  char count[64];
  const uint32_t pending = WeReadReadingSync::pendingPositions();
  snprintf(count, sizeof(count), tr(STR_CFG_PENDING_COUNT), pending);
  values_[0] = pending ? count : tr(STR_CFG_POSITION_DONE);
  snprintf(count, sizeof(count), tr(STR_CFG_LOCAL_MINUTES), (WeReadReadingSync::pendingSeconds() + 59) / 60);
  values_[1] = count;
  values_[2] = working_ ? tr(STR_RS_IND_SENDING) : ">";
  values_[3] = ">";
  const StrId titles[] = {StrId::STR_CFG_POSITION_TITLE, StrId::STR_CFG_TIME_TITLE, StrId::STR_CFG_SYNC_RETRY,
                          StrId::STR_CFG_QUEUE_TITLE};
  const StrId hints[] = {StrId::STR_CFG_POSITION_HINT, StrId::STR_CFG_TIME_HINT, StrId::STR_CFG_SYNC_RETRY_HINT,
                         StrId::STR_CFG_QUEUE_HINT};
  for (size_t i = 0; i < rows_.size(); ++i) {
    rows_[i].label = I18N.get(titles[i]);
    rows_[i].subtitle = I18N.get(hints[i]);
    rows_[i].value = values_[i].c_str();
    rows_[i].actionValue = i;
  }
  fui::ListProps props;
  props.items = rows_.data();
  props.count = rows_.size();
  props.action = ACTION_ROW;
  props.labelText = screen.theme().smallText;
  props.labelText.bold = true;
  props.labelText.maxLines = 2;
  props.subtitleText = screen.theme().smallText;
  props.subtitleText.maxLines = 2;
  props.valueText = screen.theme().smallText;
  // Fits a two-line title over a two-line hint in the small font.
  props.rowHeight = ui::pick(100, 126);
  props.rowInset = ui::px(24);
  props.sidePadding = ui::pick(4, 6);
  props.rowGap = 0;
  props.rowPaddingY = ui::pick(12, 14);
  props.rowStyles = fui::selectedPlainListRowStyles();
  props.separatorPaint = fui::Paint::solid(fui::Color::Black);
  syncListViewport(screen, props);
  if (mappedInput.hasTouch()) {
    // No visible selection on touch, so don't let list() keep scrolling to it.
    props.selectedIndex = -1;
    activeNav().followPending = false;
  }
  navList(screen, props);
}
