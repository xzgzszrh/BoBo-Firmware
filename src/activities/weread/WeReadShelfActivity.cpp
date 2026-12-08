#include "WeReadShelfActivity.h"
#include <bobo/time.h>
#include <GfxRenderer.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <Logging.h>
#include <bobo/net_wifi.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "CrossPointSettings.h"
#include "HapticFeedback.h"
#include <bobo/net.h>
#include "WeReadBackground.h"
#include "WeReadCoverUi.h"
#include "WeReadDiscoverActivity.h"
#include "WeReadDownloads.h"
#include "WeReadHeaderAction.h"
#include "WeReadSkillClient.h"
#include "WeReadStyle.h"
#include "WeReadTabBar.h"
#include "WifiConfirmActivity.h"
#include "WifiCredentialStore.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/util/ConfirmationActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "activities/weread/WeReadAccountActivity.h"
#include "components/HeaderBackTapTarget.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "components/WeReadProgressDialog.h"
#include "components/icons/readerMenuIcons.h"
#include "fontIds.h"
#include <bobo/sys.h>
namespace {
// Least space between covers, and between a cover and its title.
constexpr int GRID_GAP = 12;

// Covers and the content snapshot outlive the screen: switching tabs inside
// the app comes back to a page that only needs a blit.
reading::ShelfGridCache s_grid;

// Below the status strip: the capsule search field, then the serif 书架
// heading with its 同步 action, as on the official shelf.
int searchTop() { return UITheme::getInstance().getMetrics().topPadding + MainTabs::statusBarHeight + ui::pick(4, 6); }
int sectionTop() { return searchTop() + wrui::kSearchH + wrui::kSectionGap; }

// The cover grid between the heading and the tab bar. Each cover carries a
// one-line title; drawing and hit-testing both read their rects from here.
WeReadShelfGridLayout shelfLayout(const GfxRenderer& renderer) {
  const int font = wrui::headingFont() ? wrui::headingFont() : UI_12_FONT_ID;
  const int top = sectionTop() + renderer.getLineHeight(font) + ui::pick(8, 12) + 1 + ui::pick(6, 8);
  const int caption = renderer.getLineHeight(UI_10_FONT_ID);
  return WeReadCoverUi::gridLayout(renderer, Rect{0, top, renderer.getScreenWidth(), WeReadTabBar::top(renderer) - top},
                                   wrui::kSide, caption, GRID_GAP);
}

// MSB-first rows, bit 0 = ink (freeink::Icon).
void drawIcon(const GfxRenderer& renderer, const freeink::Icon& icon, const int x, const int y) {
  const int rowBytes = (icon.w + 7) / 8;
  for (int row = 0; row < icon.h; ++row) {
    const uint8_t* line = icon.bits + row * rowBytes;
    for (int col = 0; col < icon.w; ++col)
      if (!((line[col >> 3] >> (7 - (col & 7))) & 1)) renderer.drawPixel(x + col, y + row, true);
  }
}
}  // namespace

WeReadShelfActivity::WeReadShelfActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("WeReadShelf", renderer, mappedInput), view_(renderer, s_grid), runner_(renderer) {
  view_.setSource(&source_);
}

void WeReadShelfActivity::onEnter() {
  Activity::onEnter();
  const uint32_t began = bobo::time::millis();
  {
    RenderLock lock;
    wrui::attach(renderer);
  }
  const uint32_t fonts = bobo::time::millis();
  updateLayout();
  loadShelf();
  const uint32_t shelf = bobo::time::millis();
  s_grid.ensure(renderer);
  LOG_DBG("WRSHELF", "enter: render lock + fonts=%lums shelf=%lums grid=%lums", static_cast<unsigned long>(fonts - began),
          static_cast<unsigned long>(shelf - fonts), static_cast<unsigned long>(bobo::time::millis() - shelf));
  requestUpdate();
}

void WeReadShelfActivity::onExit() {
  source_.retain();
  if (extraActive_) WeReadBackground::instance().cancel(extraGeneration_);
  HeaderActionTapTarget::clear();
  source_.close();
  waitingForWifi_ = false;
  if (isSyncing_) {
    runner_.cancel();
    runner_.reset();
    isSyncing_ = false;
  }
  Activity::onExit();
}

