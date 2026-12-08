#include "HomeActivity.h"
#include "apps/WeReadInstall.h"
#include "reading/WeReadBookPath.h"
#include <bobo/time.h>
#include <ArduinoJson.h>
#include <BoardConfig.h>
#include <ComicBook.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <Memory.h>
#include <SdPaths.h>
#include <WeReadStore.h>
#include <bobo/net_wifi.h>
#include "planner/PlannerTable.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>

#include "CrossPointSettings.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include <bobo/net.h>
#include "RecentBooksStore.h"
#include "activities/ai/SecretaryActivities.h"
#include "activities/planner/CapsuleVaultActivity.h"
#include "activities/planner/JournalActivity.h"
#include "activities/planner/PlannerItemActivity.h"
#include "activities/settings/BoBoAccountActivity.h"
#include "activities/settings/FontDownloadActivity.h"
#include "activities/settings/SystemFontActivity.h"
#include "activities/util/ConfirmationActivity.h"
#include "activities/weread/WeReadBackground.h"
#include "activities/weread/WeReadBookActivity.h"
#include "activities/weread/WeReadCoverUi.h"
#include "ai/CapsuleQueue.h"
#include "apps/AppLauncher.h"
#include "apps/AppEngines.h"
#include "apps/AppRegistry.h"
#include "activities/util/FrontlightPanelActivity.h"
#include "components/ButtonDevice.h"
#include "components/MainTabBarHelper.h"
#include "components/OptionPopup.h"
#include "components/UITheme.h"
#include "fonts/FontGuide.h"
#include "fonts/SystemFont.h"
#include "pomodoro/Pomodoro.h"
#include "reading/LibraryEvents.h"
#include "reading/LocalShelfSource.h"
#include "util/BookProgress.h"
#include "util/TimeUtils.h"
#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
namespace {
constexpr size_t kMaxNextBooks = 4;
// The overview refreshes on entry when older than this while Wi-Fi is up, and
// brings Wi-Fi up for it when older than the second limit.
constexpr uint32_t kStaleSeconds = 10 * 60;
constexpr uint32_t kWifiStaleSeconds = 30 * 60;
// Sitting on the page with Wi-Fi up, reminder cards arrive within this.
constexpr uint32_t kPollMs = 10 * 60 * 1000;

// When the overview was last fetched, kept across the page's instances (every
// tab switch builds a new one); a deep sleep resets it with the chip.
uint32_t lastFetchMs = 0;
// The focus slot's carousel page, kept the same way (resetCarousel()).
int carouselIndex = 0;

bool findShelfRecord(const char* bookId, WeReadStore::ShelfRecord& out) {
  bobo::storage::File shelf;
  uint32_t count = 0;
  if (!WeReadStore::openShelf(shelf, count)) return false;
  for (uint32_t i = 0; i < count; ++i) {
    if (WeReadStore::readShelfRecord(shelf, i, out) && strncmp(out.bookId, bookId, sizeof(out.bookId)) == 0)
      return true;
  }
  return false;
}

// A local book's percent takes a parse of its metadata (the bulk of a Home
// entry). It is kept with the progress.bin bytes it came from, so an entry only
// re-reads those few bytes, and any writer of the position (the reader, KOReader
// sync, the cloud position, a reset) invalidates it. 微信读书 books read two
// small progress files and are not kept.
struct LocalProgress {
  std::string path;
  std::array<uint8_t, 10> saved;
  int savedSize;
  int progress;
};
std::vector<LocalProgress> localProgress;

int recentProgress(const std::string& path, const bool shelfBook) {
  if (shelfBook) return loadBookProgress(path);
  std::array<uint8_t, 10> saved{};
  int savedSize = -1;
  const std::string savedPath = reading::bookCachePath(path) + "/progress.bin";
  // One walk of the path: open() fails quietly for a book without a saved place.
  if (bobo::storage::File file = bobo::storage::open(savedPath.c_str())) savedSize = file.read(saved.data(), saved.size());
  auto known = std::find_if(localProgress.begin(), localProgress.end(),
                            [&path](const LocalProgress& entry) { return entry.path == path; });
  if (known != localProgress.end() && known->savedSize == savedSize && known->saved == saved) return known->progress;
  const int progress = loadBookProgress(path);
  if (known != localProgress.end()) {
    known->saved = saved;
    known->savedSize = savedSize;
    known->progress = progress;
  } else {
    if (localProgress.size() >= 2 * (kMaxNextBooks + 1)) localProgress.erase(localProgress.begin());
    localProgress.push_back({path, saved, savedSize, progress});
  }
  return progress;
}

// The files loadBooks() reads, directly or through the stores, for
// HalStorage::changeCount(): the 微信读书 tree (shelf, progress, path maps, its
// books), every book's progress.bin, and the library outside /.bobo (a book
// removed or replaced). The recent list is compared in memory, so settings,
// recent.json, logs, posters and cover thumbnails never invalidate the list.
bool homeReads(const char* path) {
  const std::string_view p(path);
  if (p.starts_with(BOBO_SD_WEREAD_DIR "/")) return true;
  if (p.ends_with("/progress.bin") || p.ends_with("/progress.bin.tmp")) return true;
  return !p.starts_with(BOBO_SD_DATA_DIR "/") && p != sdpaths::kDataDir;
}

// HomeActivity::loadBooks()'s last list and what it was derived from.
struct BooksCache {
  bool valid = false;
  bool weReadInstalled = false;
  uint32_t engineRevision = 0;
  uint32_t stamp = 0;  // HalStorage::changeCount() before it was built
  std::vector<RecentBook> recents;
  std::vector<HomeBook> books;
};
BooksCache booksCache;

bool sameRecents(const std::vector<RecentBook>& a, const std::vector<RecentBook>& b) {
  return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const RecentBook& x, const RecentBook& y) {
           return x.path == y.path && x.title == y.title && x.author == y.author && x.coverBmpPath == y.coverBmpPath &&
                  x.app == y.app && x.ref == y.ref && x.progress == y.progress;
         });
}

