#include "KOReaderListActivity.h"
#include <bobo/time.h>
#include <I18n.h>
#include <Memory.h>
#include <bobo/net_wifi.h>

#include <ctime>
#include <utility>

#include "MappedInputManager.h"
#include <bobo/net.h>
#include "activities/RenderLock.h"
#include "components/UITheme.h"
#include "components/UiAppHelpers.h"
#include "components/UiDensity.h"
#include "reading/KOReaderSync.h"
#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
namespace fui = freeink::ui;

namespace {
constexpr uint32_t kWifiWaitMs = 20000;
}  // namespace

KOReaderListActivity::KOReaderListActivity(const char* name, GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiListActivity(name, renderer, mappedInput) {}

void KOReaderListActivity::addRow(Row&& row) {
  if (rowCount_ < MAX_ROWS) rows_[rowCount_++] = std::move(row);
}

void KOReaderListActivity::refreshRows() {
  {
    RenderLock lock;
    rowCount_ = 0;
    fillRows();
    for (int i = 0; i < rowCount_; ++i) {
      const Row& row = rows_[i];
      fui::ListItem& item = items_[i];
      item = fui::ListItem{};
      item.label = row.label.c_str();
      item.subtitle = row.subtitle.empty() ? nullptr : row.subtitle.c_str();
      item.value = row.value;
      item.toggle = row.toggle;
      item.toggleChecked = row.checked;
      item.sectionHeading = row.heading;
      item.enabled = row.enabled;
      item.actionValue = static_cast<int16_t>(i);
    }
    if (nav.selected.load() >= rowCount_) nav.selected = rowCount_ > 0 ? rowCount_ - 1 : 0;
  }
  requestUpdate();
}

void KOReaderListActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  fui::ListProps props;
  props.items = items_;
  props.count = static_cast<uint16_t>(rowCount_);
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;  // physical buttons stay in loop()
  props.valueInset = ui::pick(8, 10);
  props.labelText = screen.theme().titleText;
  props.labelText.bold = true;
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
    // No visible selection on touch, so don't let list() keep scrolling to it.
    props.selectedIndex = -1;
    activeNav().followPending = false;
  }
  applyThemeListToggles(props, true);
  screen.list(props);
}

KOReaderWifiWait::State KOReaderWifiWait::begin() {
  if (bobo::net::online()) return state_ = State::Ready;
  // A sync the user asked for is the explicit request that resumes a paused auto-join.
  bobo::net::noteUserRequest();
  if (!lease_) lease_ = makeUniqueNoThrow<bobo::net::Lease>();
  if (!lease_) return state_ = State::Unavailable;
  const auto started = lease_->connect();
  if (started == bobo::net::ConnectResult::Connected) return state_ = State::Ready;
  if (started == bobo::net::ConnectResult::Unavailable || started == bobo::net::ConnectResult::Failed)
    return state_ = State::Unavailable;
  since_ = bobo::time::millis();
  return state_ = State::Waiting;
}

KOReaderWifiWait::State KOReaderWifiWait::poll() {
  if (state_ != State::Waiting) return state_;
  if (bobo::net::online()) return state_ = State::Ready;
  if (bobo::time::millis() - since_ > kWifiWaitMs) return state_ = State::Unavailable;
  return state_;
}

const char* koreaderResultText(const uint8_t result) {
  switch (static_cast<kosync::Result>(result)) {
    case kosync::Result::Ok:
      return tr(STR_KOSYNC_RES_OK);
    case kosync::Result::NotFound:
      return tr(STR_KOSYNC_RES_NOT_FOUND);
    case kosync::Result::NoCredentials:
      return tr(STR_KOSYNC_RES_NO_ACCOUNT);
    case kosync::Result::NoWifi:
      return tr(STR_KOSYNC_RES_NO_WIFI);
    case kosync::Result::Network:
      return tr(STR_KOSYNC_RES_NETWORK);
    case kosync::Result::AuthFailed:
      return tr(STR_KOSYNC_RES_AUTH);
    case kosync::Result::Server:
      return tr(STR_KOSYNC_RES_SERVER);
    case kosync::Result::LowMemory:
      return tr(STR_KOSYNC_RES_MEMORY);
    case kosync::Result::UserExists:
      return tr(STR_KOSYNC_RES_USER_EXISTS);
    case kosync::Result::NoDocument:
      return tr(STR_KOSYNC_RES_NO_DOC);
    case kosync::Result::CloudChanged:
      return tr(STR_KOSYNC_RES_CLOUD_CHANGED);
  }
  return "";
}

std::string koreaderLastSyncText() {
  const kosync::LastSync last = kosync::lastSync();
  if (last.kind == kosync::Kind::None) return tr(STR_KOSYNC_LAST_NEVER);
  std::string text;
  if (last.at) {
    const time_t t = static_cast<time_t>(last.at);
    struct tm local {};
    localtime_r(&t, &local);
    char when[16];
    strftime(when, sizeof(when), "%m-%d %H:%M", &local);
    text = when;
    text += " · ";
  }
  const bool ok = last.result == kosync::Result::Ok;
  if (ok && last.kind == kosync::Kind::Push)
    text += tr(STR_KOSYNC_RES_UPLOADED);
  else if (ok && (last.kind == kosync::Kind::Pull || last.kind == kosync::Kind::Compare))
    text += tr(STR_KOSYNC_RES_FETCHED);
  else
    text += koreaderResultText(static_cast<uint8_t>(last.result));
  if (last.book[0]) {
    text += " · ";
    text += last.book;
  }
  return text;
}
