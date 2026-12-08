#include "WeReadBookActivity.h"

#include <bobo/storage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <bobo/net_wifi.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "CrossPointSettings.h"
#include "HapticFeedback.h"
#include <bobo/net.h>
#include "WeReadCommunityActivity.h"
#include "WeReadCoverUi.h"
#include "WeReadDownloads.h"
#include "WeReadHeaderAction.h"
#include "WeReadReadingSync.h"
#include "WeReadShelfActivity.h"
#include "WeReadSkillClient.h"
#include "WeReadStyle.h"
#include "WeReadTextActivity.h"
#include "WifiConfirmActivity.h"
#include "WifiCredentialStore.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/reader/EpubReaderActivity.h"
#include "activities/reader/WeReadStreamer.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include "util/QrUtils.h"
#include <bobo/time.h>
namespace {
constexpr int kSide = ui::pick(28, 36);
// Cached thumbs are never upscaled, so the slot stops at the thumb size
// instead of leaving the cover floating in a larger box.
constexpr int kCoverWidth = std::min(ui::pick(106, 132), WeReadStore::kCoverThumbWidth);
constexpr int kCoverHeight = std::min(ui::pick(154, 192), WeReadStore::kCoverThumbHeight);
constexpr int kButtonHeight = ui::pick(58, 70);
constexpr int kCommunityHeight = ui::pick(60, 74);
constexpr int kReviewsHeight = ui::pick(56, 70);
// The book card: a frame inset from the glass around a large cover.
constexpr int kCardInset = ui::pick(8, 12);
constexpr int kLargeCoverW = ui::pick(150, 230);
constexpr int kLargeCoverH = kLargeCoverW * WeReadStore::kCoverThumbHeight / WeReadStore::kCoverThumbWidth;
// Top-left corner that cancels the connecting and working screens.
constexpr int kBackTapWidth = ui::pick(80, 100);
constexpr int kBackTapHeight = ui::pick(60, 76);

// Back, or a tap on the top-left corner of the connecting / working / error screens.
bool backRequested(MappedInputManager& input) {
  int tx = 0, ty = 0;
  return input.wasReleased(MappedInputManager::Button::Back) ||
         (input.wasScreenTapped(tx, ty) && tx < kBackTapWidth && ty < kBackTapHeight);
}

bool offlineMode() { return SETTINGS.wereadNetworkMode != CrossPointSettings::WEREAD_NETWORK_ONLINE; }
}  // namespace

WeReadBookActivity::WeReadBookActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                       const WeReadStore::ShelfRecord& book)
    : Activity("WeReadBook", renderer, mappedInput), book_(book), runner_(renderer) {}

void WeReadBookActivity::checkShelfStatus() { onShelf_ = WeReadStore::isBookOnShelf(book_.bookId); }

void WeReadBookActivity::addToShelf() { queueSkill(WeReadBackground::Job::AddToShelf); }

void WeReadBookActivity::onEnter() {
  Activity::onEnter();
  {
    RenderLock lock;
    wrui::attach(renderer);
  }
  screen_.store(Screen::Detail);
  selected_.store(0);
  openPending_ = false;
  if (readOnEnter_ && actionEnabled()) activityManager.showBookOpening(book_.title);
  checkShelfStatus();
  loadDetail();
  bookComplete_ = downloaded();
  if (readOnEnter_ && actionEnabled()) {
    if (hasCachedReader())
      openReader();
    else
      connectThen(WeReadClient::DownloadOptions::ChapterScope::OnlineRead);
    requestUpdate();
    return;
  }
  if ((introText_.empty() || detail_.newRating == 0) && !offlineMode()) queueSkill(WeReadBackground::Job::BookExtra);
  requestUpdate();
}

void WeReadBookActivity::onExit() {
  runner_.reset();
  if (skillActive_) WeReadBackground::instance().cancel(skillGeneration_);
  Activity::onExit();
}

void WeReadBookActivity::loadDetail() {
  bobo::storage::File file;
  const bool detailLoaded = WeReadStore::openBookDetail(WeReadStore::bookDirectory(book_.bookId), detail_, file);
  if (!detailLoaded) detail_ = {};
  if (detail_.newRating == 0) detail_.newRating = initialRating_;
  introText_.clear();
  if (detailLoaded && detail_.introLength > 0 && detail_.introLength < 8192) {
    introText_.resize(detail_.introLength);
    file.seek(sizeof(WeReadStore::BookDetailHeader));
    int bytes = file.read(reinterpret_cast<uint8_t*>(&introText_[0]), detail_.introLength);
    if (bytes > 0) {
      introText_.resize(bytes);
    } else {
      introText_.clear();
    }
  }
  if (file.isOpen()) file.close();

  // Offline cached extra data (intro, rating, reviews).
  std::string cachedIntro;
  int cachedRating = 0;
  std::vector<WeReadSkill::ReviewItem> cachedRevs;
  if (WeReadSkill::Client::getInstance().loadCachedBookExtra(book_.bookId, cachedIntro, cachedRating, cachedRevs)) {
    if (introText_.empty() && !cachedIntro.empty()) {
      introText_ = std::move(cachedIntro);
    }
    if (detail_.newRating == 0 && cachedRating > 0) {
      detail_.newRating = cachedRating;
    }
    if (!cachedRevs.empty()) {
      reviews_ = std::move(cachedRevs);
      reviewsLoaded_ = true;
    }
  }
}