void WeReadShelfActivity::updateLayout() { view_.setLayout(shelfLayout(renderer)); }

void WeReadShelfActivity::cancelSync() {
  runner_.cancel();
  runner_.reset();
  if (extraActive_) WeReadBackground::instance().cancel(extraGeneration_);
  extraActive_ = false;
  syncPhase_ = SyncPhase::None;
  isSyncing_ = false;
  waitingForWifi_ = false;
}

void WeReadShelfActivity::finishSync() {
  syncPhase_ = SyncPhase::None;
  isSyncing_ = false;
  {
    // A sync may have written covers that were missing; the kept thumbnails are matched by path only.
    RenderLock lock;
    if (s_grid.covers) s_grid.covers->invalidate();
  }
  markDirty();
  loadShelf();
  requestUpdate();
}

void WeReadShelfActivity::markDirty() { WeReadShelfSource::markDirty(); }

void WeReadShelfActivity::releaseRetained() {
  WeReadShelfSource::releaseRetained();
  // With PSRAM the decoded covers stay (the cover cache's whole buffer, matched by path):
  // the next visit draws them without decoding the page's thumbnails again (~45 ms each).
  // The content snapshot goes: progress labels may change while the app is closed.
  if (bobo::sys::psram_size() > 0)
    s_grid.content.release();
  else
    s_grid.release();
}

void WeReadShelfActivity::turnPage(const int delta) {
  if (view_.turnPage(delta)) requestUpdate();
}

bool WeReadShelfActivity::preventAutoSleep() { return isSyncing_ || waitingForWifi_ || runner_.busy(); }

void WeReadShelfActivity::loadShelf() {
  if (WeReadShelfSource::dirty()) s_grid.content.invalidate();
  if (source_.refresh()) {
    s_grid.content.invalidate();
    view_.reset();
  }
}

void WeReadShelfActivity::requestUpdate(bool immediate) {
  prepareVisibleBooks();
  Activity::requestUpdate(immediate);
}

void WeReadShelfActivity::prepareVisibleBooks() {
  source_.setSyncing(isSyncing_);
  view_.prepare();
}

void WeReadShelfActivity::showChild(std::unique_ptr<Activity> screen) {
  if (!screen) return;
  startActivityForResult(std::move(screen), [this](const ActivityResult&) {
    loadShelf();
    requestUpdate();
  });
}

void WeReadShelfActivity::readBook(const size_t index) { showChild(source_.open(index, renderer, mappedInput)); }

void WeReadShelfActivity::openBook(const size_t index) { showChild(source_.details(index, renderer, mappedInput)); }

void WeReadShelfActivity::startSync(bool networkApproved) {
  if (isSyncing_ || waitingForWifi_) return;
  WeReadShelfSource::markDirty();
  offlineApproved_ = networkApproved && SETTINGS.wereadNetworkMode != CrossPointSettings::WEREAD_NETWORK_ONLINE;

  WeReadStore::Session session;
  const bool signedIn = WeReadStore::loadSession(session) && session.valid();
  if (!signedIn) {
    // Jump to account activity to scan QR code
    startActivityForResult(std::make_unique<WeReadAccountActivity>(renderer, mappedInput),
                           [this](const ActivityResult&) {
                             loadShelf();
                             requestUpdate();
                           });
    return;
  }

  auto proceedSync = [this]() {
    isSyncing_ = true;
    requestUpdate();

    if (bobo::net::online()) {
      statusMessage_ = tr(STR_WEREAD_SYNCING_SHELF);
      syncPhase_ = SyncPhase::Runner;
      runner_.start(WeReadJobRunner::Job::SyncShelf, nullptr, {}, WeReadClient::Operation::ShelfCoverScope::All);
      return;
    }

    WIFI_STORE.loadFromFile();
    if (WIFI_STORE.getCredentialCount() > 0) {
      statusMessage_ = tr(STR_WRX_CONNECTING);
      bobo::net::prepare(renderer);
      auto cred = WIFI_STORE.findCredential(WIFI_STORE.getLastConnectedSsid());
      if (!cred) cred = WIFI_STORE.getCredentialAt(0);
      connectingSsid_ = cred ? cred->ssid : "";
      bobo::net::request();
      wifiConnectStartTime_ = bobo::time::millis();
      waitingForWifi_ = true;
    } else {
      // No Wi-Fi credentials saved: launch Wi-Fi picker
      isSyncing_ = false;
      syncPhase_ = SyncPhase::None;
      auto wifi = makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput, false);
      startActivityForResult(std::move(wifi), [this](const ActivityResult& result) {
        if (!result.isCancelled && bobo::net::online()) {
          startSync(true);
        }
      });
    }
  };

  if (SETTINGS.wereadNetworkMode != CrossPointSettings::WEREAD_NETWORK_ONLINE && !offlineApproved_) {
    startActivityForResult(std::make_unique<WifiConfirmActivity>(renderer, mappedInput),
                           [this, proceedSync](const ActivityResult& result) {
                             if (!result.isCancelled) {
                               offlineApproved_ =
                                   SETTINGS.wereadNetworkMode != CrossPointSettings::WEREAD_NETWORK_ONLINE;
                               proceedSync();
                             }
                           });
    return;
  }

  proceedSync();
}

