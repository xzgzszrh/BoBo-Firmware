#pragma once

#include <WeReadStore.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include "WeReadBackground.h"
#include "WeReadCommunityStore.h"
#include "WeReadJobRunner.h"
#include "WeReadSkillClient.h"
#include "activities/Activity.h"
#include "components/UiDensity.h"
#include "util/ButtonNavigator.h"

struct Rect;

// One book's page: what the book is (推荐值, words, category, the reader's
// progress), where it is (downloaded, caching while read, or online), its
// intro and community pages, and two actions: 加入书架 and 阅读.
//
// Reading a book that was never opened here fetches only the chapter the
// account's reading position lands on and opens the reader at once; the
// streamer keeps pulling ahead (and, for a shelf book, caches the rest in the
// background). Whole-book downloads are started from the shelf's 选择 mode.
//
// Official-account entries offer no actions: their chapters are articles with
// different pagination and lifetime rules.
class WeReadBookActivity final : public Activity {
 public:
  WeReadBookActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const WeReadStore::ShelfRecord& book);

  void setInitialRating(int rating) { initialRating_ = rating > 0 && rating <= 1000 ? rating : 0; }
  const WeReadStore::ShelfRecord& record() const { return book_; }
  // Opened by a tap on the shelf: read at once (the first chapter fetched
  // when the book was never opened here). Back from the book skips this page.
  void readOnEnter() { readOnEnter_ = true; }
  bool readsOnEnter() const { return readOnEnter_; }
  void onEnter() override;
  void onExit() override;
  void loop() override;
  bool buffersInputDuringRender() const override { return true; }
  void render(RenderLock&&) override;
  bool preventAutoSleep() override;
  // Debug serial: fetch the book (scope) once the page is up.
  void queueDownload(WeReadClient::DownloadOptions::ChapterScope scope) {
    pendingScope_ = scope;
    downloadQueued_ = true;
  }
  void connectThen(WeReadClient::DownloadOptions::ChapterScope scope, bool networkApproved = false);

 private:
  int initialRating_ = 0;
  bool readOnEnter_ = false;
  enum class Screen : uint8_t {
    Detail,
    ConnectingWifi,
    Working,
    AwaitingScan,
    Error,
  };

  Rect pageContentRect() const;
  // 阅读, plus 加入书架 while the book is not on the shelf.
  int actionCount() const { return onShelf_ ? 1 : 2; }
  // Official-account entries (articles) offer no actions.
  bool actionEnabled() const;

  void loadDetail();
  void activateSelected();
  void read();
  void startDownload(WeReadClient::DownloadOptions::ChapterScope scope);
  void openReader();
  bool ensureBookStub(const std::string& path) const;
  bool downloaded() const;
  bool hasCachedReader() const;
  void openBookText(bool reviews);
  void openCommunity();
  void queueSkill(WeReadBackground::Job job);
  void pollSkill();
  bool skillPending_ = false;
  bool offlineApproved_ = false;
  bool skillActive_ = false;
  uint32_t skillGeneration_ = 0;
  WeReadBackground::Job skillJob_ = WeReadBackground::Job::BookExtra;
  void loadReviews();
  void checkShelfStatus();
  void addToShelf();
  // The reader's progress in per-mille: the local position, else the cloud's.
  uint32_t progressPerMille() const;

  void drawDetail(const Rect& content);
  void drawWorking(const Rect& content);
  void drawScan(const Rect& content);
  void drawError(const Rect& content);
  const char* errorMessage() const;

  std::string introText_;
  bool onShelf_ = true;

  WeReadStore::ShelfRecord book_;
  WeReadStore::BookDetailHeader detail_;
  WeReadJobRunner runner_;
  // Render-side copy of the login QR URL; the runner's own buffer is written by its worker.
  char qrUrl_[256] = {};
  ButtonNavigator buttonNavigator_;
  std::atomic<Screen> screen_{Screen::Detail};
  std::atomic<int> selected_{0};
  WeReadClient::DownloadOptions::ChapterScope pendingScope_ = WeReadClient::DownloadOptions::ChapterScope::OnlineRead;
  bool waitingForWifi_ = false;
  unsigned long wifiConnectStartTime_ = 0;
  std::string connectingSsid_;
  bool openPending_ = false;
  bool downloadQueued_ = false;
  // complete.bin present: the book reads with no network.
  bool bookComplete_ = false;

  std::vector<WeReadSkill::ReviewItem> reviews_;
  bool reviewsLoaded_ = false;
  std::string skillStatusMsg_;
  // The card's hit areas, recorded while drawing: 阅读 / 加入书架, and the
  // intro / 热门划线 / 书友点评.
  Rect readAction_;
  Rect shelfAction_;
  Rect introLink_;
  Rect highlightsLink_;
  Rect reviewsLink_;
  Rect back_;
};
