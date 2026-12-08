#include "OtaUpdateActivity.h"
#include <bobo/time.h>
#include <GfxRenderer.h>
#include <I18n.h>
#include <Memory.h>
#include <bobo/net_wifi.h>

#include <algorithm>
#include <cstdio>

#include "BoBoAccountActivity.h"
#include "CrossPointSettings.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include <bobo/net.h>
#include "SilentRestart.h"
#include "activities/network/WifiSelectionActivity.h"
#include "components/UITheme.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <bobo/sys.h>
namespace fui = freeink::ui;

namespace {

// Server channel ids, in channelMask bit order (bit0 stable, bit1 beta, bit2 dev).
constexpr const char* kChannels[] = {"stable", "beta", "dev"};
constexpr StrId kChannelNames[] = {StrId::STR_OTA_CHANNEL_STABLE, StrId::STR_OTA_CHANNEL_BETA,
                                   StrId::STR_OTA_CHANNEL_DEV};
constexpr int kChannelCount = 3;

int channelIndex(const std::string& channel) {
  for (int i = 0; i < kChannelCount; i++) {
    if (channel == kChannels[i]) return i;
  }
  return 0;  // unset = the server's default channel (stable)
}

const char* channelName(const std::string& channel) { return I18N.get(kChannelNames[channelIndex(channel)]); }

std::string formatSize(const size_t bytes) {
  char buf[24];
  if (bytes >= 1024 * 1024) {
    snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
  } else {
    snprintf(buf, sizeof(buf), "%u KB", static_cast<unsigned>((bytes + 1023) / 1024));
  }
  return buf;
}

std::string versionLabel(const std::string& version, const int build) {
  return version + " (" + std::to_string(build) + ")";
}

void appendPart(std::string& out, const std::string& part) {
  if (part.empty()) return;
  if (!out.empty()) out += " · ";
  out += part;
}

// Detail meta line: "<version> (<build>) · <channel>[ · <date>][ · <size>]".
std::string detailMetaLine(const std::string& version, const int build, const std::string& channel,
                           const std::string& publishedAt, const size_t size) {
  std::string meta = versionLabel(version, build);
  appendPart(meta, channelName(channel));
  appendPart(meta, publishedAt.substr(0, 10));
  if (size > 0) appendPart(meta, formatSize(size));
  return meta;
}

}  // namespace

OtaUpdateActivity::OtaUpdateActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const Entry entry)
    : UiListActivity("OtaUpdate", renderer, mappedInput), entry(entry), updater() {}

// --- lifecycle -----------------------------------------------------------------

void OtaUpdateActivity::onEnter() {
  UiListActivity::onEnter();
  cloud = bobocloud::status();
  workingText = tr(STR_BOBO_CONNECTING);
  if (bobo::net::online()) {
    state = WORKING;
    pendingOp = Op::Refresh;
    return;
  }
  requireWifi(Op::Refresh);
}

void OtaUpdateActivity::onExit() {
  popup.dismiss();
  UiListActivity::onExit();

  // Success path reboots via the SHUTTING_DOWN state's plain ESP.restart()
  // (loop()) so the new firmware boots normally. In offline mode the back-out
  // paths land here with wifi still active; silent-restart to free the
  // LWIP/mbedTLS fragmentation, same as the other wifi activities. Online mode
  // lets Wi-Fi linger and go down on its own.
  if (SETTINGS.wereadNetworkMode != CrossPointSettings::WEREAD_NETWORK_ONLINE && bobo::net::wifi::mode() != bobo::net::wifi::kOff) {
    bobo::net::halt();  // net: the radio's task must not race this teardown
    bobo::net::wifi::disconnect(false);
    bobo::time::delay(30);
    silentRestart();
  }
}

// --- state helpers ---------------------------------------------------------------

void OtaUpdateActivity::setState(const State next) {
  {
    RenderLock lock(*this);
    state = next;
    closeRouting();
  }
  requestUpdate();
}