HomeBook fromRecord(const WeReadStore::ShelfRecord& record) {
  HomeBook book;
  book.title = record.title;
  book.author = record.author;
  book.bookId = record.bookId;
  book.progress = record.progressPerMille > 0 ? static_cast<int>(record.progressPerMille / 10) : -1;
  return book;
}
}  // namespace

void HomeActivity::loadBooks(std::vector<HomeBook>& books) {
  // Nothing this list is built from changed on the card since the last one
  // (HalStorage::changeCount with homeReads: the shelf, the progress files, the book
  // files, a removed folder, a USB drive session) and the recent list is the same in
  // memory: the list still holds. The stamp is taken before any read.
  bobo::storage::setChangeFilter(homeReads);
  const uint32_t stamp = bobo::storage::changeCount();
  const bool installed = weread::installed();
  const auto engineRevision = apps::engines::catalogRevision();
  if (booksCache.valid && booksCache.weReadInstalled == installed &&
      booksCache.engineRevision == engineRevision && booksCache.stamp == stamp &&
      sameRecents(booksCache.recents, RECENT_BOOKS.getBooks())) {
    books = booksCache.books;
    return;
  }
  books.clear();
  books.reserve(1 + kMaxNextBooks);
  const uint32_t began = bobo::time::millis();
  if (RECENT_BOOKS.pruneMissing()) RECENT_BOOKS.saveToFile();
  const uint32_t prunedAt = bobo::time::millis();
  std::vector<HomeBook> recents;
  bool sampledEngines = false;
  apps::engines::FormatMask extraFormats = 0;
  for (const RecentBook& recent : RECENT_BOOKS.getBooks()) {
    if (recents.size() > kMaxNextBooks) break;
    if (!installed && reading::isWeReadBookPath(recent.path)) continue;
    HomeBook book;
    book.title = recent.title;
    book.author = recent.author;
    book.path = recent.path;
    book.coverBmp = recent.coverBmpPath;
    book.app = recent.app;
    book.ref = recent.ref;
    if (recentbooks::isAppEntry(recent)) {
      // An app's own entry (API 8 home.books): its title, cover BMP and progress as the app put them.
      book.progress = recent.progress;
      recents.push_back(std::move(book));
      continue;
    }
    char id[64] = {};
    if (installed && reading::isWeReadBookPath(recent.path) && WeReadStore::findBookIdForPath(recent.path, id, sizeof(id))) book.bookId = id;
    const auto format = apps::engines::formatOf(recent.path);
    if (!id[0] && apps::engines::engineOnly(format) && !comic::isImageFolder(recent.path)) {
      if (!sampledEngines) {
        extraFormats = apps::engines::installedExtraFormats();
        sampledEngines = true;
      }
      if (!(extraFormats & apps::engines::formatBit(format)) || !apps::engines::publicBookPath(recent.path)) continue;
      book.title = FsHelpers::getFileNameWithoutExtension(std::string_view(recent.path));
      book.coverBmp.clear();  // Never probe for or build an EPUB thumbnail.
      book.progress = recent.progress;
      recents.push_back(std::move(book));
      continue;
    }
    if (!id[0]) {
      // A local book (BoBo阅读): the library grid's thumbnail and, for an EPUB, its
      // Home-size one (TodayHomeUi::drawBookCover). recent.coverBmpPath is Epub's
      // thumb_[HEIGHT] template, which nothing resolves or builds any more.
      book.coverBmp = reading::LocalShelfSource::coverPathFor(recent.path);
      if (FsHelpers::hasEpubExtension(std::string_view(recent.path)))
        book.coverThumb = sdpaths::epubCacheDir(recent.path) + "/thumb_[HEIGHT].bmp";
    }
    // A book a reading engine opened shows the engine's progress.
    book.progress = !recent.app.empty() && recent.progress >= 0 ? recent.progress : recentProgress(recent.path, id[0] != 0);
    recents.push_back(std::move(book));
  }
  if (!recents.empty()) books.push_back(recents.front());
  const uint32_t recentsAt = bobo::time::millis();

  // The next books: unfinished ones on the 微信读书 shelf, most recently
  // opened first; the other recent books when the shelf has none.
  auto record = installed ? makeUniqueNoThrow<WeReadStore::ShelfRecord>() : nullptr;
  bobo::storage::File shelf;
  uint32_t count = 0;
  if (record && WeReadStore::openShelf(shelf, count)) {
    struct Pick {
      uint32_t time = 0;
      uint32_t index = UINT32_MAX;
    };
    std::array<Pick, kMaxNextBooks + 1> picks{};
    const std::string current = books.empty() ? std::string() : books.front().bookId;
    for (uint32_t i = 0; i < count; ++i) {
      if (!WeReadStore::readShelfRecord(shelf, i, *record) || record->finished || current == record->bookId) continue;
      Pick pick{record->readUpdateTime, i};
      for (auto& slot : picks) {
        if (slot.index == UINT32_MAX || pick.time > slot.time) std::swap(slot, pick);
        if (pick.index == UINT32_MAX) break;
      }
    }
    for (const Pick& pick : picks) {
      if (pick.index == UINT32_MAX || books.size() > kMaxNextBooks) break;
      if (!WeReadStore::readShelfRecord(shelf, pick.index, *record)) continue;
      books.push_back(fromRecord(*record));
    }
  }
  for (size_t i = 1; i < recents.size() && books.size() <= kMaxNextBooks; ++i) {
    const bool listed = std::any_of(books.begin(), books.end(), [&](const HomeBook& b) {
      return (!b.bookId.empty() && b.bookId == recents[i].bookId) || (!b.path.empty() && b.path == recents[i].path);
    });
    if (!listed) books.push_back(recents[i]);
  }
  // A current book without local progress takes the shelf's.
  if (!books.empty() && books.front().progress < 0 && !books.front().bookId.empty() && record &&
      findShelfRecord(books.front().bookId.c_str(), *record) && record->progressPerMille > 0)
    books.front().progress = static_cast<int>(record->progressPerMille / 10);
  booksCache = {true, installed, engineRevision, stamp, RECENT_BOOKS.getBooks(), books};
  LOG_DBG("HOME", "books: prune=%lums recents=%lums shelf=%lums", static_cast<unsigned long>(prunedAt - began),
          static_cast<unsigned long>(recentsAt - prunedAt), static_cast<unsigned long>(bobo::time::millis() - recentsAt));
}