void WeReadShelfActivity::loop() {
  updateLayout();
  if (WeReadShelfSource::dirty() && !isSyncing_) {
    loadShelf();
    requestUpdate();
  }
  // Queued downloads move on in the background: their tags follow.
  if (const uint32_t revision = WeReadDownloads::revision(); revision != downloadsRevision_) {
    downloadsRevision_ = revision;
    view_.invalidatePrepared();
    s_grid.content.invalidate();
    requestUpdate();
  }
  if (selecting_) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      setSelecting(false);
      return;
    }
    int sx = 0, sy = 0;
    if (mappedInput.wasScreenTapped(sx, sy)) handleSelectTap(sx, sy);
    const auto swipe = mappedInput.wasSwipe();
    if (swipe == MappedInputManager::SwipeDir::Left) turnPage(1);
    if (swipe == MappedInputManager::SwipeDir::Right) turnPage(-1);
    return;
  }
  if (isSyncing_ && !offlineApproved_ && SETTINGS.wereadNetworkMode != CrossPointSettings::WEREAD_NETWORK_ONLINE) {
    cancelSync();
    requestUpdate();
  }
  int tabX = 0, tabY = 0;
  if (mappedInput.wasScreenTapped(tabX, tabY)) {
    int pageDelta = 0;
    if (WeReadTabBar::handleTap(renderer, tabX, tabY, WeReadTab::Shelf, pageDelta)) {
      if (pageDelta && !isSyncing_ && !waitingForWifi_) {
        const int previousPage = view_.page();
        turnPage(pageDelta);
        if (view_.page() != previousPage) haptic_feedback::touchAction();
      }
      return;
    }
    MappedInputManager::injectTap(tabX, tabY);
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (isSyncing_ || waitingForWifi_) {
      cancelSync();
      loadShelf();
      requestUpdate();
      return;
    }
    activityManager.leaveWeRead();
    return;
  }

  if (waitingForWifi_) {
    if (bobo::net::online()) {
      waitingForWifi_ = false;
      WIFI_STORE.setLastConnectedSsid(connectingSsid_);
      statusMessage_ = tr(STR_WEREAD_SYNCING_SHELF);
      syncPhase_ = SyncPhase::Runner;
      requestUpdate();
      runner_.start(WeReadJobRunner::Job::SyncShelf, nullptr, {}, WeReadClient::Operation::ShelfCoverScope::All);
    } else if (bobo::time::millis() - wifiConnectStartTime_ > 15000) {
      waitingForWifi_ = false;
      isSyncing_ = false;
      syncPhase_ = SyncPhase::None;
      requestUpdate();
    }
    return;
  }

  if (isSyncing_) {
    if (syncPhase_ == SyncPhase::Runner) {
      if (runner_.poll()) {
        switch (runner_.state()) {
          case WeReadJobRunner::State::Running: {
            const uint32_t count = runner_.completed();
            const uint32_t total = runner_.total();
            const auto stage = runner_.stage();
            char buf[64];
            if (stage == WeReadClient::Operation::ProgressStage::Preparing) {
              if (total > 0) {
                snprintf(buf, sizeof(buf), tr(STR_WRX_SYNC_INFO_FMT), (unsigned)count, (unsigned)total);
              } else {
                snprintf(buf, sizeof(buf), "%s", tr(STR_WRX_SYNC_SHELF));
              }
            } else if (stage == WeReadClient::Operation::ProgressStage::Images) {
              snprintf(buf, sizeof(buf), tr(STR_WRX_DL_COVERS_FMT), (unsigned)count, (unsigned)total);
            } else if (stage == WeReadClient::Operation::ProgressStage::Packaging) {
              snprintf(buf, sizeof(buf), tr(STR_WRX_THUMBS_FMT), (unsigned)count, (unsigned)total);
            } else if (count > 0) {
              snprintf(buf, sizeof(buf), tr(STR_WEREAD_SHELF_RECEIVED), (unsigned)count);
            } else {
              snprintf(buf, sizeof(buf), "%s", tr(STR_WEREAD_SYNCING_SHELF));
            }
            statusMessage_ = buf;
            requestUpdate();
            break;
          }
          case WeReadJobRunner::State::Succeeded: {
            runner_.reset();
            if (WeReadSkill::Client::getInstance().isAvailable() && bobo::net::online()) {
              auto& shelfIndex = source_.shelfIndex();
              shelfIndex.refresh();
              const uint32_t wrCount = shelfIndex.size(WeReadShelfIndex::Bucket::Books);
              booksNeedingExtra_.clear();
              booksNeedingExtra_.reserve(std::min(wrCount, uint32_t(15)));
              for (uint32_t i = 0; i < wrCount && booksNeedingExtra_.size() < 15; ++i) {
                WeReadStore::ShelfRecord rec;
                if (!shelfIndex.read(WeReadShelfIndex::Bucket::Books, i, rec)) continue;
                const std::string metaPath = WeReadStore::bookDirectory(rec.bookId) + "/meta.json";
                if (!bobo::storage::exists(metaPath.c_str())) booksNeedingExtra_.emplace_back(rec.bookId);
              }
              if (!booksNeedingExtra_.empty()) {
                syncPhase_ = SyncPhase::BookExtras;
                statusMessage_ = tr(STR_WRX_SYNC_EXTRAS);
                requestUpdate();
                return;
              }
            }
            finishSync();
            break;
          }
          case WeReadJobRunner::State::Failed:
          case WeReadJobRunner::State::Cancelled: {
            runner_.reset();
            syncPhase_ = SyncPhase::None;
            isSyncing_ = false;
            requestUpdate();
            break;
          }
          default:
            break;
        }
      }
      return;
    } else if (syncPhase_ == SyncPhase::BookExtras) {
      // One request (POST books) for every book without an intro yet.
      auto& worker = WeReadBackground::instance();
      if (extraActive_ && !worker.busy() && worker.ready()) {
        if (extraGeneration_ == worker.generation()) worker.takeResult();
        extraActive_ = false;
        booksNeedingExtra_.clear();
        s_grid.content.invalidate();
      }
      if (!booksNeedingExtra_.empty() && !extraActive_ && !worker.busy()) {
        std::vector<WeReadSkill::RecommendBook> books(booksNeedingExtra_.size());
        for (size_t i = 0; i < books.size(); ++i) books[i].bookId = booksNeedingExtra_[i];
        extraActive_ = worker.start(WeReadBackground::Job::ShelfExtras, {},
                                    SETTINGS.wereadSyncScope == CrossPointSettings::WEREAD_SYNC_SCOPE_ALL ? 1 : 0,
                                    &books, offlineApproved_);
        if (extraActive_)
          extraGeneration_ = worker.generation();
        else
          booksNeedingExtra_.clear();
      }
      if (extraActive_) {
        char progress[48];
        snprintf(progress, sizeof(progress), "%u / %u", worker.completed(),
                 static_cast<unsigned>(booksNeedingExtra_.size()));
        if (statusMessage_ != progress) {
          statusMessage_ = progress;
          requestUpdate();
        }
        return;
      }
      finishSync();
      return;
    }
  }

  prepareVisibleBooks();
  const int totalItems = view_.count();

  // Swipe handling
  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Left) {
    turnPage(1);
    return;
  }
  if (swipe == MappedInputManager::SwipeDir::Right) {
    turnPage(-1);
    return;
  }

  int tx = 0, ty = 0;
  // A long press opens the book's page; a tap reads it.
  if (mappedInput.wasScreenLongPress(tx, ty)) {
    const int item = view_.itemAt(tx, ty);
    if (item >= 0) {
      view_.setSelected(item);
      haptic_feedback::touchAction(true);
      openBook(static_cast<size_t>(item));
    }
    return;
  }
  if (mappedInput.wasScreenTapped(tx, ty)) {
    if (ty >= searchTop() && ty < searchTop() + wrui::kSearchH) {
      haptic_feedback::touchAction();
      openSearch();
      return;
    }
    if (wrui::contains(syncAction_, tx, ty)) {
      haptic_feedback::touchAction();
      startSync();
      return;
    }
    if (wrui::contains(selectAction_, tx, ty)) {
      haptic_feedback::touchAction();
      setSelecting(true);
      return;
    }

    const int item = view_.itemAt(tx, ty);
    if (item >= 0) {
      view_.setSelected(item);
      haptic_feedback::touchAction();
      readBook(static_cast<size_t>(item));
      return;
    }
  }

  // Key navigation
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (view_.selected() >= 0 && view_.selected() < totalItems) {
      readBook(static_cast<size_t>(view_.selected()));
    }
    return;
  }

  buttonNavigator_.onNext([this, totalItems] {
    if (totalItems > 0) {
      view_.step(1);
      requestUpdate();
    }
  });
  buttonNavigator_.onPrevious([this, totalItems] {
    if (totalItems > 0) {
      view_.step(-1);
      requestUpdate();
    }
  });
}