void OtaUpdateActivity::beginWork(const char* text) {
  {
    RenderLock lock(*this);
    workingText = text ? text : "";
    state = WORKING;
    closeRouting();
  }
  requestUpdateAndWait();
}

bool OtaUpdateActivity::requireWifi(const Op op) {
  if (bobo::net::online()) return true;
  opAfterWifi = op;
  {
    RenderLock lock(*this);
    state = WIFI_SELECTION;
    closeRouting();
  }
  auto wifi = makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput);
  if (!wifi) {
    LOG_ERR("OTA", "OOM: WifiSelectionActivity");
    onWifiResult(false);
    return false;
  }
  startActivityForResult(std::move(wifi), [this](const ActivityResult& result) {
    onWifiResult(!result.isCancelled && bobo::net::online());
  });
  return false;
}

void OtaUpdateActivity::onWifiResult(const bool connected) {
  const Op next = opAfterWifi;
  opAfterWifi = Op::None;
  if (connected) {
    LOG_DBG("OTA", "WiFi connected");
    pendingOp = next == Op::None ? Op::Refresh : next;
    setState(WORKING);
    return;
  }
  LOG_ERR("OTA", "WiFi connection failed");
  if (rowCount == 0) {
    // Never got as far as the list: nothing to show offline.
    finish();
    return;
  }
  showMessage(tr(STR_WIFI_CONN_FAILED), MENU);
}

void OtaUpdateActivity::refreshCloudStatus() {
  auto st = bobocloud::status();
  RenderLock lock(*this);
  cloud = std::move(st);
}

// --- list rows -------------------------------------------------------------------

void OtaUpdateActivity::commitRows(const size_t count) {
  rowItems.assign(count, fui::ListItem{});
  for (size_t i = 0; i < count; i++) {
    auto& item = rowItems[i];
    item.label = rowLabels[i].c_str();
    item.subtitle = rowSubtitles[i].empty() ? nullptr : rowSubtitles[i].c_str();
    item.value = rowValues[i].empty() ? nullptr : rowValues[i].c_str();
    item.actionValue = static_cast<int16_t>(i);
  }
  rowCount = static_cast<int>(count);
}

// Caller holds the RenderLock.
void OtaUpdateActivity::rebuildMenuRows() {
  menuRows.clear();
  menuRows.push_back(Row::Version);
  menuRows.push_back(Row::Channel);
  if (!cloud.bound) menuRows.push_back(Row::BindHint);
  menuRows.push_back(Row::Check);
  menuRows.push_back(Row::Changelog);
  menuRows.push_back(Row::History);

  const size_t n = menuRows.size();
  rowLabels.assign(n, std::string());
  rowSubtitles.assign(n, std::string());
  rowValues.assign(n, std::string());
  const bool available = haveUpdate || (cloud.updateAvailable && cloud.updateBuild > bobocloud::firmwareBuild());
  for (size_t i = 0; i < n; i++) {
    switch (menuRows[i]) {
      case Row::Version:
        rowLabels[i] = tr(STR_OTA_CURRENT_VERSION);
        rowValues[i] = versionLabel(bobocloud::firmwareVersion(), bobocloud::firmwareBuild());
        rowSubtitles[i] = channelName(cloud.channel);
        break;
      case Row::Channel:
        rowLabels[i] = tr(STR_OTA_CHANNEL);
        rowValues[i] = channelName(cloud.channel);
        break;
      case Row::BindHint:
        rowLabels[i] = tr(STR_OTA_BIND_HINT);
        rowValues[i] = ">";
        break;
      case Row::Check:
        rowLabels[i] = tr(STR_CHECK_UPDATES);
        if (available) {
          rowSubtitles[i] = tr(STR_OTA_NEW_VERSION_FOUND);
          rowValues[i] = haveUpdate ? update.version : cloud.updateVersion;
        }
        break;
      case Row::Changelog:
        rowLabels[i] = tr(STR_OTA_CHANGELOG);
        rowValues[i] = ">";
        break;
      case Row::History:
        rowLabels[i] = tr(STR_OTA_HISTORY);
        rowValues[i] = ">";
        break;
    }
  }
  commitRows(n);
}