void HomeActivity::resetCarousel() { carouselIndex = 0; }

HomeActivity::HomeActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const bool cleanInitialRefresh)
    : Activity("Home", renderer, mappedInput), cleanInitialRefresh(cleanInitialRefresh) {}

HomeActivity::~HomeActivity() = default;

bool HomeActivity::pickerOpen() const { return popup_ && popup_->isActive(); }

namespace {
// planner::tableSyncs() when the overview was last fetched: after a later sync the cloud holds
// changes (this device's own taps among them) the overview does not show yet.
uint32_t fetchedSyncs = 0;

// Taps still queued for the cloud are newer than any overview.
void settle(planner::Today& today) {
  if (!planner::pendingOps()) return;
  if (today.hasFocus) planner::overlay(today.focus);
  for (auto* rows : {&today.taskRows, &today.eventRows})
    for (auto& row : *rows) planner::overlay(row);
}
}  // namespace

void HomeActivity::onEnter() {
  Activity::onEnter();
  ui_ = makeUniqueNoThrow<TodayHomeUi>(renderer);
  popup_ = makeUniqueNoThrow<OptionPopup>();
  if (!ui_) {
    LOG_ERR("HOME", "OOM: Today page");
    return;
  }
  const uint32_t t0 = bobo::time::millis();
  std::vector<HomeBook> books;
  engineRevision_ = apps::engines::catalogRevision();
  loadBooks(books);
  recentRevision_ = RECENT_BOOKS.revision();
  weReadBooksVisible_ = booksCache.weReadInstalled;
  ui_->setBooks(std::move(books));
  const uint32_t t1 = bobo::time::millis();
  // Straight into the page: a Today is too large for the main loop's stack.
  planner::loadToday(ui_->today());
  settle(ui_->today());
  LOG_DBG("HOME", "enter: books=%lums today=%lums", static_cast<unsigned long>(t1 - t0),
          static_cast<unsigned long>(bobo::time::millis() - t1));
  const bool bound = planner::accountBound();
  ui_->setPlan(bound ? TodayHomeUi::Plan::Ready : TodayHomeUi::Plan::SignedOut);
  ui_->setLower(SETTINGS.todayLower);
  ui_->setCarouselIndex(carouselIndex);
  pomoGen_ = pomodoro::generation();
  selected_ = 0;
  requestUpdate();
  const bool behind = fetchedSyncs != planner::tableSyncs();
  if (bound && (behind || stale(kStaleSeconds) || !ui_->today().valid)) refresh(behind || stale(kWifiStaleSeconds));
}

void HomeActivity::onExit() {
  // Drop obsolete GETs; accepted actions finish on the shared worker.
  job_.reset();
  // A thumbnail still building is published only complete (staged, then renamed).
  if (localCoverActive_) WeReadBackground::instance().cancel(localCoverGeneration_);
  localCoverActive_ = false;
  refreshPending_ = false;
  if (popup_) popup_->dismiss();
  Activity::onExit();
  ui_.reset();
}

bool HomeActivity::stale(const uint32_t maxAgeSeconds) const {
  if (lastFetchMs && bobo::time::millis() - lastFetchMs < maxAgeSeconds * 1000UL) return false;
  const auto& today = ui_->today();
  const uint32_t now = TimeUtils::getCurrentValidTimestamp();
  return !today.valid || !now || today.ts == 0 || now < today.ts || now - today.ts > maxAgeSeconds;
}