bool WeReadShelfActivity::isSelected(const std::string& id) const {
  return std::find(selectedIds_.begin(), selectedIds_.end(), id) != selectedIds_.end();
}

void WeReadShelfActivity::toggleSelected(const std::string& id) {
  const auto it = std::find(selectedIds_.begin(), selectedIds_.end(), id);
  if (it == selectedIds_.end())
    selectedIds_.push_back(id);
  else
    selectedIds_.erase(it);
}

void WeReadShelfActivity::setSelecting(const bool on) {
  selecting_ = on;
  selectedIds_.clear();
  s_grid.content.invalidate();
  requestUpdate();
}

bool WeReadShelfActivity::handleSelectTap(const int x, const int y) {
  if (wrui::contains(cancelAction_, x, y)) {
    haptic_feedback::touchAction();
    setSelecting(false);
    return true;
  }
  const auto& list = source_.items();
  if (wrui::contains(selectAllAction_, x, y)) {
    const bool all = selectedIds_.size() == list.size();
    if (!list.empty()) haptic_feedback::touchAction();
    selectedIds_.clear();
    if (!all) {
      selectedIds_.reserve(list.size());
      for (const auto& book : list) selectedIds_.push_back(book.id);
    }
    requestUpdate();
    return true;
  }
  if (!selectedIds_.empty() && wrui::contains(downloadAction_, x, y)) {
    haptic_feedback::touchAction();
    downloadSelected();
    return true;
  }
  if (!selectedIds_.empty() && wrui::contains(deleteAction_, x, y)) {
    haptic_feedback::touchAction();
    deleteSelected();
    return true;
  }
  int pageDelta = 0;
  if (y >= WeReadTabBar::top(renderer)) {
    // The select bar sits where the tab bar's page capsule is: keep paging.
    if (WeReadTabBar::handleTap(renderer, x, y, WeReadTab::Shelf, pageDelta) && pageDelta) {
      const int previousPage = view_.page();
      turnPage(pageDelta);
      if (view_.page() != previousPage) haptic_feedback::touchAction();
    }
    return true;
  }
  const int item = view_.itemAt(x, y);
  if (item < 0 || static_cast<size_t>(item) >= list.size()) return false;
  toggleSelected(list[item].id);
  haptic_feedback::touchAction();
  requestUpdate();
  return true;
}