// Caller holds the RenderLock.
void OtaUpdateActivity::rebuildReleaseRows() {
  const size_t n = releases.size();
  rowLabels.assign(n, std::string());
  rowSubtitles.assign(n, std::string());
  rowValues.assign(n, std::string());
  for (size_t i = 0; i < n; i++) {
    const auto& r = releases[i];
    rowLabels[i] = versionLabel(r.version, r.build);
    std::string sub = channelName(r.channel);
    appendPart(sub, r.publishedAt.substr(0, 10));
    rowSubtitles[i] = std::move(sub);
    if (r.installed) rowValues[i] = tr(STR_OTA_CURRENT_MARK);
  }
  commitRows(n);
}

void OtaUpdateActivity::showList(const State listState, const int selection) {
  {
    RenderLock lock(*this);
    state = listState;
    if (listState == RELEASES)
      rebuildReleaseRows();
    else
      rebuildMenuRows();
    app.clearTapFlash();
    closeRouting();
    nav.reset();
  }
  moveSelectionTo(std::clamp(selection, 0, std::max(0, rowCount - 1)));
}

void OtaUpdateActivity::showMessage(const std::string& text, const State returnTo) {
  {
    RenderLock lock(*this);
    messageText = text;
    messageReturn = returnTo;
    state = MESSAGE;
    closeRouting();
  }
  requestUpdate();
}

const char* OtaUpdateActivity::headerTitle() const {
  return state == RELEASES ? tr(STR_OTA_HISTORY) : tr(STR_OTA_TITLE);
}