void HomeActivity::refresh(const bool startWifi, const bool userRequest) {
  if (job_ || !ui_) return;
  if (!bobo::net::online()) {
    if (!startWifi) {
      if (!ui_->today().valid) ui_->setPlan(TodayHomeUi::Plan::Offline);
      requestUpdate();
      return;
    }
  }
  lastAdmission_ = bobo::time::millis();
  if (userRequest) bobo::net::noteUserRequest();
  job_ = planner::start("GET", "today", {}, planner::kTodayCache);
  refreshPending_ = !job_;
  jobKind_ = JobKind::Refresh;
  ui_->setPlan(TodayHomeUi::Plan::Loading);
  requestUpdate();
}

bool HomeActivity::canAct() const { return ui_ && (!job_ || jobKind_ == JobKind::Refresh); }

bool HomeActivity::actBody(const std::string& path, const std::string& body) {
  if (!canAct()) {
    ui_->setNotice(tr(STR_TODAY_SAVING));
    requestUpdate();
    return false;
  }
  // An action outranks a background refresh; the refresh after it covers both.
  job_.reset();
  refreshPending_ = false;
  job_ = planner::start("POST", path, body);
  jobKind_ = job_ ? JobKind::Action : JobKind::None;
  ui_->setNotice(job_ ? std::string() : std::string(tr(STR_PLANNER_FAILED)));
  if (ui_->plan() == TodayHomeUi::Plan::Loading) ui_->setPlan(TodayHomeUi::Plan::Ready);
  requestUpdate();
  return static_cast<bool>(job_);
}

void HomeActivity::pumpJob() {
  if (refreshPending_ && !job_ && bobo::time::millis() - lastAdmission_ >= 1000) refresh(true);
  if (!job_ || !job_->done.load()) return;
  const planner::JobPtr job = std::move(job_);
  const JobKind kind = jobKind_;
  jobKind_ = JobKind::None;
  if (kind == JobKind::Action) {
    // Routine success stays quiet; a refusal (409 "这件事已经不用了。") is the notice.
    ui_->setNotice(job->ok() ? std::string() : job->errorText());
    // The overview changes with every action: fetch it again.
    refresh(true);
    return;
  }
  lastFetchMs = bobo::time::millis();
  fetchedSyncs = planner::tableSyncs();
  // Parsed off the stack (a Today is ~1 KB), then moved into the page.
  auto fresh = job->ok() ? makeUniqueNoThrow<planner::Today>() : nullptr;
  if (fresh && planner::parseToday(job->doc.as<JsonVariantConst>(), *fresh)) {
    settle(*fresh);
    ui_->setToday(std::move(*fresh));
    ui_->setPlan(TodayHomeUi::Plan::Ready);
  } else if (job->status == 403) {
    ui_->setPlan(TodayHomeUi::Plan::SignedOut);
  } else {
    ui_->setPlan(job->offline ? TodayHomeUi::Plan::Offline : TodayHomeUi::Plan::Failed);
    if (ui_->today().valid) ui_->setNotice(job->errorText());
  }
  refreshPending_ = false;
  requestUpdate();
}

void HomeActivity::buildPendingCover() {
  if (!firstRenderDone) return;
  if (localCoverActive_ || !pendingCover_.bookPath.empty()) {
    buildLocalCover();
    return;
  }
  if (pendingCover_.bookDir.empty()) return;
  const TodayHomeUi::PendingCover cover = std::move(pendingCover_);
  pendingCover_ = {};
  if (std::find(failedCovers_.begin(), failedCovers_.end(), cover.bookDir) != failedCovers_.end()) return;
  if (weread::installed() && WeReadCoverUi::buildLargeCover(cover.bookDir, cover.width, cover.height))
    requestUpdate();
  else
    failedCovers_.push_back(cover.bookDir);
}

// A local EPUB's slot-size thumbnail, built on the shared background worker as the
// library grid builds its covers (Job::LocalCovers, here at the slot's height); Home
// redraws once it is there. One at a time; one that fails is not asked for again
// while the page is up.
void HomeActivity::buildLocalCover() {
  auto& worker = WeReadBackground::instance();
  if (localCoverActive_) {
    if (worker.busy() || (!worker.ready() && worker.generation() == localCoverGeneration_)) return;
    if (worker.generation() == localCoverGeneration_) worker.takeResult();
    localCoverActive_ = false;
    if (bobo::storage::exists(localCoverPath_.c_str()))
      requestUpdate();
    else
      failedCovers_.push_back(localCoverPath_);
    return;
  }
  if (worker.busy()) return;  // kept: asked again once the worker is free
  const TodayHomeUi::PendingCover cover = std::move(pendingCover_);
  pendingCover_ = {};
  if (std::find(failedCovers_.begin(), failedCovers_.end(), cover.thumbPath) != failedCovers_.end()) return;
  std::vector<WeReadSkill::RecommendBook> books(1);
  books[0].bookId = cover.bookPath;
  books[0].coverUrl = cover.thumbPath;
  localCoverActive_ = worker.start(WeReadBackground::Job::LocalCovers, {}, cover.height, &books);
  if (!localCoverActive_) {
    failedCovers_.push_back(cover.thumbPath);
    return;
  }
  localCoverGeneration_ = worker.generation();
  localCoverPath_ = cover.thumbPath;
}