bool WeReadBookActivity::downloaded() const { return WeReadStore::isBookComplete(book_.bookId); }
bool WeReadBookActivity::hasCachedReader() const {
  bobo::storage::File file;
  return bobo::storage::openFileForRead("WRBK", WeReadStore::finalBookPath(book_), file) && file.size() > 16;
}

uint32_t WeReadBookActivity::progressPerMille() const {
  float local = 0;
  // The further of this device's place and the cloud's (initial-progress.bin or the shelf).
  float best = static_cast<float>(book_.progressPerMille) / 1000.0f;
  if (WeReadStore::loadInitialProgress(book_.bookId, local)) best = std::max(best, local);
  if (WeReadStore::loadLocalProgress(book_.bookId, local)) best = std::max(best, local);
  local = best;
  if (local > 0.0f)
    return static_cast<uint32_t>(std::clamp(local, 0.0f, 1.0f) * 1000);
  return book_.progressPerMille;
}

bool WeReadBookActivity::actionEnabled() const {
  return book_.kind == WeReadStore::BookKind::Ebook || book_.kind == WeReadStore::BookKind::Unknown;
}

bool WeReadBookActivity::preventAutoSleep() {
  return runner_.busy() || skillActive_ || skillPending_ || waitingForWifi_;
}

bool WeReadBookActivity::ensureBookStub(const std::string& path) const {
  if (bobo::storage::exists(path.c_str())) return true;
  bobo::storage::File stub;
  if (!bobo::storage::openFileForWrite("WR", path, stub)) {
    LOG_ERR("WRBK", "could not create book marker: %s", path.c_str());
    return false;
  }
  stub.write(reinterpret_cast<const uint8_t*>("WEREAD"), 6);
  stub.close();
  return true;
}

void WeReadBookActivity::openReader() {
  const std::string path = WeReadStore::finalBookPath(book_);
  if (!ensureBookStub(path)) {
    screen_.store(Screen::Error);
    requestUpdate();
    return;
  }

  // Pre-save cloud reading progress as initial progress for the EPUB reader if positive
  if (book_.progressPerMille > 0) {
    WeReadStore::saveInitialProgress(book_.bookId, static_cast<float>(book_.progressPerMille) / 1000.0f);
  }

  activityManager.goToReader(path, true, ActivityManager::ReaderEntry::KeepFrame);
}

void WeReadBookActivity::startDownload(const WeReadClient::DownloadOptions::ChapterScope scope) {
  if (scope == WeReadClient::DownloadOptions::ChapterScope::OnlineRead && hasCachedReader()) {
    openPending_ = true;
    return;
  }
  WeReadClient::DownloadOptions options;
  options.chapterScope = scope;
  // Images roughly double a book's transfer size. A streamed read wants the
  // first page on screen as fast as possible and the streamer fills in the
  // rest, so it skips them; an explicit whole-book download is the offline
  // copy and keeps them.
  options.imagePolicy = scope == WeReadClient::DownloadOptions::ChapterScope::OnlineRead
                            ? WeReadStore::ImagePolicy::Exclude
                            : WeReadStore::ImagePolicy::Embed;
  // The reader's prefetcher writes the same private chapter files; it must not
  // run alongside a whole-book job.
  if (scope == WeReadClient::DownloadOptions::ChapterScope::WholeBook && WeReadStreamer::downloading())
    WeReadStreamer::stop(true);
  if (!runner_.start(WeReadJobRunner::Job::DownloadBook, &book_, options)) {
    screen_.store(Screen::Error);
    requestUpdate();
    return;
  }
  pendingScope_ = scope;
  screen_.store(Screen::Working);
  requestUpdate();
}

