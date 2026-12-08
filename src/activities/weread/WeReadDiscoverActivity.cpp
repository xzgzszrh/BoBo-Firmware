#include "WeReadDiscoverActivity.h"

#include <I18n.h>
#include <Memory.h>
#include <Utf8.h>
#include <bobo/net_wifi.h>

#include <algorithm>
#include <string_view>

#include "CrossPointSettings.h"
#include "HapticFeedback.h"
#include <bobo/net.h>
#include "RecentBooksStore.h"
#include "WeReadBookActivity.h"
#include "WeReadCoverUi.h"
#include "WeReadPageWindow.h"
#include "WeReadStyle.h"
#include "WeReadTabBar.h"
#include "WifiConfirmActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UITheme.h"
#include "components/UiContentCache.h"
#include "components/UiDensity.h"
#include "fontIds.h"

namespace {
std::vector<WeReadSkill::RecommendBook> cachedRecommendations;
size_t cachedOffset = 0;
int cachedCursor = 0;
std::unique_ptr<HomeCoverCache> retainedCoverCache;
UiContentCache retainedContent;

// Offline screen: the "enable online" button below the explanation.
constexpr int kOfflineButtonY = ui::pick(160, 200);
constexpr int kButtonHeight = ui::pick(52, 64);
// 猜你喜欢: two columns of cover + title + author, as in the official 发现.
constexpr int kColumns = 2;
constexpr int kRecCoverW = ui::pick(64, 88);
constexpr int kRecCoverH = kRecCoverW * WeReadStore::kCoverThumbHeight / WeReadStore::kCoverThumbWidth;
constexpr int kRowGap = ui::pick(14, 20);
// Cover cache slots: the recommendations first, then the 最近阅读 row.
static_assert(WeReadDiscoverActivity::kMaxVisible + WeReadDiscoverActivity::kRecentCount <= HomeCoverCache::MAX_COVERS);

int sectionHeight(const GfxRenderer& renderer) {
  const int font = wrui::headingFont() ? wrui::headingFont() : UI_12_FONT_ID;
  return renderer.getLineHeight(font) + ui::pick(8, 12) + 1;
}

struct Layout {
  int searchY = 0, recentY = 0, recentCoversY = 0, recentCoverW = 0, recentCoverH = 0, recentPitch = 0;
  int sectionY = 0, listY = 0, bottom = 0, rows = 0, rowH = 0, colW = 0;
  bool recent = false;
  size_t pageSize() const { return static_cast<size_t>(kColumns * rows); }
  Rect item(size_t index) const {
    return Rect{wrui::kSide + static_cast<int>(index % kColumns) * colW,
                listY + static_cast<int>(index / kColumns) * rowH, colW, rowH};
  }
  Rect recentCover(size_t index) const {
    return Rect{wrui::kSide + static_cast<int>(index) * recentPitch, recentCoversY, recentCoverW, recentCoverH};
  }
};

Layout layout(const GfxRenderer& renderer, const bool recent) {
  Layout l;
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  l.searchY = m.topPadding + MainTabs::statusBarHeight + ui::pick(4, 6);
  int y = l.searchY + wrui::kSearchH + wrui::kSectionGap;
  l.recent = recent;
  if (recent) {
    l.recentY = y;
    l.recentCoversY = y + sectionHeight(renderer) + wrui::kSectionGap;
    const int gap = ui::pick(12, 16);
    l.recentPitch = (w - wrui::kSide * 2 + gap) / WeReadDiscoverActivity::kRecentCount;
    l.recentCoverW = l.recentPitch - gap;
    l.recentCoverH = l.recentCoverW * WeReadStore::kCoverThumbHeight / WeReadStore::kCoverThumbWidth;
    y = l.recentCoversY + l.recentCoverH + wrui::kSectionGap + ui::pick(4, 6);
  }
  l.sectionY = y;
  l.listY = y + sectionHeight(renderer) + wrui::kSectionGap;
  l.bottom = WeReadTabBar::top(renderer) - ui::pick(6, 8);
  l.colW = (w - wrui::kSide * 2) / kColumns;
  l.rowH = kRecCoverH + kRowGap;
  const int maxRows = static_cast<int>(WeReadDiscoverActivity::kMaxVisible) / kColumns;
  l.rows = std::clamp((l.bottom - l.listY) / l.rowH, 1, maxRows);
  return l;
}

// Bound text measurement: introductions can be thousands of characters long,
// while this screen only ever draws a line or two. Never split a code point.
void copyLine(std::array<char, 160>& out, std::string_view text) {
  size_t end = std::min(text.size(), out.size() - 1);
  while (end < text.size() && end > 0 && (static_cast<uint8_t>(text[end]) & 0xc0) == 0x80) --end;
  memcpy(out.data(), text.data(), end);
  out[end] = '\0';
  for (size_t j = 0; j < end; ++j)
    if (out[j] == '\n' || out[j] == '\r') out[j] = ' ';
}
}  // namespace

