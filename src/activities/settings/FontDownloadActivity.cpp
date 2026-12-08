#include "FontDownloadActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <bobo/net_wifi.h>
#include <bobo/mem.h>

#include <algorithm>
#include <cstdint>
#include <cstring>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "MappedInputManager.h"
#include <bobo/net.h>
#include "SdCardFontSystem.h"
#include "SilentRestart.h"
#include "activities/ActivityManager.h"
#include "activities/network/WifiSelectionActivity.h"
#include "components/UITheme.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include "fonts/SystemFont.h"
#include "fonts/FontSource.h"
#include <bobo/time.h>
namespace fui = freeink::ui;

namespace {
// Heap a Wi-Fi + TLS session may leave behind before the next screen gets a
// fresh boot instead (same bar WeReadSession uses for a fragmented heap).
constexpr size_t kMinLargestBlockAfterWifi = 32 * 1024;
constexpr size_t kMinFreeAfterWifi = 72 * 1024;

const char* filterLabel(const uint8_t filter) {
  switch (filter) {
    case 0:
      return tr(STR_FONT3_FILTER_RECOMMENDED);
    case 2:
      return tr(STR_FONT3_FILTER_CJK);
    case 3:
      return tr(STR_FONT3_FILTER_LATIN);
    default:
      return tr(STR_FONT3_FILTER_ALL);
  }
}
}  // namespace

FontDownloadActivity::FontDownloadActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                           const bool openRecommended)
    : UiTabListActivity("FontDownload", renderer, mappedInput),
      openRecommended_(openRecommended),
      fontInstaller_(sdFontSystem.registry()) {
  tabPillMaxPad = ui::pick(14, 18);
}

// --- Lifecycle ---

void FontDownloadActivity::onEnter() {
  UiTabListActivity::onEnter();
  if (!fontsource::enabled()) {
    state_ = FAILED;
    errorText_ = tr(STR_DISABLED);
    requestUpdate();
    return;
  }
  wifi_.hold();
  if (bobo::net::online()) {
    state_ = LOADING;
    loadPending_ = true;
    requestUpdate();
    return;
  }
  startWifi();
}

void FontDownloadActivity::startWifi() {
  ownsWifi_ = true;
  state_ = WIFI;
  startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput),
                         [this](const ActivityResult& result) {
                           if (result.isCancelled || !bobo::net::online()) {
                             finish();
                             return;
                           }
                           {
                             RenderLock lock(*this);
                             state_ = LOADING;
                           }
                           loadPending_ = true;
                           requestUpdate();
                         });
}

void FontDownloadActivity::onExit() {
  UiTabListActivity::onExit();
  // A fetch still running is stopped here; the worker owns nothing of this page. A short wait lets it end first,
  // so the heap judged below is not one its TLS session still holds.
  cancelManifest(1500);
  catalog_.clear();
  if (!ownsWifi_ || bobo::net::wifi::mode() == bobo::net::wifi::kOff) return;

  // Wi-Fi was brought up here: take it down and keep going on this heap when
  // the TLS sessions left enough of it; otherwise boot fresh straight back to
  // where the library was opened from (the open book, or Home).
  wifi_.release();
  bobo::net::shutdown();
  // The radio's task takes it down (a few hundred ms at most); the heap is judged once it is off.
  for (int i = 0; i < 60 && bobo::net::wifi::mode() != bobo::net::wifi::kOff; ++i) bobo::time::delay(10);
  const size_t largest = bobo::mem::largest_free_block(bobo::mem::Internal | bobo::mem::Byte);
  const size_t free = bobo::mem::free_size(bobo::mem::Internal | bobo::mem::Byte);
  LOG_INF("FONT", "Heap after Wi-Fi off: %u free, %u largest", static_cast<unsigned>(free),
          static_cast<unsigned>(largest));
  if (largest >= kMinLargestBlockAfterWifi && free >= kMinFreeAfterWifi) return;
  if (activityManager.isReaderActivity() && !APP_STATE.openEpubPath.empty()) {
    silentRestartToReader();
  } else {
    silentRestart();
  }
}