void WeReadBookActivity::connectThen(const WeReadClient::DownloadOptions::ChapterScope scope, bool networkApproved) {
  if (!networkApproved && offlineMode()) {
    auto confirm = makeUniqueNoThrow<WifiConfirmActivity>(renderer, mappedInput);
    if (confirm)
      startActivityForResult(std::move(confirm), [this, scope](const ActivityResult& result) {
        if (!result.isCancelled) connectThen(scope, true);
      });
    return;
  }
  pendingScope_ = scope;
  if (bobo::net::online()) {
    startDownload(scope);
    return;
  }

  WIFI_STORE.loadFromFile();
  if (WIFI_STORE.getCredentialCount() > 0) {
    screen_.store(Screen::ConnectingWifi);
    waitingForWifi_ = true;
    wifiConnectStartTime_ = bobo::time::millis();
    auto cred = WIFI_STORE.findCredential(WIFI_STORE.getLastConnectedSsid());
    if (!cred) cred = WIFI_STORE.getCredentialAt(0);
    connectingSsid_ = cred ? cred->ssid : std::string{};
    bobo::net::prepare(renderer);
    bobo::net::request();
    requestUpdate();
    return;
  }

  auto wifi = makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput, true);
  if (!wifi) {
    LOG_ERR("WRBK", "OOM: Wi-Fi picker");
    screen_.store(Screen::Error);
    requestUpdate();
    return;
  }
  startActivityForResult(std::move(wifi), [this, scope](const ActivityResult& result) {
    if (!result.isCancelled && bobo::net::online()) {
      startDownload(scope);
      return;
    }
    screen_.store(Screen::Detail);
    requestUpdate();
  });
}

void WeReadBookActivity::queueSkill(WeReadBackground::Job job) {
  if (skillActive_ || skillPending_ || runner_.busy()) return;
  offlineApproved_ = false;
  if (offlineMode()) {
    auto confirm = makeUniqueNoThrow<WifiConfirmActivity>(renderer, mappedInput);
    if (!confirm) {
      LOG_ERR("WRBK", "OOM: network confirmation");
      return;
    }
    startActivityForResult(std::move(confirm), [this, job](const ActivityResult& result) {
      if (!result.isCancelled) {
        offlineApproved_ = offlineMode();
        skillJob_ = job;
        skillPending_ = true;
        requestUpdate();
      }
    });
    return;
  }
  skillJob_ = job;
  skillPending_ = true;
  requestUpdate();
}

void WeReadBookActivity::pollSkill() {
  auto& worker = WeReadBackground::instance();
  if (skillActive_ && skillGeneration_ != worker.generation()) skillActive_ = false;
  if (skillActive_ && !worker.busy() && worker.ready()) {
    const bool ok = worker.takeResult();
    RenderLock lock;
    skillActive_ = false;
    if (skillJob_ == WeReadBackground::Job::AddToShelf) {
      const bool saved = ok && WeReadStore::addBookToShelf(book_);
      onShelf_ = ok;
      if (ok) {
        WeReadShelfActivity::markDirty();
        WeReadReadingSync::accountUpdated();
      }
      skillStatusMsg_ = saved ? tr(STR_CFG_SHELF_ADDED)
                        : ok  ? tr(STR_CFG_SHELF_CACHE_FAILED)
                              : tr(STR_CFG_SHELF_ADD_FAILED);
      requestUpdate();
      return;
    }
    if (ok) {
      loadDetail();
      skillStatusMsg_.clear();
    } else
      skillStatusMsg_ = WeReadSkill::failureText();
    requestUpdate();
  }
  if (skillPending_ && !worker.busy()) {
    skillActive_ = worker.start(skillJob_, book_.bookId, skillJob_ == WeReadBackground::Job::BookExtra ? 0 : 1, nullptr,
                                offlineApproved_);
    if (skillActive_) skillGeneration_ = worker.generation();
    skillPending_ = false;
    skillStatusMsg_ = skillActive_ ? tr(STR_LOADING) : WeReadSkill::failureText();
    requestUpdate();
  }
}

void WeReadBookActivity::openBookText(bool reviews) {
  std::string text;
  if (reviews) {
    text.reserve(4096);
    for (const auto& review : reviews_) {
      text += review.authorName;
      text += "\n\n";
      text += review.content;
      text += "\n\n";
    }
    if (text.empty()) {
      loadReviews();
      return;
    }
  } else
    text = introText_.empty() ? tr(STR_COMM_NO_INTRO) : introText_;
  auto activity = makeUniqueNoThrow<WeReadTextActivity>(
      renderer, mappedInput, reviews ? tr(STR_COMM_REVIEWS) : tr(STR_COMM_INTRO), std::move(text));
  if (activity) startActivityForResult(std::move(activity), [this](const ActivityResult&) { requestUpdate(); });
}