WeReadDiscoverActivity::WeReadDiscoverActivity(GfxRenderer& renderer, MappedInputManager& input, std::string keyword)
    : Activity("WeReadDiscover", renderer, input), keyword_(std::move(keyword)) {}

void WeReadDiscoverActivity::onEnter() {
  Activity::onEnter();
  {
    RenderLock lock;
    wrui::attach(renderer);
  }
  recommendations_ = std::move(cachedRecommendations);
  recommendationOffset_ = cachedOffset;
  nextCursor_ = cachedCursor;
  if (recommendations_.empty()) {
    WeReadSkill::Client::getInstance().loadCachedRecommendations(recommendations_);
    recommendationOffset_ = 0;
    if (!recommendations_.empty()) nextCursor_ = recommendations_.back().searchIdx;
  }
  coverCache_ = std::move(retainedCoverCache);
  if (!coverCache_) {
    coverCache_ = makeUniqueNoThrow<HomeCoverCache>(renderer);
    if (coverCache_) coverCache_->begin();
  }
  loadRecent();
  coversPending_ = true;
  // Opened from the shelf's search field: search straight away.
  if (!keyword_.empty()) {
    searching_ = true;
    queue(WeReadBackground::Job::Search);
  }
  requestUpdate();
}

void WeReadDiscoverActivity::onExit() {
  if (jobActive_) WeReadBackground::instance().cancel(workerGeneration_);
  if (searching_ && coverCache_) coverCache_->invalidate();
  if (searching_) retainedContent.invalidate();
  retainedCoverCache = std::move(coverCache_);
  cachedRecommendations = std::move(recommendations_);
  cachedOffset = recommendationOffset_;
  cachedCursor = nextCursor_;
  Activity::onExit();
}

void WeReadDiscoverActivity::releaseRetained() {
  cachedRecommendations.clear();
  cachedRecommendations.shrink_to_fit();
  cachedOffset = 0;
  cachedCursor = 0;
  retainedCoverCache.reset();
  retainedContent.release();
}

// The books last opened on this device, newest first; a tap reopens the reader.
void WeReadDiscoverActivity::loadRecent() {
  recent_.clear();
  for (const auto& book : RECENT_BOOKS.getBooks()) {
    if (recent_.size() >= kRecentCount) break;
    // An app's own 最近阅读 entry (API 8) is not a book file this page can open.
    if (recentbooks::isAppEntry(book) || RecentBooksStore::isMissing(book)) continue;
    RecentItem item;
    item.path = book.path;
    item.title = book.title.c_str();
    char bookId[64] = {};
    item.cover = WeReadStore::findBookIdForPath(book.path, bookId, sizeof(bookId))
                     ? WeReadCoverUi::cachedCoverPath(WeReadStore::bookDirectory(bookId))
                     : book.coverBmpPath;
    recent_.push_back(std::move(item));
  }
}