// The manifest is fetched by a worker task (FontCatalog::startFetch): this loop
// stays live while it runs, so Back leaves at once (the fetch is cancelled) and
// a fetch that never completes ends on the error screen with 重试 at its deadline.
// Before 2.5.5 the fetch ran right here and swallowed every key until it
// returned: a server that never finished kept the page on 加载字体列表中...
void FontDownloadActivity::startManifest() {
  if (state_ != LOADING) {
    RenderLock lock(*this);
    state_ = LOADING;
  }
  requestUpdate();
  catalog_.clear();
  listTicket_ = FontCatalog::startFetch(renderer, errorText_);
  if (listTicket_ != 0) return;
  if (errorText_.empty()) {
    loadPending_ = true;  // a cancelled fetch is still stopping: start on a later pass
    return;
  }
  RenderLock lock(*this);
  state_ = FAILED;
  requestUpdate();
}

void FontDownloadActivity::cancelManifest(const uint32_t waitMs) {
  loadPending_ = false;
  if (listTicket_ == 0) return;
  FontCatalog::cancelFetch(listTicket_, waitMs);
  listTicket_ = 0;
}

void FontDownloadActivity::pollManifest() {
  const FontCatalog::Fetch fetch = catalog_.pollFetch(listTicket_, errorText_);
  if (fetch == FontCatalog::Fetch::Running) return;
  listTicket_ = 0;
  const bool ok = fetch == FontCatalog::Fetch::Loaded;
  if (!ok || catalog_.entries.empty()) {
    // Drop whatever was parsed before the failure: it would otherwise sit in
    // the heap behind the error screen.
    if (ok) errorText_ = tr(STR_FONT3_EMPTY);
    catalog_.clear();
    RenderLock lock(*this);
    state_ = FAILED;
    requestUpdate();
    return;
  }
  fontInstaller_.refreshRegistry();
  catalog_.refreshInstalled(fontInstaller_);
  // The system font the cloud names now is what the boot check looks for.
  if (catalog_.systemEntry()) {
    // Both editions (标准版, 完整版): the boot check and the background styles use them.
    sysfont::rememberCatalog(catalog_);
  } else {
    sysfont::noteNotPublished();
  }
  {
    RenderLock lock(*this);
    setupTabs();
    state_ = LIST;
  }
  requestUpdate();
}

// Visible filters: 推荐 when the manifest recommends any, 全部 always, 中文 /
// 西文 when they have members. The first view is 推荐 when asked for, else it
// follows the UI language (中文 for a Chinese UI, else 西文), falling back to
// 全部 when that filter is empty. Caller holds the RenderLock.
void FontDownloadActivity::setupTabs() {
  int counts[FILTER_COUNT] = {0, static_cast<int>(catalog_.entries.size()), 0, 0};
  for (const auto& family : catalog_.entries) {
    counts[family.cjk ? FILTER_CJK : FILTER_LATIN]++;
    if (family.recommended > 0) counts[FILTER_RECOMMENDED]++;
  }
  tabCount_ = 0;
  if (counts[FILTER_RECOMMENDED] > 0) tabs_[tabCount_++] = FILTER_RECOMMENDED;
  tabs_[tabCount_++] = FILTER_ALL;
  if (counts[FILTER_CJK] > 0) tabs_[tabCount_++] = FILTER_CJK;
  if (counts[FILTER_LATIN] > 0) tabs_[tabCount_++] = FILTER_LATIN;
  // Tab count changes only here, with tabNavs resized to match.
  tabNavs.assign(static_cast<size_t>(tabCount_), fui::ListNav{});
  const Filter preferred =
      openRecommended_ && counts[FILTER_RECOMMENDED] > 0 ? FILTER_RECOMMENDED : (I18N.isChinese() ? FILTER_CJK : FILTER_LATIN);
  int initial = -1;
  int all = 0;
  for (int i = 0; i < tabCount_; ++i) {
    if (tabs_[i] == FILTER_ALL) all = i;
    if (tabs_[i] == preferred && initial < 0) initial = i;
  }
  applyFilter(initial >= 0 ? initial : all, true);
}

void FontDownloadActivity::applyFilter(const int tab, const bool resetSelection) {
  tab_ = std::clamp(tab, 0, tabCount_ - 1);
  const Filter filter = tabs_[tab_];
  filtered_.clear();
  const auto& entries = catalog_.entries;
  for (int i = 0; i < static_cast<int>(entries.size()); ++i) {
    const auto& family = entries[static_cast<size_t>(i)];
    bool shown = false;
    switch (filter) {
      case FILTER_RECOMMENDED:
        shown = family.recommended > 0;
        break;
      case FILTER_ALL:
        shown = true;
        break;
      case FILTER_CJK:
        shown = family.cjk;
        break;
      case FILTER_LATIN:
      case FILTER_COUNT:
        shown = !family.cjk;
        break;
    }
    if (shown) filtered_.push_back(i);
  }
  // 推荐 in the cloud's order; the other tabs keep the manifest's (by name)
  // with the system font first.
  std::stable_sort(filtered_.begin(), filtered_.end(), [&](const int a, const int b) {
    const auto& fa = entries[static_cast<size_t>(a)];
    const auto& fb = entries[static_cast<size_t>(b)];
    if (filter == FILTER_RECOMMENDED) return fa.recommended < fb.recommended;
    return fa.system && !fb.system;
  });
  if (resetSelection) {
    auto& n = activeNav();
    n.selected = filtered_.empty() ? 0 : 1;  // first row, not the tab bar
    n.followOnBuild = true;
  }
  rowsDirty_ = true;
}