void WeReadBookActivity::loadReviews() {
  if (!reviewsLoaded_) queueSkill(WeReadBackground::Job::Reviews);
}
void WeReadBookActivity::openCommunity() {
  auto activity = makeUniqueNoThrow<WeReadCommunityActivity>(renderer, mappedInput, book_.bookId);
  if (!activity) return;
  startActivityForResult(std::move(activity), [this](const ActivityResult& result) {
    if (!result.isCancelled && std::holds_alternative<HighlightLocationResult>(result.data)) {
      if (hasCachedReader()) {
        activityManager.showBookOpening(book_.title);
        auto reader =
            makeUniqueNoThrow<EpubReaderActivity>(renderer, mappedInput, WeReadStore::finalBookPath(book_), true);
        if (reader) {
          reader->setInitialHighlightLocation(std::get<HighlightLocationResult>(result.data));
          activityManager.replaceActivity(std::move(reader));
        }
      } else
        skillStatusMsg_ = tr(STR_COMM_BODY_REQUIRED);
    }
    requestUpdate();
  });
}

void WeReadBookActivity::read() {
  if (!actionEnabled()) return;
  activityManager.showBookOpening(book_.title);
  if (hasCachedReader()) {
    openReader();
  } else {
    connectThen(WeReadClient::DownloadOptions::ChapterScope::OnlineRead);
    requestUpdate();  // show network/progress UI, or restore Detail if the Wi-Fi picker could not open
  }
}

void WeReadBookActivity::activateSelected() {
  if (!onShelf_ && selected_.load() == 1)
    addToShelf();
  else
    read();
}

void WeReadBookActivity::loop() {
  if (downloadQueued_) {
    downloadQueued_ = false;
    connectThen(pendingScope_);
    return;
  }
  pollSkill();
  if (openPending_) {
    openPending_ = false;
    openReader();
    return;
  }

  if (waitingForWifi_) {
    if (bobo::net::online()) {
      waitingForWifi_ = false;
      WIFI_STORE.setLastConnectedSsid(connectingSsid_);
      startDownload(pendingScope_);
    } else if (bobo::time::millis() - wifiConnectStartTime_ > 15000) {
      waitingForWifi_ = false;
      screen_.store(Screen::Error);
      requestUpdate();
    }
    return;
  }

  switch (screen_.load()) {
    case Screen::ConnectingWifi:
      if (backRequested(mappedInput)) {
        waitingForWifi_ = false;
        screen_.store(Screen::Detail);
        requestUpdate();
      }
      return;
    case Screen::Detail: {
      if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
        finish();
        return;
      }
      if (mappedInput.wasSwipe() == MappedInputManager::SwipeDir::Left) {
        read();
        return;
      }
      int x = 0, y = 0;
      if (mappedInput.wasScreenTapped(x, y)) {
        if (wrui::contains(back_, x, y)) {
          haptic_feedback::touchAction();
          finish();
        } else if (wrui::contains(readAction_, x, y)) {
          if (actionEnabled()) {
            haptic_feedback::touchAction();
            read();
          }
        } else if (wrui::contains(shelfAction_, x, y)) {
          if (!skillActive_ && !skillPending_ && !runner_.busy()) {
            haptic_feedback::touchAction();
            addToShelf();
          }
        } else if (wrui::contains(introLink_, x, y)) {
          haptic_feedback::touchAction();
          openBookText(false);
        } else if (wrui::contains(highlightsLink_, x, y)) {
          haptic_feedback::touchAction();
          openCommunity();
        } else if (wrui::contains(reviewsLink_, x, y)) {
          if (!reviews_.empty() || (!reviewsLoaded_ && !skillActive_ && !skillPending_ && !runner_.busy())) {
            haptic_feedback::touchAction();
            openBookText(true);
          }
        }
        return;
      }
      if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) activateSelected();
      buttonNavigator_.onNext([this] {
        selected_.store((selected_.load() + 1) % actionCount());
        requestUpdate();
      });
      buttonNavigator_.onPrevious([this] {
        selected_.store((selected_.load() - 1 + actionCount()) % actionCount());
        requestUpdate();
      });
      return;
    }
    case Screen::Error: {
      // A failed download returns to the detail page; Confirm retries it.
      if (backRequested(mappedInput)) {
        runner_.reset();
        screen_.store(Screen::Detail);
        requestUpdate();
      } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        runner_.reset();
        screen_.store(Screen::Detail);
        connectThen(pendingScope_);
        requestUpdate();
      }
      return;
    }
    case Screen::Working:
    case Screen::AwaitingScan:
      break;
  }

  if (backRequested(mappedInput)) {
    runner_.cancel();
    return;
  }

  if (!runner_.poll()) return;

  switch (runner_.state()) {
    case WeReadJobRunner::State::AwaitingScan:
      screen_.store(Screen::AwaitingScan);
      break;
    case WeReadJobRunner::State::Running:
      screen_.store(Screen::Working);
      break;
    case WeReadJobRunner::State::Succeeded:
      runner_.reset();
      loadDetail();
      WeReadShelfActivity::markDirty();
      bookComplete_ = downloaded();
      if (pendingScope_ == WeReadClient::DownloadOptions::ChapterScope::WholeBook) {
        screen_.store(Screen::Detail);
        selected_.store(0);
        skillStatusMsg_ = tr(STR_DOWNLOAD_COMPLETE);
      } else
        openPending_ = true;
      break;
    case WeReadJobRunner::State::Cancelled:
      runner_.reset();
      screen_.store(Screen::Detail);
      break;
    case WeReadJobRunner::State::Failed:
      screen_.store(Screen::Error);
      break;
    case WeReadJobRunner::State::Idle:
      break;
  }
  requestUpdate();
}