void OtaUpdateActivity::buildScreen(UiScreen& screen) {
  const auto& m = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(
      {int16_t(m.topPadding + m.headerHeight + ui::pick(12, 14)), 0, int16_t(m.buttonHintsHeight), 0});
  fui::ListProps props;
  props.items = rowItems.data();
  props.count = static_cast<uint16_t>(rowCount);
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;  // physical buttons stay in loop()
  props.labelText = screen.theme().titleText;
  props.labelText.maxLines = 2;
  props.labelText.bold = false;
  props.subtitleText = screen.theme().bodyText;
  props.subtitleText.maxLines = 1;
  props.valueText = screen.theme().bodyText;
  props.valueInset = ui::pick(8, 10);
  props.rowHeight = ui::pick(92, 116);
  props.rowPaddingY = ui::pick(12, 14);
  props.rowGap = 0;
  props.rowInset = ui::pick(24, 30);
  props.sidePadding = ui::pick(4, 6);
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

void OtaUpdateActivity::activateIndex(const int index) {
  if (index < 0 || index >= rowCount) return;
  app.clearTapFlash();
  if (state == RELEASES) {
    showReleaseDetail(index);
    return;
  }
  if (state != MENU || index >= static_cast<int>(menuRows.size())) return;
  menuSelection = index;
  switch (menuRows[index]) {
    case Row::Version:
      break;
    case Row::Channel:
      openChannelPicker();
      break;
    case Row::BindHint: {
      auto account = makeUniqueNoThrow<BoBoAccountActivity>(renderer, mappedInput);
      if (!account) {
        LOG_ERR("OTA", "OOM: BoBoAccountActivity");
        break;
      }
      // The account page may shut Wi-Fi down on exit (offline mode); Refresh
      // reconnects through requireWifi() and re-reads the binding.
      startActivityForResult(std::move(account), [this](const ActivityResult&) {
        refreshCloudStatus();
        pendingOp = Op::Refresh;
      });
      break;
    }
    case Row::Check:
      pendingOp = Op::CheckUpdate;
      break;
    case Row::Changelog:
      pendingOp = Op::LoadChangelog;
      break;
    case Row::History:
      pendingOp = Op::LoadReleases;
      break;
  }
}

void OtaUpdateActivity::onBackButton() {
  if (state == RELEASES) {
    showList(MENU, menuSelection);
    return;
  }
  finish();
}

// --- channel ---------------------------------------------------------------------

void OtaUpdateActivity::openChannelPicker() {
  const uint8_t mask = cloud.channelMask;
  std::string labels[kChannelCount];
  const char* options[kChannelCount];
  for (int i = 0; i < kChannelCount; i++) {
    labels[i] = I18N.get(kChannelNames[i]);
    // mask 0 = never reported; let the server decide on selection.
    if (mask != 0 && !(mask & (1u << i))) {
      labels[i] += " (";
      labels[i] += cloud.bound ? tr(STR_OTA_NEED_INSIDER) : tr(STR_OTA_NEED_BINDING);
      labels[i] += ")";
    }
    options[i] = labels[i].c_str();
  }
  const int current = channelIndex(cloud.channel);
  popup.show(tr(STR_OTA_CHANNEL), options, kChannelCount, current, [this, mask, current](const int idx) {
    if (idx < 0 || idx >= kChannelCount || idx == current) return;
    if (mask != 0 && !(mask & (1u << idx))) {
      showMessage(cloud.bound ? tr(STR_OTA_CHANNEL_FORBIDDEN) : tr(STR_OTA_BIND_HINT), MENU);
      return;
    }
    pendingChannel = kChannels[idx];
    pendingOp = Op::SetChannel;
  });
  requestUpdate();
}

// --- detail ----------------------------------------------------------------------

void OtaUpdateActivity::openDetail(const DetailKind kind, const State returnTo, const int releaseIndex,
                                   std::string headline, std::string meta, const char* primary,
                                   const std::string& notesText) {
  {
    RenderLock lock(*this);
    detailKind = kind;
    detailReturn = returnTo;
    detailReleaseIndex = releaseIndex;
    detailHeadline = std::move(headline);
    detailMeta = std::move(meta);
    detailPrimary = primary;
    notes.setText(notesText);
    state = DETAIL;
    closeRouting();
  }
  requestUpdate();
}

void OtaUpdateActivity::showUpdateDetail(const DetailKind kind, const State returnTo) {
  openDetail(kind, returnTo, -1, update.title.empty() ? std::string(tr(STR_OTA_NEW_VERSION_FOUND)) : update.title,
             detailMetaLine(update.version, update.build, update.channel, std::string(), update.size),
             tr(STR_OTA_UPDATE_NOW), update.notes);
}

void OtaUpdateActivity::showReleaseDetail(const int index) {
  if (index < 0 || index >= static_cast<int>(releases.size())) return;
  const auto& r = releases[index];
  const char* primary = nullptr;
  if (!r.installed) {
    primary = r.build < bobocloud::firmwareBuild() ? tr(STR_OTA_ROLLBACK_THIS) : tr(STR_OTA_INSTALL_THIS);
  }
  detailExits = false;
  openDetail(DetailKind::Release, RELEASES, index, r.title.empty() ? versionLabel(r.version, r.build) : r.title,
             detailMetaLine(r.version, r.build, r.channel, r.publishedAt, r.size), primary, r.notes);
}

void OtaUpdateActivity::leaveDetail() {
  if (detailExits) {
    finish();
    return;
  }
  showList(detailReturn, detailReturn == RELEASES ? detailReleaseIndex : menuSelection);
}

void OtaUpdateActivity::primaryAction() {
  if (!detailPrimary) return;
  if (detailKind == DetailKind::Release) {
    confirmReleaseInstall();
    return;
  }
  startInstall(update, false);
}

void OtaUpdateActivity::confirmReleaseInstall() {
  if (detailReleaseIndex < 0 || detailReleaseIndex >= static_cast<int>(releases.size()) || !detailPrimary) return;
  const auto& r = releases[detailReleaseIndex];
  const bool rollback = r.build < bobocloud::firmwareBuild();
  const std::string releaseId = r.releaseId;
  const char* options[] = {tr(STR_CANCEL), detailPrimary};
  // Cancel is the default: a rollback is the destructive choice here.
  popup.showMessage(detailPrimary, rollback ? tr(STR_OTA_ROLLBACK_WARNING) : tr(STR_OTA_INSTALL_CONFIRM), options, 2, 0,
                    [this, releaseId](const int idx) {
                      if (idx != 1) return;
                      pendingReleaseId = releaseId;
                      pendingOp = Op::FetchRelease;
                    });
  requestUpdate();
}

OtaUpdateActivity::DetailLayout OtaUpdateActivity::detailLayout() const {
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  const int side = m.contentSidePadding;
  const int top = m.topPadding + m.headerHeight + ui::pick(14, 18);
  const int bottom = h - m.buttonHintsHeight - ui::pick(14, 18);
  const int lh12 = renderer.getLineHeight(UI_12_FONT_ID);
  const int lh10 = renderer.getLineHeight(UI_10_FONT_ID);

  DetailLayout layout;
  layout.meta = Rect{side, top, w - side * 2, lh12 * 2 + ui::pick(6, 8) + lh10};
  int bodyBottom = bottom;
  if (detailPrimary) {
    const int btnH = ui::pick(56, 70);
    const int gap = ui::pick(12, 14);
    const int btnW = (w - side * 2 - gap) / 2;
    const int btnY = bottom - btnH;
    layout.secondary = Rect{side, btnY, btnW, btnH};
    layout.primary = Rect{side + btnW + gap, btnY, btnW, btnH};
    bodyBottom = btnY - ui::pick(14, 18);
  }
  const int bodyTop = layout.meta.y + layout.meta.height + ui::pick(18, 22);
  layout.body = Rect{side, bodyTop, w - side * 2, std::max(lh10, bodyBottom - bodyTop)};
  return layout;
}

void OtaUpdateActivity::detailLoop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    leaveDetail();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    primaryAction();
    return;
  }
  int x = 0;
  int y = 0;
  if (mappedInput.wasScreenTapped(x, y)) {
    const auto layout = detailLayout();
    if (detailPrimary && UpdateNotesView::contains(layout.primary, x, y)) {
      haptic_feedback::touchAction();
      primaryAction();
    } else if (detailPrimary && UpdateNotesView::contains(layout.secondary, x, y)) {
      haptic_feedback::touchAction();
      leaveDetail();
    } else if (UpdateNotesView::contains(layout.body, x, y)) {
      // Upper half of the notes = previous page, lower half = next page.
      const bool moved = y < layout.body.y + layout.body.height / 2 ? notes.previousPage() : notes.nextPage();
      if (moved) {
        haptic_feedback::touchAction();
        requestUpdate();
      }
    }
    return;
  }
  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Up) {
    if (notes.nextPage()) requestUpdate();
    return;
  }
  if (swipe == MappedInputManager::SwipeDir::Down) {
    if (notes.previousPage()) requestUpdate();
    return;
  }
  buttonNavigator.onNext([this] {
    if (notes.nextPage()) requestUpdate();
  });
  buttonNavigator.onPrevious([this] {
    if (notes.previousPage()) requestUpdate();
  });
}