void HomeActivity::openBook(const int index) {
  const auto& books = ui_->books();
  if (index < 0 || index >= static_cast<int>(books.size())) return;
  const HomeBook& book = books[index];
  if (!weread::installed() && (!book.bookId.empty() || reading::isWeReadBookPath(book.path))) return;
  // An app's own entry (API 8 home.books): the app opens with the entry's ref.
  if (!book.app.empty() && book.path.rfind("app:", 0) == 0) {
    const apps::AppInfo* app = apps::registry().find(book.app);
    if (!app) return;
    apps::LaunchContext launch;
    launch.fromHome = true;
    launch.ref = book.ref;
    auto screen = apps::makeAppActivity(*app, renderer, mappedInput, std::move(launch));
    if (!screen) return;
    startActivityForResult(std::move(screen), [this](const ActivityResult&) {
      refresh(false);
      requestUpdate();
    });
    return;
  }
  // A locally cached book opens straight into the reader (or the reading engine that last opened it).
  if (!book.path.empty()) {
    bobo::storage::File f = bobo::storage::open(book.path.c_str());
    const bool engineFormat = apps::engines::engineOnly(apps::engines::formatOf(book.path));
    const bool valid = f && (engineFormat ? (f.isDirectory() || f.fileSize() > 0) : f.fileSize() > 16);
    if (f) f.close();
    if (valid) {
      activityManager.goToReader(book.path, true, ActivityManager::ReaderEntry::Open, book.title.c_str(), book.app);
      return;
    }
  }
  // Not downloaded yet: its book page.
  if (!weread::installed()) return;
  char bookId[64] = {};
  if (!book.bookId.empty())
    snprintf(bookId, sizeof(bookId), "%s", book.bookId.c_str());
  else if (!reading::isWeReadBookPath(book.path) || !WeReadStore::findBookIdForPath(book.path, bookId, sizeof(bookId)))
    return;
  auto record = makeUniqueNoThrow<WeReadStore::ShelfRecord>();
  if (!record || !findShelfRecord(bookId, *record)) return;
  startActivityForResult(std::make_unique<WeReadBookActivity>(renderer, mappedInput, *record),
                         [this](const ActivityResult&) { requestUpdate(); });
}

void HomeActivity::openItem(const std::string& id) {
  if (id.empty()) return;
  auto page = makeUniqueNoThrow<PlannerItemActivity>(renderer, mappedInput, id);
  if (!page) return;
  startActivityForResult(std::move(page), [this](const ActivityResult& result) {
    if (!result.isCancelled) refresh(true);
    requestUpdate();
  });
}

void HomeActivity::openThread(const std::string& id) {
  if (id.empty()) return;
  // BoBo's question as Today has it: the page shows it (and takes the answer) before the thread is cached.
  std::string title;
  agent::secretary::Thread seed;
  uint64_t question = 0;
  const planner::Today& today = ui_->today();
  for (const planner::Ask& ask : today.asks) {
    if (ask.id != id) continue;
    title = ask.title;
    question = ask.messageId;
    if (!question) break;  // without the message id there is nothing to answer here
    seed.itemId = id;
    seed.title = ask.title;
    seed.turn = "me";
    agent::secretary::ThreadMessage& asked = seed.messages.emplace_back();
    asked.id = ask.messageId;
    asked.fromBoBo = true;
    asked.text = ask.question;
    asked.time = ask.time;
    asked.choices.reserve(ask.choices.size());
    for (const planner::Option& choice : ask.choices) asked.choices.emplace_back(choice.key, choice.label);
    break;
  }
  for (const auto* rows : {&today.taskRows, &today.eventRows})
    for (const auto& row : *rows)
      if (title.empty() && row.id == id) title = row.title;
  auto page = makeUniqueNoThrow<SecretaryThreadActivity>(renderer, mappedInput, id, title, std::move(seed));
  if (!page) return;
  startActivityForResult(std::move(page), [this, id, question](const ActivityResult&) {
    // Answered there: the question leaves Today now (the next overview from the cloud agrees).
    agent::secretary::Reply reply;
    if (question && agent::secretary::localReply(id, reply) && reply.expected == question) {
      RenderLock lock;  // result handlers run unlocked; render() reads the rows
      auto& asks = ui_->today().asks;
      asks.erase(std::remove_if(asks.begin(), asks.end(), [&](const planner::Ask& a) { return a.id == id; }),
                 asks.end());
    }
    requestUpdate();
  });
}

void HomeActivity::openAskInbox() {
  auto page = makeUniqueNoThrow<SecretaryInboxActivity>(renderer, mappedInput);
  if (!page) return;
  startActivityForResult(std::move(page), [this](const ActivityResult&) { requestUpdate(); });
}

void HomeActivity::openApp(const char* id) {
  const apps::AppInfo* app = apps::registry().find(id);
  if (!app) return;
  auto screen = apps::makeAppActivity(*app, renderer, mappedInput);
  if (!screen) return;
  startActivityForResult(std::move(screen), [this](const ActivityResult&) {
    {
      // Result handlers run unlocked; render() reads the module. The launch
      // reordered the recent apps (and the app may have installed others).
      RenderLock lock;
      ui_->setLower(SETTINGS.todayLower);
    }
    refresh(false);
    requestUpdate();
  });
}