Rect WeReadBookActivity::pageContentRect() const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int top = metrics.topPadding + metrics.headerHeight;
  const int bottom = renderer.getScreenHeight() - metrics.buttonHintsHeight;
  return Rect{0, top, renderer.getScreenWidth(), bottom - top};
}

const char* WeReadBookActivity::errorMessage() const {
  if (!onShelf_ && runner_.error() == WeReadClient::Error::Unavailable) return tr(STR_WR_PREVIEW_UNAVAILABLE);
  switch (runner_.error()) {
    case WeReadClient::Error::Network:
      return tr(STR_WEREAD_HTTP_ERROR);
    case WeReadClient::Error::SessionExpired:
      return tr(STR_WEREAD_SESSION_EXPIRED);
    case WeReadClient::Error::LoginFailed:
      return tr(STR_WEREAD_LOGIN_FAILED);
    case WeReadClient::Error::SdCard:
      return tr(STR_WEREAD_STORAGE_ERROR);
    case WeReadClient::Error::OutOfMemory:
      return tr(STR_WEREAD_MEMORY_ERROR);
    case WeReadClient::Error::PaymentRequired:
      return tr(STR_WRK_PAID_BOOK);
    default:
      return tr(STR_WEREAD_CACHE_FAILED);
  }
}

// The book card: cover, title and author, the 推荐值, three facts, where the
// book is (downloaded / caching while read / online), the intro, the
// community pages, and at the foot 加入书架 beside 阅读. A left swipe reads.
void WeReadBookActivity::drawDetail(const Rect&) {
  const int w = renderer.getScreenWidth(), h = renderer.getScreenHeight();
  const int top = wrui::drawStatus(renderer) + ui::pick(4, 6);
  const Rect card{kCardInset, top, w - kCardInset * 2, h - top - kCardInset};
  renderer.drawRoundedRect(card.x, card.y, card.width, card.height, ui::pick(1, 2), ui::pick(14, 18), true);
  const int side = card.x + ui::pick(18, 24), right = card.x + card.width - ui::pick(18, 24), column = right - side;
  const int smallH = renderer.getLineHeight(SMALL_FONT_ID), bodyH = renderer.getLineHeight(UI_10_FONT_ID);
  // No header on the card, so touch boards get a small way back in its corner.
  back_ = Rect{};
  if (mappedInput.hasTouch()) {
    const int d = ui::pick(30, 40), c = d / 2, a = d / 6;
    back_ = Rect{card.x + ui::pick(8, 10), card.y + ui::pick(8, 10), d, d};
    ui::chrome::strokeCircle(renderer, back_.x, back_.y, d, 1);
    renderer.drawLine(back_.x + c + a / 2, back_.y + c - a, back_.x + c - a / 2, back_.y + c, 2, true);
    renderer.drawLine(back_.x + c - a / 2, back_.y + c, back_.x + c + a / 2, back_.y + c + a, 2, true);
  }

  // Cover: the large rendition when the source image is kept, else the thumb.
  int y = card.y + ui::pick(16, 20);
  const std::string bookDir = WeReadStore::bookDirectory(book_.bookId);
  const Rect cover{card.x + (card.width - kLargeCoverW) / 2, y, kLargeCoverW, kLargeCoverH};
  if (!WeReadCoverUi::buildLargeCover(bookDir, cover.width, cover.height) ||
      !WeReadCoverUi::drawLargeCover(renderer, bookDir, cover))
    WeReadCoverUi::drawCoverOrPlaceholder(renderer, bookDir, book_.title, cover);
  y += kLargeCoverH + ui::pick(10, 14);

  // A title too long for one display line drops to the heading serif, so it
  // wraps into two even lines instead of leaving a stray character alone.
  int titleFont = wrui::displayFont() ? wrui::displayFont() : UI_12_FONT_ID;
  if (renderer.getTextWidth(titleFont, book_.title) > column && wrui::headingFont()) titleFont = wrui::headingFont();
  for (const auto& line : renderer.wrappedText(titleFont, book_.title, column, 2)) {
    wrui::drawBold(renderer, titleFont, card.x + (card.width - renderer.getTextWidth(titleFont, line.c_str())) / 2, y,
                   line.c_str());
    y += renderer.getLineHeight(titleFont);
  }
  y += ui::pick(2, 4);
  renderer.drawCenteredText(SMALL_FONT_ID, y, renderer.truncatedText(SMALL_FONT_ID, book_.author, column).c_str());
  y += smallH + ui::pick(12, 16);

  // 微信读书推荐值 with its raters on one line, the value over a bar below.
  renderer.drawText(SMALL_FONT_ID, side, y, tr(STR_WRUI_RATING_TITLE), true, EpdFontFamily::BOLD);
  char value[48];
  if (detail_.newRatingCount > 0) {
    snprintf(value, sizeof(value), tr(STR_WRUI_RATERS_FMT), static_cast<unsigned>(detail_.newRatingCount));
    renderer.drawText(SMALL_FONT_ID, right - renderer.getTextWidth(SMALL_FONT_ID, value), y, value);
  }
  y += smallH + ui::pick(4, 6);
  const bool rated = detail_.newRating > 0 && detail_.newRating <= 1000;
  if (rated)
    snprintf(value, sizeof(value), "%u.%u%%", static_cast<unsigned>(detail_.newRating / 10),
             static_cast<unsigned>(detail_.newRating % 10));
  else
    snprintf(value, sizeof(value), "%s", tr(STR_WR_RATING_NONE));
  renderer.drawText(UI_12_FONT_ID, side, y, value, true, EpdFontFamily::BOLD);
  const int barH = ui::pick(6, 8);
  const int barX = side + std::max(renderer.getTextWidth(UI_12_FONT_ID, value, EpdFontFamily::BOLD) + ui::pick(14, 18),
                                   ui::pick(96, 130));
  const int barY = y + renderer.getLineHeight(UI_12_FONT_ID) / 2 - barH / 2;
  renderer.fillRectDither(barX, barY, right - barX, barH, Color::LightGray);
  if (rated) renderer.fillRect(barX, barY, (right - barX) * detail_.newRating / 1000, barH, true);
  y += renderer.getLineHeight(UI_12_FONT_ID) + ui::pick(14, 18);

  // Three facts in columns: words, category, how far the reader got.
  const int colW = column / 3;
  char words[32];
  if (detail_.totalWords >= 10000)
    snprintf(words, sizeof(words), tr(STR_WRUI_WAN_WORDS_FMT), static_cast<unsigned>(detail_.totalWords / 10000),
             static_cast<unsigned>(detail_.totalWords / 1000 % 10));
  else if (detail_.totalWords > 0)
    snprintf(words, sizeof(words), "%u", static_cast<unsigned>(detail_.totalWords));
  else
    snprintf(words, sizeof(words), "--");
  // "医学健康-医学": the last part names the shelf the book sits on.
  std::string category = detail_.category[0] ? detail_.category : book_.category;
  if (const size_t dash = category.rfind('-'); dash != std::string::npos) category.erase(0, dash + 1);
  if (category.empty()) category = "--";
  char progress[16];
  const uint32_t perMille = progressPerMille();
  if (perMille > 0)
    snprintf(progress, sizeof(progress), "%u%%", static_cast<unsigned>(std::max<uint32_t>(1, perMille / 10)));
  else
    snprintf(progress, sizeof(progress), "%s", tr(STR_WRUI_UNREAD));
  const char* facts[3][2] = {
      {tr(STR_WRUI_WORDS), words}, {tr(STR_WRUI_CATEGORY), category.c_str()}, {tr(STR_WRUI_PROGRESS), progress}};
  for (int i = 0; i < 3; ++i) {
    const int cx = side + i * colW + colW / 2;
    renderer.drawText(SMALL_FONT_ID, cx - renderer.getTextWidth(SMALL_FONT_ID, facts[i][0]) / 2, y, facts[i][0]);
    const int vy = y + smallH + ui::pick(2, 4);
    const std::string fact =
        renderer.truncatedText(UI_10_FONT_ID, facts[i][1], colW - ui::pick(8, 10), EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, cx - renderer.getTextWidth(UI_10_FONT_ID, fact.c_str(), EpdFontFamily::BOLD) / 2,
                      vy, fact.c_str(), true, EpdFontFamily::BOLD);
    if (i > 0)
      renderer.drawLine(side + i * colW, y + ui::pick(4, 6), side + i * colW, vy + bodyH - ui::pick(4, 6), 1, true);
  }
  y += smallH + bodyH + ui::pick(14, 18);

  // Where the book is: on the card for good, caching while it is read, or
  // read online. A message (added to the shelf, loading…) takes the line.
  const auto download = WeReadDownloads::status(book_.bookId);
  const char* where =
      !skillStatusMsg_.empty() ? skillStatusMsg_.c_str()
      : bookComplete_          ? tr(STR_WRUI_WHERE_DOWNLOADED)
      : download.state == WeReadDownloads::State::Downloading || download.state == WeReadDownloads::State::Queued
          ? tr(STR_WRUI_WHERE_DOWNLOADING)
      : download.state == WeReadDownloads::State::NeedsPurchase ? tr(STR_WRK_PAID_BOOK)
      : WeReadStreamer::wholeBookPlanned(book_.bookId) ? tr(STR_WRUI_WHERE_CACHING)
                                                       : tr(STR_WRUI_WHERE_ONLINE);
  renderer.drawCenteredText(SMALL_FONT_ID, y, renderer.truncatedText(SMALL_FONT_ID, where, column).c_str());
  y += smallH + ui::pick(12, 16);

  // The foot, bottom up: the actions, then 热门划线 | 书友点评.
  const int pillH = ui::pick(42, 54);
  const int actionsY = card.y + card.height - ui::pick(16, 20) - pillH;
  const int rowH = ui::pick(44, 56);
  const int rowsY = actionsY - ui::pick(12, 16) - rowH;

  // 简介: as many lines as fit; the whole text a tap away.
  introLink_ = Rect{side, y, column, std::max(0, rowsY - ui::pick(8, 10) - y)};
  renderer.drawText(SMALL_FONT_ID, side, y, tr(STR_COMM_INTRO), true, EpdFontFamily::BOLD);
  const int introTop = y + smallH + ui::pick(4, 6);
  const int lines = std::max(0, (rowsY - ui::pick(8, 10) - introTop) / (bodyH + ui::pick(2, 4)));
  const char* intro = introText_.empty() ? tr(STR_COMM_NO_INTRO) : introText_.c_str();
  int line = 0;
  for (const auto& text : renderer.wrappedText(UI_10_FONT_ID, intro, column, std::max(1, lines)))
    renderer.drawText(UI_10_FONT_ID, side, introTop + line++ * (bodyH + ui::pick(2, 4)), text.c_str());

  renderer.drawLine(side, rowsY, right, rowsY, 1, true);
  const char* rows[2] = {tr(STR_COMM_HIGHLIGHTS), tr(STR_COMM_REVIEWS)};
  Rect* rowRects[2] = {&highlightsLink_, &reviewsLink_};
  const int half = column / 2;
  for (int i = 0; i < 2; ++i) {
    *rowRects[i] = Rect{side + i * half, rowsY + 1, half, rowH - 1};
    renderer.drawText(UI_10_FONT_ID, side + i * half + (i ? ui::pick(14, 18) : 0), rowsY + (rowH - bodyH) / 2, rows[i]);
    wrui::chevronRight(renderer, side + (i + 1) * half - ui::pick(8, 10), rowsY + rowH / 2);
  }
  renderer.drawLine(side + half, rowsY + ui::pick(10, 12), side + half, rowsY + rowH - ui::pick(10, 12), 1, true);
  renderer.drawLine(side, rowsY + rowH, right, rowsY + rowH, 1, true);

  // 加入书架 (outlined, only while off the shelf) beside 阅读 (solid).
  readAction_ = shelfAction_ = Rect{};
  if (!actionEnabled()) return;
  const int gap = ui::pick(10, 12);
  const int shelfW = onShelf_ ? 0 : (column - gap) * 2 / 5;
  if (!onShelf_) {
    shelfAction_ = Rect{side, actionsY, shelfW, pillH};
    const bool focused = !mappedInput.hasTouch() && selected_.load() == 1;
    if (focused)
      renderer.fillRoundedRect(shelfAction_.x, actionsY, shelfW, pillH, pillH / 2, Color::Black);
    else
      renderer.drawRoundedRect(shelfAction_.x, actionsY, shelfW, pillH, ui::pick(1, 2), pillH / 2, true);
    const char* add = tr(STR_WEREAD_SEARCH_ADD_TO_SHELF);
    renderer.drawText(UI_10_FONT_ID, shelfAction_.x + (shelfW - renderer.getTextWidth(UI_10_FONT_ID, add)) / 2,
                      actionsY + (pillH - bodyH) / 2, add, !focused, EpdFontFamily::BOLD);
  }
  const int readX = onShelf_ ? side : side + shelfW + gap;
  readAction_ = Rect{readX, actionsY, right - readX, pillH};
  renderer.fillRoundedRect(readAction_.x, actionsY, readAction_.width, pillH, pillH / 2, Color::Black);
  const char* readLabel = perMille > 0 ? tr(STR_WRUI_CONTINUE_READING) : tr(STR_WRUI_START_READING);
  renderer.drawText(UI_10_FONT_ID,
                    readAction_.x + (readAction_.width - renderer.getTextWidth(UI_10_FONT_ID, readLabel)) / 2,
                    actionsY + (pillH - bodyH) / 2, readLabel, false, EpdFontFamily::BOLD);
}