// --- UiTabListActivity contract ---

int FontDownloadActivity::listCount() const { return state_ == LIST ? static_cast<int>(filtered_.size()) : 0; }

const char* FontDownloadActivity::tabLabel(const int index) const {
  return filterLabel(tabs_[std::clamp(index, 0, tabCount_ - 1)]);
}

void FontDownloadActivity::onTabAction(const int index) {
  app.clearTapFlash();
  if (index == tab_) return;
  {
    RenderLock lock(*this);
    applyFilter(index, true);
  }
  requestUpdate();
}

void FontDownloadActivity::stepTab(const int direction) {
  {
    RenderLock lock(*this);
    const bool onTabs = ringPos() == 0;
    applyFilter((tab_ + direction + tabCount_) % tabCount_, !onTabs);
    if (onTabs) activeNav().selected = 0;
  }
  requestUpdate();
}

void FontDownloadActivity::activateIndex(const int index) {
  if (state_ != LIST || index < 0 || index >= static_cast<int>(filtered_.size())) return;
  app.clearTapFlash();
  openDetail(filtered_[static_cast<size_t>(index)]);
}

bool FontDownloadActivity::handleButtons() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return true;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (ringPos() == 0) {
      stepTab(1);
    } else {
      activateIndex(ringPos() - 1);
    }
    return true;
  }
  return false;
}

bool FontDownloadActivity::handleCustomInput() {
  if (finishPending_) {
    finishPending_ = false;
    finish();
    return true;
  }
  if (state_ == LOADING && mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    LOG_INF("FONTDL", "list fetch: Back while loading: leaving");
    cancelManifest(0);
    finish();
    return true;
  }
  if (loadPending_) {
    loadPending_ = false;
    startManifest();
    return true;
  }
  if (listTicket_ != 0) {
    pollManifest();
    return true;
  }
  switch (state_) {
    case LIST:
      return false;  // the tab-list protocol
    case FAILED: {
      int x = 0;
      int y = 0;
      if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
        finish();
      } else if (fontsource::enabled() &&
                 (mappedInput.wasReleased(MappedInputManager::Button::Confirm) || mappedInput.wasScreenTapped(x, y))) {
        loadPending_ = true;  // 重试
      }
      return true;
    }
    case WIFI:
    case LOADING:
      return true;
  }
  return true;
}

// --- Detail page ---

void FontDownloadActivity::openDetail(const int familyIndex) {
  FontDetailInfo info = catalog_.entries[static_cast<size_t>(familyIndex)];
  detailOutcome_ = FontDetailOutcome{};
  auto detail = makeUniqueNoThrow<FontDetailActivity>(renderer, mappedInput, std::move(info), &detailOutcome_);
  if (!detail) {
    LOG_ERR("FONT", "OOM: FontDetailActivity");
    return;
  }
  startActivityForResult(std::move(detail), [this](const ActivityResult&) { onDetailClosed(); });
}

void FontDownloadActivity::onDetailClosed() {
  if (detailOutcome_.changed) {
    fontInstaller_.refreshRegistry();
    RenderLock lock(*this);
    catalog_.refreshInstalled(fontInstaller_);
    rowsDirty_ = true;
  }
  // A font was chosen: the library is done, back to whoever opened it.
  if (detailOutcome_.selected) finishPending_ = true;
  requestUpdate();
}

// --- Rendering ---

std::string FontDownloadActivity::formatSize(const uint32_t bytes) {
  char buf[16];
  snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
  return buf;
}