void HomeActivity::openLowerPicker() {
  // In CrossPointSettings::TODAY_LOWER order.
  static constexpr StrId kOptions[] = {StrId::STR_HOME3_LOWER_SCHEDULE, StrId::STR_HOME3_LOWER_APPS,
                                       StrId::STR_HOME3_LOWER_READING, StrId::STR_HOME3_LOWER_POMODORO};
  static_assert(sizeof(kOptions) / sizeof(kOptions[0]) == CrossPointSettings::TODAY_LOWER_COUNT);
  if (!popup_) return;
  const int current = SETTINGS.todayLower < CrossPointSettings::TODAY_LOWER_COUNT ? SETTINGS.todayLower : 0;
  popup_->show(StrId::STR_HOME3_LOWER_PICKER, kOptions, CrossPointSettings::TODAY_LOWER_COUNT, current,
               [this](const int index) {
                 if (index < 0 || index >= CrossPointSettings::TODAY_LOWER_COUNT) return;
                 SETTINGS.todayLower = static_cast<uint8_t>(index);
                 SETTINGS.saveToFile();
                 // The popup reports from loop(), which runs under the render lock.
                 ui_->setLower(SETTINGS.todayLower);
                 selected_ = 0;
                 requestUpdate();
               });
  requestUpdate();
}

void HomeActivity::stepCarousel(const int direction) {
  const int count = ui_->carouselCount();
  if (count < 2) return;
  carouselIndex = (ui_->carouselIndex() + direction + count) % count;
  ui_->setCarouselIndex(carouselIndex);
  requestUpdate();
}

void HomeActivity::openFocusPicker() {
  // 自动 / 正在读 / 先做这一件 / BoBo 今日, in CrossPointSettings::TODAY_FOCUS order.
  static constexpr StrId kOptions[] = {StrId::STR_TODAY_FOCUS_AUTO, StrId::STR_TODAY_READING, StrId::STR_TODAY_FOCUS,
                                       StrId::STR_TODAY_BRIEF_TODAY};
  static_assert(sizeof(kOptions) / sizeof(kOptions[0]) == CrossPointSettings::TODAY_FOCUS_COUNT);
  if (!popup_) return;
  const int current = SETTINGS.todayFocus < CrossPointSettings::TODAY_FOCUS_COUNT ? SETTINGS.todayFocus : 0;
  popup_->show(StrId::STR_TODAY_FOCUS_PICKER, kOptions, CrossPointSettings::TODAY_FOCUS_COUNT, current,
               [this](const int index) {
                 if (index < 0 || index >= CrossPointSettings::TODAY_FOCUS_COUNT) return;
                 SETTINGS.todayFocus = static_cast<uint8_t>(index);
                 SETTINGS.saveToFile();
                 requestUpdate();
               });
  requestUpdate();
}

void HomeActivity::handleHit(const TodayHomeUi::Hit& hit) {
  using Kind = TodayHomeUi::HitKind;
  auto& today = ui_->today();
  // The row in the snapshot (focus, events, tasks) a target acts on.
  auto each = [&](const std::string& id, auto&& edit) {
    if (today.hasFocus && today.focus.id == id) edit(today.focus);
    for (auto* rows : {&today.taskRows, &today.eventRows})
      for (auto& row : *rows)
        if (row.id == id) edit(row);
  };
  switch (hit.kind) {
    case Kind::Book:
      openBook(hit.index);
      break;
    case Kind::OpenShelf:
      openApp(weread::installed() ? "weread" : "boboread");
      break;
    case Kind::CardOption: {
      JsonDocument body;
      body["option"] = hit.key;
      std::string text;
      serializeJson(body, text);
      actBody("reminders/" + hit.id, text);
      break;
    }
    // Items change in the device's table at once (planner/PlannerTable.h); the cloud hears of it with the next sync.
    case Kind::FocusStart:
      each(hit.id, [](planner::Row& row) {
        row.status = "doing";
        row.startedAt = TimeUtils::getCurrentValidTimestamp();
      });
      planner::act(hit.id, "doing");
      requestUpdate();
      break;
    case Kind::FocusPutDown:
      each(hit.id, [](planner::Row& row) {
        row.status = "todo";
        row.startedAt = 0;
      });
      planner::act(hit.id, "putDown");
      requestUpdate();
      break;
    case Kind::FocusDone:
    case Kind::RowCheck:
      each(hit.id, [](planner::Row& row) { row.status = "done"; });
      planner::act(hit.id, "done");
      requestUpdate();
      break;
    case Kind::JobOpen: {
      // BoBo's 早报 / 晚报: its words once delivered (a job is not an item to open).
      const planner::Row* job = nullptr;
      for (const auto* rows : {&today.jobRows, &today.taskRows, &today.eventRows})
        for (const auto& row : *rows)
          if (!job && row.id == hit.id && !row.text.empty()) job = &row;
      if (!job || !popup_) break;
      const char* options[] = {tr(STR_TASKS_ACCEPT)};
      popup_->showMessage(job->title.c_str(), job->text.c_str(), options, 1, 0, nullptr);
      requestUpdate();
      break;
    }
    case Kind::FocusOpen:
    case Kind::RowOpen:
      openItem(hit.id);
      break;
    case Kind::ThreadOpen:
      openThread(hit.id);
      break;
    case Kind::AskInbox:
      openAskInbox();
      break;
    case Kind::SeeAll:
      activityManager.goToMainTab(MainTab::Tasks);
      break;
    case Kind::Capsules:
      openApp("capsules");
      break;
    case Kind::Journal:
      openApp("journal");
      break;
    case Kind::Refresh:
      ui_->setNotice({});
      refresh(true, true);
      break;
    case Kind::App:
      openApp(hit.id.c_str());
      break;
    case Kind::OpenApps:
      activityManager.goToMainTab(MainTab::Apps);
      break;
    case Kind::PomoStart:
      pomodoro::start();
      requestUpdate();
      break;
    case Kind::PomoPause:
      pomodoro::pause();
      requestUpdate();
      break;
    case Kind::PomoResume:
      pomodoro::resume();
      requestUpdate();
      break;
    case Kind::PomoStop:
      pomodoro::stop();
      requestUpdate();
      break;
    case Kind::PomoOpen:
      openApp("pomodoro");
      break;
    case Kind::SignIn: {
      auto account = makeUniqueNoThrow<BoBoAccountActivity>(renderer, mappedInput);
      if (!account) break;
      startActivityForResult(std::move(account), [this](const ActivityResult&) {
        if (planner::accountBound()) {
          ui_->setPlan(TodayHomeUi::Plan::Ready);
          refresh(true);
        }
        requestUpdate();
      });
      break;
    }
    case Kind::None:
      break;
  }
}