size_t WeReadDiscoverActivity::count() const { return searching_ ? searchResults_.size() : recommendations_.size(); }

bool WeReadDiscoverActivity::showRecent() const { return !searching_ && offset() == 0 && !recent_.empty(); }

size_t WeReadDiscoverActivity::pageSize() const { return layout(renderer, showRecent()).pageSize(); }

void WeReadDiscoverActivity::queue(WeReadBackground::Job job) {
  if (requestPending_) return;
  if (jobActive_) WeReadBackground::instance().cancel(workerGeneration_);
  if (SETTINGS.wereadNetworkMode != CrossPointSettings::WEREAD_NETWORK_ONLINE) {
    searching_ = false;
    status_ = tr(STR_WR_DISCOVER_ONLINE);
    requestUpdate();
    return;
  }
  pendingJob_ = job;
  requestPending_ = true;
  status_ = tr(STR_LOADING);
  requestUpdate();
}

void WeReadDiscoverActivity::showPage() {
  selected_ = -1;
  if (coverCache_) coverCache_->invalidate();
  retainedContent.invalidate();
  coversPending_ = true;
  requestUpdate();
}

void WeReadDiscoverActivity::nextPage() {
  size_t& pageOffset = searching_ ? searchOffset_ : recommendationOffset_;
  if (WeReadUi::advanceBatchPage(count(), pageOffset, pageSize())) {
    showPage();
  } else if (searching_) {
    searchOffset_ = 0;
    showPage();
  } else {
    queue(WeReadBackground::Job::Recommendations);
  }
}

void WeReadDiscoverActivity::previousPage() {
  size_t& pageOffset = searching_ ? searchOffset_ : recommendationOffset_;
  if (pageOffset == 0) return;
  pageOffset -= std::min(pageOffset, pageSize());
  showPage();
}

void WeReadDiscoverActivity::queueCovers() {
  auto& worker = WeReadBackground::instance();
  if (!coversPending_ || jobActive_ || requestPending_ || worker.busy()) return;
  coversPending_ = false;
  if (SETTINGS.wereadNetworkMode != CrossPointSettings::WEREAD_NETWORK_ONLINE) return;
  // At most one page of immutable requests survives while another tab owns the UI.
  const size_t page = pageSize();
  std::vector<WeReadSkill::RecommendBook> covers;
  covers.reserve(page);
  for (size_t i = offset(); i < std::min(count(), offset() + page); ++i) {
    const auto& id = searching_ ? searchResults_[i].bookId : recommendations_[i].bookId;
    const auto& url = searching_ ? searchResults_[i].coverUrl : recommendations_[i].coverUrl;
    if (url.empty() || bobo::storage::exists(WeReadStore::coverPath(WeReadStore::bookDirectory(id.c_str())).c_str())) continue;
    WeReadSkill::RecommendBook book;
    book.bookId = id;
    book.coverUrl = url;
    covers.push_back(std::move(book));
  }
  if (!covers.empty()) {
    job_ = WeReadBackground::Job::Covers;
    jobActive_ = worker.start(job_, {}, 0, &covers);
    if (jobActive_) workerGeneration_ = worker.generation();
  }
}