void WeReadShelfActivity::downloadSelected(const bool networkApproved) {
  if (!networkApproved && SETTINGS.wereadNetworkMode != CrossPointSettings::WEREAD_NETWORK_ONLINE) {
    auto confirm = makeUniqueNoThrow<WifiConfirmActivity>(renderer, mappedInput);
    if (confirm)
      startActivityForResult(std::move(confirm), [this](const ActivityResult& result) {
        if (!result.isCancelled) downloadSelected(true);
      });
    return;
  }
  std::vector<WeReadStore::ShelfRecord> books;
  books.reserve(selectedIds_.size());
  bobo::storage::File shelf;
  uint32_t count = 0;
  if (WeReadStore::openShelf(shelf, count)) {
    WeReadStore::ShelfRecord record;
    for (uint32_t i = 0; i < count; ++i)
      if (WeReadStore::readShelfRecord(shelf, i, record) && isSelected(record.bookId)) books.push_back(record);
  }
  WeReadDownloads::enqueue(books);
  setSelecting(false);
}

void WeReadShelfActivity::deleteSelected() {
  char message[96];
  snprintf(message, sizeof(message), tr(STR_WRUI_DELETE_CONFIRM_FMT), static_cast<unsigned>(selectedIds_.size()));
  auto confirm = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_WRUI_DELETE_DOWNLOADS), message);
  if (!confirm) return;
  startActivityForResult(std::move(confirm), [this](const ActivityResult& result) {
    if (!result.isCancelled)
      for (const auto& id : selectedIds_) WeReadDownloads::deleteDownloaded(id.c_str());
    setSelecting(false);
  });
}