void WeReadBookActivity::drawWorking(const Rect& content) {
  const uint32_t completed = runner_.completed();
  const uint32_t total = runner_.total();
  const char* label = pendingScope_ == WeReadClient::DownloadOptions::ChapterScope::OnlineRead
                          ? tr(STR_WRX_PREPARING_ONLINE)
                          : tr(STR_WRX_DOWNLOADING_BOOK);

  int curY = content.y + ui::pick(50, 62);
  renderer.drawCenteredText(UI_10_FONT_ID, curY, label, true, EpdFontFamily::BOLD);
  curY += ui::pick(36, 46);

  renderer.drawCenteredText(UI_12_FONT_ID, curY, book_.title, true, EpdFontFamily::BOLD);
  curY += ui::pick(50, 62);

  if (total > 0) {
    const Rect bar{content.x + ui::pick(40, 50), curY, content.width - ui::pick(80, 100), ui::pick(14, 18)};
    GUI.drawProgressBar(renderer, bar, completed, total);
    curY += ui::pick(24, 30);

    char countBuf[64];
    const unsigned percent = (completed * 100) / total;
    if (runner_.stage() == WeReadClient::Operation::ProgressStage::Images) {
      snprintf(countBuf, sizeof(countBuf), tr(STR_WRX_DL_IMAGES_FMT), (unsigned)completed, (unsigned)total, percent);
    } else {
      snprintf(countBuf, sizeof(countBuf), tr(STR_WRX_DL_CHAPTERS_FMT), (unsigned)completed, (unsigned)total, percent);
    }
    renderer.drawCenteredText(SMALL_FONT_ID, curY, countBuf);
  } else {
    renderer.drawCenteredText(SMALL_FONT_ID, curY, tr(STR_WRX_FETCHING_CHAPTERS));
  }

  renderer.drawCenteredText(SMALL_FONT_ID, content.y + content.height - ui::pick(40, 50), tr(STR_WRX_CANCEL_HINT));
}