void WeReadDiscoverActivity::poll() {
  auto& worker = WeReadBackground::instance();
  if (jobActive_ && workerGeneration_ != worker.generation()) {
    jobActive_ = false;
    status_ = nullptr;
  }
  if (jobActive_ && !worker.busy() && worker.ready()) {
    std::vector<WeReadSkill::RecommendBook> books;
    std::vector<WeReadSkill::SearchResultItem> results;
    // Stats contains strings and fixed ranking slots; keep it off the task stack.
    auto stats = makeUniqueNoThrow<WeReadSkill::Stats>();
    if (!stats) return;
    const bool ok = worker.take(books, results, *stats);
    jobActive_ = false;
    if (!requestPending_ && ok && job_ == WeReadBackground::Job::Covers) {
      // Downloaded covers: repaint only when one actually arrived.
      if (std::none_of(books.begin(), books.end(), [](const auto& book) { return !book.coverUrl.empty(); })) return;
    }
    if (requestPending_) {
      // Discard the cancelled page request before starting the latest intent.
    } else if (ok) {
      if (job_ == WeReadBackground::Job::Recommendations) {
        recommendations_ = std::move(books);
        recommendationOffset_ = 0;
        nextCursor_ = recommendations_.empty() ? 0 : recommendations_.back().searchIdx;
      } else if (job_ == WeReadBackground::Job::Search) {
        searchResults_ = std::move(results);
        searchOffset_ = 0;
      }
      status_ = nullptr;
      coversPending_ = job_ != WeReadBackground::Job::Covers;
      if (coverCache_) coverCache_->invalidate();
      retainedContent.invalidate();
    } else if (job_ != WeReadBackground::Job::Covers) {
      status_ = WeReadSkill::failureText();
    }
    requestUpdate();
  }
  if (requestPending_ && !worker.busy()) {
    job_ = pendingJob_;
    jobActive_ = worker.start(job_, keyword_, nextCursor_);
    if (jobActive_) workerGeneration_ = worker.generation();
    requestPending_ = false;
    if (!jobActive_) {
      status_ = WeReadSkill::failureText();
      requestUpdate();
    }
  }
  queueCovers();
}

void WeReadDiscoverActivity::openKeyboard() {
  auto keyboard =
      makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, tr(STR_WR_SEARCH_TITLE), keyword_, 96);
  if (!keyboard) return;
  startActivityForResult(std::move(keyboard), [this](const ActivityResult& result) {
    if (result.isCancelled) return;
    const auto& text = std::get<KeyboardResult>(result.data).text;
    if (text.empty()) return;
    keyword_ = text;
    searching_ = true;
    searchOffset_ = 0;
    searchResults_.clear();
    if (coverCache_) coverCache_->invalidate();
    retainedContent.invalidate();
    queue(WeReadBackground::Job::Search);
  });
}

void WeReadDiscoverActivity::closeSearch() {
  searching_ = false;
  if (coverCache_) coverCache_->invalidate();
  retainedContent.invalidate();
  requestUpdate();
}

void WeReadDiscoverActivity::openRecord(const WeReadStore::ShelfRecord& record, const int rating) {
  auto activity = makeUniqueNoThrow<WeReadBookActivity>(renderer, mappedInput, record);
  if (!activity) return;
  if (rating > 0) activity->setInitialRating(rating);
  startActivityForResult(std::move(activity), [this](const ActivityResult&) {
    loadRecent();
    coversPending_ = true;
    requestUpdate();
  });
}

void WeReadDiscoverActivity::openBook(size_t index) {
  if (index >= count()) return;
  auto record = makeUniqueNoThrow<WeReadStore::ShelfRecord>();
  if (!record) return;
  const auto& id = searching_ ? searchResults_[index].bookId : recommendations_[index].bookId;
  const auto& title = searching_ ? searchResults_[index].title : recommendations_[index].title;
  const auto& author = searching_ ? searchResults_[index].author : recommendations_[index].author;
  const auto& cover = searching_ ? searchResults_[index].coverUrl : recommendations_[index].coverUrl;
  snprintf(record->bookId, sizeof(record->bookId), "%s", id.c_str());
  utf8CopyTruncated(record->title, sizeof(record->title), title.c_str());
  utf8CopyTruncated(record->author, sizeof(record->author), author.c_str());
  snprintf(record->coverUrl, sizeof(record->coverUrl), "%s", cover.c_str());
  openRecord(*record, searching_ ? searchResults_[index].rating : recommendations_[index].rating);
}

void WeReadDiscoverActivity::openRecent(size_t index) {
  if (index < recent_.size())
    activityManager.goToReader(recent_[index].path, true, ActivityManager::ReaderEntry::Open, recent_[index].title.c_str());
}