void OtaUpdateActivity::doLoadChangelog() {
  beginWork(tr(STR_OTA_LOADING_CHANGELOG));
  bobocloud::UpdateInfo info;
  const int found = bobocloud::checkUpdate(info);
  if (found < 0) {
    showMessage(tr(STR_BOBO_FAILED), MENU);
    return;
  }
  if (found > 0) {
    // An update is waiting: its notes are the interesting changelog.
    {
      RenderLock lock(*this);
      update = std::move(info);
      haveUpdate = true;
      detailExits = false;
      rebuildMenuRows();
    }
    showUpdateDetail(DetailKind::Changelog, MENU);
    return;
  }
  // Up to date: show the installed release's notes.
  std::vector<bobocloud::ReleaseInfo> list;
  std::string currentChannel;
  if (!bobocloud::listReleases(list, currentChannel)) {
    showMessage(tr(STR_BOBO_FAILED), MENU);
    return;
  }
  auto it = std::find_if(list.begin(), list.end(), [](const bobocloud::ReleaseInfo& r) { return r.installed; });
  if (it == list.end()) {
    it = std::find_if(list.begin(), list.end(),
                      [](const bobocloud::ReleaseInfo& r) { return r.build == bobocloud::firmwareBuild(); });
  }
  if (it == list.end() || it->notes.empty()) {
    showMessage(tr(STR_OTA_NO_NOTES), MENU);
    return;
  }
  {
    RenderLock lock(*this);
    haveUpdate = false;
  }
  detailExits = false;
  openDetail(DetailKind::Changelog, MENU, -1, it->title.empty() ? versionLabel(it->version, it->build) : it->title,
             detailMetaLine(it->version, it->build, it->channel, it->publishedAt, 0), nullptr, it->notes);
}