// 选择's bottom bar, over the tab bar: 下载 and 删除下载, each a glyph beside
// its name, both quiet until a book is chosen.
void WeReadShelfActivity::drawSelectBar(const int pages) {
  const int w = renderer.getScreenWidth();
  const int top = WeReadTabBar::top(renderer);
  WeReadTabBar::draw(renderer, WeReadTab::Shelf, view_.page() > 0, view_.page() + 1 < pages);
  // Cover the three tab icons with the two actions; the page capsule stays.
  const int barRight = w - ui::pick(140, 180);
  renderer.fillRect(0, top + 1, barRight, WeReadTabBar::kHeight - 1, false);
  const bool enabled = !selectedIds_.empty();
  const int slotW = (barRight - wrui::kSide) / 2;
  const int h = ui::pick(40, 52);
  const int y = top + (WeReadTabBar::kHeight - h) / 2 - ui::pick(4, 6);
  const freeink::Icon* icons[2] = {&icon_rmenu_cloud_partial, &icon_rmenu_trash};
  const StrId labels[2] = {StrId::STR_WRUI_DOWNLOAD, StrId::STR_WRUI_DELETE_DOWNLOADS};
  Rect* rects[2] = {&downloadAction_, &deleteAction_};
  for (int i = 0; i < 2; ++i) {
    const Rect r{wrui::kSide + i * slotW, y, slotW - ui::pick(8, 10), h};
    *rects[i] = r;
    const char* label = I18N.get(labels[i]);
    const int iconW = icons[i]->w;
    const int contentW = iconW + ui::pick(6, 8) + renderer.getTextWidth(UI_10_FONT_ID, label);
    const int x = r.x + (r.width - contentW) / 2;
    drawIcon(renderer, *icons[i], x, r.y + (r.height - icons[i]->h) / 2);
    renderer.drawText(UI_10_FONT_ID, x + iconW + ui::pick(6, 8),
                      r.y + (r.height - renderer.getLineHeight(UI_10_FONT_ID)) / 2, label);
    if (!enabled) renderer.fillRectDither(r.x, r.y, r.width, r.height, Color::LightGray);
  }
}

void WeReadShelfActivity::openSearch() {
  auto keyboard = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, tr(STR_WR_SEARCH_TITLE), "", 96);
  if (!keyboard) return;
  startActivityForResult(std::move(keyboard), [this](const ActivityResult& result) {
    if (result.isCancelled) return;
    const auto& text = std::get<KeyboardResult>(result.data).text;
    if (text.empty()) return;
    // Search runs on 发现, which shows the results.
    auto discover = makeUniqueNoThrow<WeReadDiscoverActivity>(renderer, mappedInput, text);
    if (discover) activityManager.replaceActivity(std::move(discover));
  });
}

void WeReadShelfActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const int w = renderer.getScreenWidth();
  updateLayout();
  const auto& grid = view_.layout();
  const int pages = view_.pageCount();
  wrui::drawStatus(renderer);
  const uint64_t cacheKey = uint64_t(view_.page()) << 32 | uint64_t(mappedInput.hasTouch() ? 0 : view_.selected());
  const int cacheTop = searchTop();
  if (!selecting_ && !isSyncing_ && !waitingForWifi_ && s_grid.content.restore(renderer, cacheTop, cacheKey)) {
    LOG_DBG("SHLF", "Restored cached tab content");
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    return;
  }
  wrui::drawSearch(renderer, searchTop(), tr(STR_WRUI_SEARCH));
  syncAction_ = selectAction_ = selectAllAction_ = cancelAction_ = Rect{};
  if (selecting_) {
    // 全选 | 已选 n 本 | 取消, over the heading's hairline.
    const int font = UI_12_FONT_ID;
    const int lh = renderer.getLineHeight(font);
    const int y = sectionTop();
    const char* all = selectedIds_.size() == source_.count() ? tr(STR_WRUI_SELECT_NONE) : tr(STR_WRUI_SELECT_ALL);
    const char* cancel = tr(STR_CANCEL);
    char chosen[48];
    snprintf(chosen, sizeof(chosen), tr(STR_WRUI_SELECTED_FMT), static_cast<unsigned>(selectedIds_.size()));
    renderer.drawText(font, wrui::kSide, y, all, true, EpdFontFamily::BOLD);
    renderer.drawCenteredText(font, y, chosen, true, EpdFontFamily::BOLD);
    const int cancelW = renderer.getTextWidth(font, cancel, EpdFontFamily::BOLD);
    renderer.drawText(font, w - wrui::kSide - cancelW, y, cancel, true, EpdFontFamily::BOLD);
    const int pad = ui::pick(10, 12);
    selectAllAction_ = Rect{0, y - pad, wrui::kSide + renderer.getTextWidth(font, all) + pad * 2, lh + pad * 2};
    cancelAction_ = Rect{w - wrui::kSide - cancelW - pad * 2, y - pad, cancelW + wrui::kSide + pad * 2, lh + pad * 2};
    renderer.drawLine(wrui::kSide, y + lh + ui::pick(8, 12), w - wrui::kSide, y + lh + ui::pick(8, 12), 1, true);
  } else {
    // The 书架 heading with 同步 and, as on the official shelf, 选择.
    wrui::drawSection(renderer, sectionTop(), tr(STR_TAB_SHELF), tr(STR_WRUI_SYNC), &syncAction_);
    if (syncAction_.width > 0)
      selectAction_ = wrui::drawPill(renderer, syncAction_.x - ui::pick(8, 10), syncAction_.y + syncAction_.height / 2,
                                     tr(STR_WRUI_SELECT));
  }
  const int lineH = renderer.getLineHeight(UI_10_FONT_ID);
  if (isSyncing_ || waitingForWifi_) {
    const int statusY = grid.top + ui::pick(100, 124);
    renderer.drawCenteredText(UI_10_FONT_ID, statusY, tr(STR_WEREAD_SYNCING_SHELF));
    renderer.drawCenteredText(SMALL_FONT_ID, statusY + lineH + ui::sz(16), statusMessage_.c_str());
  } else {
    view_.draw(!mappedInput.hasTouch(), selecting_ ? &selectedIds_ : nullptr, tr(STR_WEREAD_SHELF_EMPTY));
  }
  if (selecting_) {
    drawSelectBar(pages);
  } else {
    WeReadTabBar::draw(renderer, WeReadTab::Shelf, view_.page() > 0, view_.page() + 1 < pages);
    if (!isSyncing_ && !waitingForWifi_) s_grid.content.save(renderer, cacheTop, cacheKey);
  }
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