void WeReadDiscoverActivity::loop() {
  RenderLock stateLock;
  poll();
  int x = 0, y = 0;
  const bool tapped = mappedInput.wasScreenTapped(x, y);
  int pageDelta = 0;
  if (tapped && WeReadTabBar::handleTap(renderer, x, y, WeReadTab::Discover, pageDelta)) {
    const size_t previousOffset = offset();
    const bool wasPending = requestPending_;
    if (pageDelta > 0) nextPage();
    if (pageDelta < 0) previousPage();
    if (offset() != previousOffset || (!wasPending && requestPending_)) haptic_feedback::touchAction();
    return;
  }
  if (SETTINGS.wereadNetworkMode != CrossPointSettings::WEREAD_NETWORK_ONLINE) {
    if (jobActive_) WeReadBackground::instance().cancel(workerGeneration_);
    requestPending_ = false;
    coversPending_ = false;
    if (tapped) {
      const auto l = layout(renderer, false);
      const int buttonY = l.searchY + kOfflineButtonY;
      if (y >= buttonY && y < buttonY + kButtonHeight) {
        SETTINGS.wereadNetworkMode = CrossPointSettings::WEREAD_NETWORK_ONLINE;
        SETTINGS.saveToFile();
        bobo::net::request();
        requestUpdate();
      }
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) activityManager.goToWeRead(WeReadTab::Shelf);
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (searching_)
      closeSearch();
    else
      activityManager.goToWeRead(WeReadTab::Shelf);
    return;
  }
  if (tapped) {
    const auto l = layout(renderer, showRecent());
    if (y >= l.searchY && y < l.searchY + wrui::kSearchH) {
      haptic_feedback::touchAction();
      openKeyboard();
      return;
    }
    if (wrui::contains(pill_, x, y)) {
      if (searching_) {
        haptic_feedback::touchAction();
        closeSearch();
      } else {
        const size_t previousOffset = offset();
        const bool wasPending = requestPending_;
        nextPage();
        if (offset() != previousOffset || (!wasPending && requestPending_)) haptic_feedback::touchAction();
      }
      return;
    }
    if (l.recent) {
      for (size_t i = 0; i < recent_.size(); ++i) {
        if (wrui::contains(l.recentCover(i), x, y)) {
          haptic_feedback::touchAction();
          openRecent(i);
          return;
        }
      }
    }
    for (size_t i = 0; i < l.pageSize() && offset() + i < count(); ++i) {
      if (wrui::contains(l.item(i), x, y)) {
        haptic_feedback::touchAction();
        openBook(offset() + i);
        return;
      }
    }
  }
  navigator_.onNext([this] {
    selected_ =
        std::min(selected_ + 1, static_cast<int>(std::min(pageSize(), count() - std::min(offset(), count()))) - 1);
    requestUpdate();
  });
  navigator_.onPrevious([this] {
    selected_ = std::max(selected_ - 1, -1);
    requestUpdate();
  });
  if (mappedInput.wasReleased(MappedInputManager::Button::Right)) nextPage();
  if (mappedInput.wasReleased(MappedInputManager::Button::Left)) previousPage();
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (selected_ < 0)
      openKeyboard();
    else
      openBook(offset() + selected_);
  }
}

void WeReadDiscoverActivity::renderOffline() {
  const auto l = layout(renderer, false);
  const int w = renderer.getScreenWidth();
  const int buttonY = l.searchY + kOfflineButtonY;
  renderer.drawCenteredText(UI_12_FONT_ID, l.searchY + ui::pick(52, 64), tr(STR_WR_OFFLINE), true, EpdFontFamily::BOLD);
  renderer.drawCenteredText(SMALL_FONT_ID, l.searchY + ui::pick(100, 126), tr(STR_WR_DISCOVER_ONLINE));
  renderer.drawRoundedRect(wrui::kSide, buttonY, w - 2 * wrui::kSide, kButtonHeight, ui::pick(1, 2), kButtonHeight / 2,
                           true);
  renderer.drawCenteredText(UI_10_FONT_ID, buttonY + (kButtonHeight - renderer.getLineHeight(UI_10_FONT_ID)) / 2,
                            tr(STR_WR_ENABLE_ONLINE), true, EpdFontFamily::BOLD);
}