// --- loop / render ---------------------------------------------------------------

void OtaUpdateActivity::loop() {
  if (state == SHUTTING_DOWN) {
    bobo::sys::restart();
    return;
  }
  if (popup.isActive()) {
    popup.handleInput(mappedInput, [this] { requestUpdate(); });
    return;
  }
  if (pendingOp != Op::None) {
    runPendingOp();
    return;
  }

  switch (state) {
    case MENU:
    case RELEASES:
      UiListActivity::loop();
      return;
    case DETAIL:
      detailLoop();
      return;
    case MESSAGE:
    case FAILED: {
      int x = 0;
      int y = 0;
      if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||
          mappedInput.wasReleased(MappedInputManager::Button::Confirm) || mappedInput.wasScreenTapped(x, y)) {
        const State back = state == MESSAGE ? messageReturn : MENU;
        showList(back, back == RELEASES ? std::max(0, detailReleaseIndex) : menuSelection);
      }
      return;
    }
    default:
      return;
  }
}

void OtaUpdateActivity::renderDetail() {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int pageWidth = renderer.getScreenWidth();
  renderer.clearScreen();
  const char* title = detailKind == DetailKind::Update      ? tr(STR_OTA_UPDATE_DETAIL)
                      : detailKind == DetailKind::Changelog ? tr(STR_OTA_CHANGELOG)
                                                            : tr(STR_OTA_HISTORY);
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, title);

  const auto layout = detailLayout();
  const int lh12 = renderer.getLineHeight(UI_12_FONT_ID);
  int y = layout.meta.y;
  for (const auto& line :
       renderer.wrappedText(UI_12_FONT_ID, detailHeadline.c_str(), layout.meta.width, 2, EpdFontFamily::BOLD)) {
    renderer.drawText(UI_12_FONT_ID, layout.meta.x, y, line.c_str(), true, EpdFontFamily::BOLD);
    y += lh12;
  }
  const std::string meta = renderer.truncatedText(UI_10_FONT_ID, detailMeta.c_str(), layout.meta.width);
  renderer.drawText(UI_10_FONT_ID, layout.meta.x, y + ui::pick(6, 8), meta.c_str());
  const int ruleY = layout.body.y - ui::pick(10, 12);
  renderer.drawLine(layout.meta.x, ruleY, layout.meta.x + layout.meta.width, ruleY);

  notes.draw(renderer, layout.body, tr(STR_OTA_NO_NOTES));

  const char* secondary = detailKind == DetailKind::Update ? tr(STR_OTA_LATER) : tr(STR_BACK);
  if (detailPrimary) {
    UpdateNotesView::drawButton(renderer, layout.secondary, secondary, false);
    UpdateNotesView::drawButton(renderer, layout.primary, detailPrimary, true);
  }
  const auto labels = mappedInput.mapLabels(secondary, detailPrimary ? detailPrimary : "", notes.page() > 0 ? "<" : "",
                                            notes.page() + 1 < notes.pageCount() ? ">" : "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer();
}