void WeReadBookActivity::drawScan(const Rect& content) {
  const int lineHeight = renderer.getLineHeight(UI_10_FONT_ID);
  constexpr int textGap = ui::pick(28, 36);
  const int qrLimit = content.height - textGap - lineHeight - ui::pick(32, 40);
  const int qrSide = std::max(1, std::min(content.width * 4 / 5, qrLimit));
  const int qrY = content.y + std::max(0, (content.height - (qrSide + textGap + lineHeight)) / 2);
  if (runner_.copyQrUrl(qrUrl_, sizeof(qrUrl_)))
    QrUtils::drawQrCode(renderer, Rect{content.x + (content.width - qrSide) / 2, qrY, qrSide, qrSide}, qrUrl_);
  renderer.drawCenteredText(UI_10_FONT_ID, qrY + qrSide + textGap, tr(STR_WEREAD_SCAN_LOGIN));
}

void WeReadBookActivity::drawError(const Rect& content) {
  UITheme::drawCenteredWrappedText(renderer, content, UI_10_FONT_ID, errorMessage(), 3);
}

void WeReadBookActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Screen screen = screen_.load();
  // The book card draws its own frame; the other states keep the titled header.
  if (screen != Screen::Detail)
    GUI.drawHeader(renderer, Rect{0, metrics.topPadding, renderer.getScreenWidth(), metrics.headerHeight},
                   tr(STR_WEREAD_BOOK_DETAIL), nullptr, true);
  const Rect content = pageContentRect();
  switch (screen) {
    case Screen::ConnectingWifi: {
      renderer.drawCenteredText(UI_10_FONT_ID, content.y + ui::pick(60, 76), tr(STR_WRX_CONNECTING_WIFI), true,
                                EpdFontFamily::BOLD);
      if (!connectingSsid_.empty()) {
        char msg[96];
        snprintf(msg, sizeof(msg), tr(STR_WRX_TARGET_NETWORK_FMT), connectingSsid_.c_str());
        renderer.drawCenteredText(SMALL_FONT_ID, content.y + ui::pick(100, 126), msg);
      }
      renderer.drawCenteredText(SMALL_FONT_ID, content.y + ui::pick(130, 162), tr(STR_WRX_DOWNLOAD_AFTER_CONNECT));
      break;
    }
    case Screen::Detail:
      drawDetail(content);
      break;
    case Screen::Working:
      drawWorking(content);
      break;
    case Screen::AwaitingScan:
      drawScan(content);
      break;
    case Screen::Error:
      drawError(content);
      break;
  }

  if (screen != Screen::Detail) {
    const auto labels = mappedInput.mapLabels(tr(STR_CANCEL), screen == Screen::Error ? tr(STR_RETRY) : "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }

  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