void FontDownloadActivity::rebuildRows() {
  rowSubtitles_.assign(filtered_.size(), std::string());
  rowItems_.assign(filtered_.size(), fui::ListItem{});
  for (size_t i = 0; i < filtered_.size(); ++i) {
    const FontCatalogEntry& family = catalog_.entries[static_cast<size_t>(filtered_[i])];
    auto& item = rowItems_[i];
    item.label = family.displayName.empty() ? family.family.c_str() : family.displayName.c_str();
    char styles[32];
    snprintf(styles, sizeof(styles), tr(STR_FONT3_STYLES_FMT), static_cast<int>(family.styleCount));
    auto& subtitle = rowSubtitles_[i];
    if (family.system) subtitle.assign(tr(STR_FONT3_SYSTEM)).append(" · ");
    subtitle.append(styles).append(" · ").append(formatSize(family.totalSize));
    if (family.hanziKnown && family.gb2312Permille > 0) {
      char gb[24];
      snprintf(gb, sizeof(gb), " · GB2312 %u%%", static_cast<unsigned>((family.gb2312Permille + 5) / 10));
      subtitle.append(gb);
    }
    item.subtitle = subtitle.c_str();
    if (family.installed && family.family == SETTINGS.sdFontFamilyName && !family.hasUpdate) {
      item.value = tr(STR_FONT3_IN_USE);
    } else if (family.hasUpdate) {
      item.value = tr(STR_FONT3_HAS_UPDATE);
    } else if (family.installed) {
      item.value = tr(STR_FONT3_INSTALLED);
    }
    item.actionValue = static_cast<int16_t>(i);
  }
}

void FontDownloadActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  // One-line guide: where fonts go, that Wi-Fi is needed, where to switch.
  {
    const auto style = screen.theme().smallText;
    const int16_t lh = screen.target().lineHeight(style.font);
    const fui::Rect band = screen.takeTop(static_cast<int16_t>(lh * 2 + 2), static_cast<int16_t>(metrics.verticalSpacing));
    fui::TextAreaProps guide;
    guide.text = tr(STR_FONT3_GUIDE);
    guide.style = style;
    guide.showCaret = false;
    const auto side = static_cast<int16_t>(metrics.contentSidePadding);
    fui::textArea(screen.frame(),
                  fui::Rect{static_cast<int16_t>(band.x + side), band.y, static_cast<int16_t>(band.width - 2 * side),
                            band.height},
                  guide);
  }

  buildTabBar(screen);

  if (rowsDirty_) {
    rebuildRows();
    rowsDirty_ = false;
  }
  fui::ListProps props;
  props.items = rowItems_.data();
  props.count = static_cast<uint16_t>(rowItems_.size());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;   // physical buttons stay in loop()
  props.valueInset = ui::pick(8, 10);  // air between the status and the row edge
  syncTabListViewport(screen, props);
  screen.list(props);
}

void FontDownloadActivity::drawChrome() {
  const auto& metrics = UITheme::getInstance().getMetrics();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, renderer.getScreenWidth(), metrics.headerHeight},
                 tr(STR_FONT3_TITLE));
}

void FontDownloadActivity::drawFooter() {
  const char* confirm = ringPos() == 0 ? filterLabel(tabs_[(tab_ + 1) % tabCount_]) : tr(STR_OPEN);
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), confirm, tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

void FontDownloadActivity::render(RenderLock&& lock) {
  if (state_ == LIST) {
    UiTabListActivity::render(std::move(lock));
    return;
  }
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int pageWidth = renderer.getScreenWidth();
  const int pageHeight = renderer.getScreenHeight();
  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, tr(STR_FONT3_TITLE));
  const int lineH = renderer.getLineHeight(UI_10_FONT_ID);
  const int centerY = (pageHeight - lineH) / 2;
  const int side = metrics.contentSidePadding;

  if (fontsource::enabled()) {
    const auto guide =
        renderer.wrappedText(SMALL_FONT_ID, tr(STR_FONT3_GUIDE), pageWidth - side * 2, 2, EpdFontFamily::REGULAR);
    int y = metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing;
    for (const auto& line : guide) {
      renderer.drawText(SMALL_FONT_ID, side, y, line.c_str(), true);
      y += renderer.getLineHeight(SMALL_FONT_ID);
    }
  }

  if (state_ == FAILED) {
    renderer.drawCenteredText(UI_10_FONT_ID, centerY - lineH, errorText_.c_str(), true, EpdFontFamily::BOLD);
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), fontsource::enabled() ? tr(STR_RETRY) : "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  } else {
    renderer.drawCenteredText(UI_10_FONT_ID, centerY, tr(STR_LOADING_FONT_LIST));
    // Loading can always be left (the fetch runs on a worker and is cancelled).
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }
  renderer.displayBuffer();
}