void HomeActivity::tick() {
  // While the page is up and awake: the clock bands repaint on their own
  // (status strip and focus timer each minute, the time grid each quarter).
  if (!firstRenderDone || pickerOpen() || tickBands_.load()) return;
  // A band repaint holds the panel ~0.5 s: not while the user is at it (the bands
  // follow once input pauses, a few seconds late at most).
  constexpr uint32_t kQuietMs = 3000;
  if (HalDisplay::lastInputAt() && bobo::time::millis() - HalDisplay::lastInputAt() < kQuietMs) return;
  const uint8_t bands = ui_->dueBands();
  if (!bands) return;
  tickBands_.store(bands);
  Activity::requestUpdate();
}

void HomeActivity::loop() {
  if (!ui_) return;
  // Child activities can update their recents, install/uninstall WeRead or change reading engines
  // while Home is covered.
  const auto revision = apps::engines::catalogRevision();
  if (weReadBooksVisible_ != weread::installed() || revision != engineRevision_ ||
      recentRevision_ != RECENT_BOOKS.revision()) {
    engineRevision_ = revision;
    std::vector<HomeBook> books;
    loadBooks(books);
    recentRevision_ = RECENT_BOOKS.revision();  // after loadBooks: its prune may bump it
    weReadBooksVisible_ = booksCache.weReadInstalled;
    ui_->setBooks(std::move(books));
    pendingCover_ = {};
    failedCovers_.clear();
    requestUpdate();
    return;
  }
  // Home is where every path lands (a silent restart, the guide left early): the
  // system font's screen first while it is missing.
  if (sysfont::gateNeeded()) {
    SystemFontActivity::openGate(renderer, mappedInput);
    return;
  }
  // The first time on Wi-Fi: offer the library's recommended reading fonts, once.
  if (fontguide::due()) {
    fontguide::markShown();
    startActivityForResult(
        makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_FONTGUIDE_TITLE), tr(STR_FONTGUIDE_BODY)),
        [this](const ActivityResult& result) {
          if (result.isCancelled) {
            requestUpdate();
            return;
          }
          startActivityForResult(makeUniqueNoThrow<FontDownloadActivity>(renderer, mappedInput, /*openRecommended=*/true),
                                 [this](const ActivityResult&) { requestUpdate(); });
        });
    return;
  }
  pumpJob();
  buildPendingCover();
  // The cloud's table came back with this page's taps in it: fetch the overview that follows from it.
  if (!job_ && !refreshPending_ && fetchedSyncs != planner::tableSyncs() && bobo::net::online() &&
      planner::accountBound())
    refresh(false);
  // Wi-Fi often comes up after the page (boot, wake): fetch then, and poll while it stays up.
  if (!job_ && !refreshPending_ && bobo::net::online() && planner::accountBound() &&
      (lastFetchMs ? bobo::time::millis() - lastFetchMs > kPollMs : stale(kStaleSeconds)))
    refresh(false);

  if (pickerOpen()) {
    popup_->handleInput(mappedInput, [this] { requestUpdate(); });
    return;
  }
  // The 番茄钟 moved on (a phase ended, its app or a serial command changed it):
  // its pages and panel change with it.
  if (const uint32_t gen = pomodoro::generation(); gen != pomoGen_) {
    pomoGen_ = gen;
    requestUpdate();
  }
  tick();

  if constexpr (buttonui::kEnabled) {
    handleButtonHome();
    return;
  }

  // A sideways swipe that starts in the focus slot pages its carousel. Checked
  // before Back: from the left edge it would also be the Back gesture.
  int sx = 0, sy = 0;
  const auto swipe = mappedInput.wasSwipe(sx, sy);
  if ((swipe == MappedInputManager::SwipeDir::Left || swipe == MappedInputManager::SwipeDir::Right) &&
      ui_->inFocusSlot(sx, sy)) {
    if (ui_->carouselCount() >= 2) haptic_feedback::touchAction();
    stepCarousel(swipe == MappedInputManager::SwipeDir::Left ? 1 : -1);
    return;
  }

  // Back is otherwise unused on home: open the most recently read book.
  if (mappedInput.wasReleased(MappedInputManager::Button::Back) && !ui_->books().empty()) {
    openBook(0);
    return;
  }

  int tx = 0, ty = 0;
  if (mappedInput.wasScreenLongPress(tx, ty)) {
    if (ui_->inFocusSlot(tx, ty)) {
      haptic_feedback::touchAction(true);
      openFocusPicker();
    } else if (ui_->inLowerArea(tx, ty)) {
      haptic_feedback::touchAction(true);
      openLowerPicker();
    }
    return;
  }
  if (mappedInput.wasScreenTapped(tx, ty)) {
    if (MainTabBarHelper::handleTouch(tx, ty, renderer, MainTab::Recent)) return;
    const auto hit = ui_->hitAt(tx, ty);
    if (hit.kind != TodayHomeUi::HitKind::None) haptic_feedback::touchAction();
    if (hit.kind != TodayHomeUi::HitKind::Refresh && hit.kind != TodayHomeUi::HitKind::None) ui_->setNotice({});
    handleHit(hit);
    return;
  }

  // Button boards: Up/Down walk the focus slot, the rows and the footer;
  // Confirm acts, a long Confirm on the slot picks its mode (in the lower half, its module).
  const int stops = ui_->stopCount();
  if (!mappedInput.hasTouch()) {
    const bool pickable = selected_ == 0 || ui_->stopInLower(selected_);
    if (pickable && mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, 700)) {
      if (selected_ == 0)
        openFocusPicker();
      else if (ui_->stopInLower(selected_))
        openLowerPicker();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      handleHit(ui_->stopHit(selected_));
      return;
    }
  }
  buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Up}, [this, stops] {
    if (stops <= 0) return;
    selected_ = (selected_ + stops - 1) % stops;
    requestUpdate();
  });
  buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Down}, [this, stops] {
    if (stops <= 0) return;
    selected_ = (selected_ + 1) % stops;
    requestUpdate();
  });
  // With the cursor on the focus slot, Left / Right page its carousel.
  if (!mappedInput.hasTouch() && selected_ == 0 && ui_->carouselCount() >= 2) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Left))
      stepCarousel(-1);
    else if (mappedInput.wasReleased(MappedInputManager::Button::Right))
      stepCarousel(1);
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Left))
    activityManager.goToMainTab(MainTabs::adjacent(MainTab::Recent, -1));
  else if (mappedInput.wasReleased(MappedInputManager::Button::Right))
    activityManager.goToMainTab(MainTabs::adjacent(MainTab::Recent, 1));
}