void OtaUpdateActivity::renderProgress() {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();
  const auto height = renderer.getLineHeight(UI_10_FONT_ID);
  const auto top = (pageHeight - height) / 2;

  LOG_DBG("OTA", "Update progress: %d / %d", updater.getProcessedSize(), updater.getTotalSize());
  const float updaterProgress = updater.getTotalSize() > 0 ? static_cast<float>(updater.getProcessedSize()) /
                                                                 static_cast<float>(updater.getTotalSize())
                                                           : 0.0f;
  // Only update every 2% at the most
  if (static_cast<int>(updaterProgress * 50) == static_cast<int>(lastUpdaterPercentage / 2)) {
    return;
  }
  lastUpdaterPercentage = static_cast<int>(updaterProgress * 100);

  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, tr(STR_OTA_TITLE));
  renderer.drawCenteredText(UI_10_FONT_ID, top - height - metrics.verticalSpacing,
                            versionLabel(installing.version, installing.build).c_str());
  renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_UPDATING));

  int y = top + height + metrics.verticalSpacing;
  GUI.drawProgressBar(
      renderer,
      Rect{metrics.contentSidePadding, y, pageWidth - metrics.contentSidePadding * 2, metrics.progressBarHeight},
      static_cast<int>(updaterProgress * 100), 100);

  y += metrics.progressBarHeight + metrics.verticalSpacing;
  // Percent label is drawn by BaseTheme::drawProgressBar; this slot is left intentionally empty
  // so the bytes line below stays at the same Y it was at when the activity drew its own percent.
  y += height + metrics.verticalSpacing;
  renderer.drawCenteredText(
      UI_10_FONT_ID, y, (formatSize(updater.getProcessedSize()) + " / " + formatSize(updater.getTotalSize())).c_str());
  renderer.displayBuffer();
}

void OtaUpdateActivity::render(RenderLock&& lock) {
  if (popup.processRender(renderer, mappedInput)) return;

  switch (state) {
    case MENU:
    case RELEASES:
      UiListActivity::render(std::move(lock));
      return;
    case DETAIL:
      renderDetail();
      return;
    case UPDATE_IN_PROGRESS:
      renderProgress();
      return;
    default:
      break;
  }

  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();
  const auto height = renderer.getLineHeight(UI_10_FONT_ID);
  const auto top = (pageHeight - height) / 2;
  const int side = metrics.contentSidePadding;

  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, tr(STR_OTA_TITLE));

  if (state == WORKING || state == WIFI_SELECTION) {
    if (!workingText.empty()) renderer.drawCenteredText(UI_10_FONT_ID, top, workingText.c_str());
  } else if (state == MESSAGE) {
    const Rect bounds{side, top - height * 2, pageWidth - side * 2, height * 4};
    UITheme::drawCenteredWrappedText(renderer, bounds, UI_10_FONT_ID, messageText.c_str(), 4, true,
                                     EpdFontFamily::BOLD);
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  } else if (state == FAILED) {
    renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_UPDATE_FAILED), true, EpdFontFamily::BOLD);
    if (failedDetail != nullptr) {
      renderer.drawCenteredText(UI_10_FONT_ID, top + height + metrics.verticalSpacing, failedDetail);
    }
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  } else if (state == FINISHED || state == SHUTTING_DOWN) {
    renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_UPDATE_COMPLETE), true, EpdFontFamily::BOLD);
    const int hintY = top + height + metrics.verticalSpacing;
    const Rect hintBounds{side, hintY, pageWidth - side * 2, pageHeight - hintY};
    UITheme::drawCenteredWrappedText(renderer, hintBounds, UI_10_FONT_ID, tr(STR_POWER_ON_HINT), 3, true,
                                     EpdFontFamily::REGULAR, UITheme::TextVerticalAlignment::TOP);
  }

  renderer.displayBuffer();
}