void WeReadDiscoverActivity::render(RenderLock&&) {
  renderer.clearScreen();
  if (coverCache_) coverCache_->prepare();
  wrui::drawStatus(renderer);
  if (SETTINGS.wereadNetworkMode != CrossPointSettings::WEREAD_NETWORK_ONLINE) {
    renderOffline();
    WeReadTabBar::draw(renderer, WeReadTab::Discover, false, false);
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    return;
  }
  const bool recent = showRecent();
  const auto l = layout(renderer, recent);
  const uint64_t cacheKey = uint64_t(offset()) << 32 | uint64_t(count()) << 8 |
                            uint64_t(mappedInput.hasTouch() ? 0 : selected_ + 1) << 1 | uint64_t(searching_);
  const int cacheTop = l.searchY;
  if (!status_ && retainedContent.restore(renderer, cacheTop, cacheKey)) {
    LOG_DBG("WRUI", "Restored cached discovery content");
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    return;
  }

  // Bounded visible strings: one font prewarm pass instead of per-row SD loads.
  const size_t page = l.pageSize();
  for (size_t i = 0; i < kMaxVisible; ++i) {
    const size_t index = offset() + i;
    auto& title = visibleText_[i * kTextFields];
    auto& author = visibleText_[i * kTextFields + 1];
    title[0] = author[0] = '\0';
    if (i >= page || index >= count()) continue;
    copyLine(title, searching_ ? searchResults_[index].title : recommendations_[index].title);
    copyLine(author, searching_ ? searchResults_[index].author : recommendations_[index].author);
  }
  const auto getter = [](const void* context, uint32_t i) -> const char* {
    return static_cast<const WeReadDiscoverActivity*>(context)->visibleText_[i].data();
  };
  const auto textCount = static_cast<uint32_t>(visibleText_.size());
  renderer.prewarmFallbackText(UI_10_FONT_ID, getter, this, textCount, EpdFontFamily::BOLD);
  renderer.prewarmFallbackText(SMALL_FONT_ID, getter, this, textCount);

  wrui::drawSearch(renderer, l.searchY, searching_ ? keyword_.c_str() : tr(STR_WR_SEARCH_PLACEHOLDER));

  if (recent) {
    wrui::drawSection(renderer, l.recentY, tr(STR_WRUI_RECENT));
    for (size_t i = 0; i < recent_.size(); ++i) {
      const Rect r = l.recentCover(i);
      if (recent_[i].cover.empty() || !coverCache_ ||
          !coverCache_->paint({static_cast<int16_t>(r.x), static_cast<int16_t>(r.y), static_cast<int16_t>(r.width),
                               static_cast<int16_t>(r.height)},
                              kMaxVisible + i, recent_[i].cover, false))
        WeReadCoverUi::drawCoverPlaceholderCard(renderer, std::string(recent_[i].title.c_str()), r);
    }
  }

  pill_ = Rect{};
  wrui::drawSection(renderer, l.sectionY, searching_ ? tr(STR_WRUI_SEARCH_RESULTS) : tr(STR_WRUI_FOR_YOU),
                    searching_ ? tr(STR_WR_BACK_RECOMMEND) : tr(STR_WRUI_NEXT_BATCH), &pill_);

  if (count() == 0)
    renderer.drawCenteredText(UI_10_FONT_ID, l.listY + (l.bottom - l.listY) / 3,
                              status_ ? status_ : tr(STR_WR_DISCOVER_EMPTY));
  const int titleH = renderer.getLineHeight(UI_10_FONT_ID);
  for (size_t i = 0; i < page && offset() + i < count(); ++i) {
    const size_t index = offset() + i;
    const auto r = l.item(i);
    const auto& id = searching_ ? searchResults_[index].bookId : recommendations_[index].bookId;
    const Rect cover{r.x, r.y, kRecCoverW, kRecCoverH};
    if (!coverCache_ || !coverCache_->paint({static_cast<int16_t>(cover.x), static_cast<int16_t>(cover.y),
                                             static_cast<int16_t>(cover.width), static_cast<int16_t>(cover.height)},
                                            i, WeReadStore::coverPath(WeReadStore::bookDirectory(id.c_str())), false))
      WeReadCoverUi::drawCoverPlaceholderCard(renderer, visibleText_[i * kTextFields].data(), cover);
    const int textX = cover.x + kRecCoverW + ui::pick(12, 16);
    const int textW = r.x + r.width - textX - ui::pick(8, 12);
    const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
    int ty = cover.y + (kRecCoverH - titleH * 2 - smallH * 2 - ui::pick(10, 12)) / 2;
    for (const auto& line :
         renderer.wrappedText(UI_10_FONT_ID, visibleText_[i * kTextFields].data(), textW, 2, EpdFontFamily::BOLD)) {
      renderer.drawText(UI_10_FONT_ID, textX, ty, line.c_str(), true, EpdFontFamily::BOLD);
      ty += titleH;
    }
    ty += ui::pick(6, 8);
    renderer.drawText(SMALL_FONT_ID, textX, ty,
                      renderer.truncatedText(SMALL_FONT_ID, visibleText_[i * kTextFields + 1].data(), textW).c_str());
    ty += smallH + ui::pick(4, 6);
    const int rating = searching_ ? searchResults_[index].rating : recommendations_[index].rating;
    char facts[96] = {};
    if (rating > 0 && rating <= 1000)
      snprintf(facts, sizeof(facts), tr(STR_WRUI_RATING_SHORT_FMT), static_cast<unsigned>(rating / 10),
               static_cast<unsigned>(rating % 10));
    if (!searching_) {
      const auto& book = recommendations_[index];
      char extra[48] = {};
      if (!book.ratingTitle.empty())
        snprintf(extra, sizeof(extra), "%s", book.ratingTitle.c_str());
      else if (book.readingCount >= 10000)
        snprintf(extra, sizeof(extra), tr(STR_WRUI_READERS_WAN_FMT), static_cast<unsigned>(book.readingCount / 10000),
                 static_cast<unsigned>(book.readingCount / 1000 % 10));
      else if (book.readingCount > 0)
        snprintf(extra, sizeof(extra), tr(STR_WRUI_READERS_FMT), static_cast<unsigned>(book.readingCount));
      if (extra[0]) {
        const size_t used = strlen(facts);
        snprintf(facts + used, sizeof(facts) - used, "%s%s", used ? " · " : "", extra);
      }
    }
    if (facts[0])
      renderer.drawText(SMALL_FONT_ID, textX, ty, renderer.truncatedText(SMALL_FONT_ID, facts, textW).c_str());
    if (selected_ == static_cast<int>(i) && !mappedInput.hasTouch())
      renderer.drawRect(r.x - 3, r.y - 3, r.width - ui::pick(6, 8), r.height - kRowGap + 6, ui::pick(1, 2), true);
  }
  if (status_ && count() > 0) {
    renderer.fillRect(wrui::kSide, l.bottom - ui::pick(22, 28), renderer.getScreenWidth() - wrui::kSide * 2,
                      ui::pick(24, 30), false);
    renderer.drawText(SMALL_FONT_ID, wrui::kSide, l.bottom - ui::pick(20, 26), status_);
  }
  WeReadTabBar::draw(renderer, WeReadTab::Discover, offset() > 0, count() > 0);
  if (!status_) retainedContent.save(renderer, cacheTop, cacheKey);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