// Six zones on six keys; each acts on its key's release, so Up+Down together
// stays the arc menu's chord (ActivityManager).
void HomeActivity::handleButtonHome() {
  using Button = MappedInputManager::Button;
  if (mappedInput.wasReleased(Button::Up)) {
    if (!ui_->books().empty())
      openBook(0);
    else
      activityManager.goToBoBoRead();  // no book yet: the local books (书城 · 书架)
  } else if (mappedInput.wasReleased(Button::Down)) {
    activityManager.goToTasks();
  } else if (mappedInput.wasReleased(Button::Back)) {
    activityManager.goToApps();
  } else if (mappedInput.wasReleased(Button::Left)) {
    activityManager.goToMe();
  } else if (mappedInput.wasReleased(Button::Right)) {
    if (auto cc = makeControlCenter(renderer, mappedInput)) activityManager.pushActivity(std::move(cc));
  } else if (mappedInput.wasReleased(Button::Confirm)) {
    activityManager.goToBoBoRead();
  }
}

void HomeActivity::render(RenderLock&&) {
  if (!ui_) {
    renderer.clearScreen();
    renderer.displayBuffer();
    return;
  }
  const uint8_t bands = tickBands_.exchange(0);
  const bool full = fullPending_.exchange(false);
  // A clock tick patches its bands over the page still in the framebuffer
  // (nothing else drew over it since) and shows it with a whole-frame FAST refresh.
  if (bands && !full && !pickerOpen() && activityManager.retainsFrameFor(this) &&
      renderer.frameBufferLoanCount() == loanCount_ && ui_->drawTick(bands)) {
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    return;
  }
  ui_->setSelected(mappedInput.hasTouch() ? -1 : std::min(selected_, std::max(0, ui_->stopCount() - 1)));
  ui_->setFocusChoice(SETTINGS.todayFocus);
  ui_->setPendingUploads(voice::capsule::pendingCount());
  ui_->draw(false);
  // Button boards: the tiles sit over their keys; no guide bar on home.
  if (!mappedInput.hasTouch() && !buttonui::kEnabled) {
    const auto labels = mappedInput.mapLabels(tr(STR_RESUME), tr(STR_SELECT), tr(STR_DIR_LEFT), tr(STR_DIR_RIGHT));
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }
  TodayHomeUi::PendingCover cover;
  if (ui_->takePendingCover(cover)) pendingCover_ = std::move(cover);
  loanCount_ = renderer.frameBufferLoanCount();
  if (popup_ && popup_->processRender(renderer, mappedInput)) {
    firstRenderDone = true;
    return;
  }
  renderer.displayBuffer(cleanInitialRefresh && !firstRenderDone ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
  firstRenderDone = true;
}
