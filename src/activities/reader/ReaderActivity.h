#pragma once

#include <atomic>
#include "apps/WeReadInstall.h"
#include <memory>
#include <string>
#include <utility>

#include "activities/Activity.h"
#include "reading/ReadingStats.h"
#include "services/ReaderNavigation.h"

// Base of the book reader: loading, the end-of-book page, leaving the book.
// EpubReaderActivity reads EPUB, TXT and Markdown (微信读书 books are EPUB
// caches); ComicReaderActivity reads .cbz files and image folders.
class ReaderActivity : public Activity {
 protected:
  bobo::svc::ReaderKey grant_{};
  bobo::svc::ReaderSource source_ = bobo::svc::ReaderSource::None;
  int restoredPercent_ = -1;
  std::atomic<bool> grantLoadFailed_{false};
  bool borrowed() const { return grant_.handle != 0; }
  bool privateGrant() const { return source_ == bobo::svc::ReaderSource::AppPrivate; }
  virtual int grantPercent() const = 0;  // Under RenderLock, -1 until known.
  std::string bookPath;
  int pagesUntilFullRefresh = 0;
  bool forcedRefreshPending = false;

  std::atomic<bool> pageRendered{false};
  bool bookRemembered = false;
  void markPageRendered() {
    pageRendered.store(true, std::memory_order_release);
    if (!borrowed()) readingstats::notePage();
  }
  void rememberBookOnceRendered();

  explicit ReaderActivity(const char* name, GfxRenderer& renderer, MappedInputManager& mappedInput,
                          std::string bookPath, bool allowFastInitialRefresh);

  virtual bool loadBook() = 0;
  virtual std::string getBookTitle() const = 0;
  virtual std::string getBookAuthor() const { return ""; }
  virtual std::string getBookThumbBmpPath() const { return ""; }
  // 阅读统计's key for the book (reading/ReadingStats.h): a hash of its path,
  // a 微信读书 book's bookId.
  virtual std::string statsBookKey() const { return readingstats::bookKeyForPath(bookPath); }
  std::string statsKey_;  // set once the book is open

  virtual bool pageTurn(bool isForward) = 0;
  virtual bool skipPages(int amount) { return pageTurn(amount > 0); }
  virtual bool isAtEndOfBook() const = 0;
  virtual void onReturnFromEndOfBook() {}

  virtual void renderBook() = 0;
  virtual void applyInitialOrientation();
  virtual void onEndOfBookRendered() {}

  bool handleBackNavigation();
  void leaveBook(bobo::svc::ReaderOutcome outcome = bobo::svc::ReaderOutcome::Cancelled);
  // At the end page: next leaves the book, previous returns to its last page.
  bool handleEndOfBookPageTurn(bool prevTriggered, bool nextTriggered);
  void disableFastInitialRefresh();

 public:
  ~ReaderActivity() override;
  void bindGrant(bobo::svc::ReaderKey key, bobo::svc::ReaderSource source, int restoredPercent) {
    grant_ = key;
    source_ = source;
    restoredPercent_ = restoredPercent;
  }
  const ReaderActivity* grantedReader() const override { return borrowed() ? this : nullptr; }
  bool belongsTo(bobo::svc::ReaderCaller c) const {
    return borrowed() && c.owner == grant_.caller.owner && c.session == grant_.caller.session;
  }
  bool isWeReadApp() const override { return weread::installed() && !borrowed(); }
  LockScreen lockScreen() const override;

  static std::unique_ptr<ReaderActivity> create(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                                std::string path, bool allowFastInitialRefresh);

  void onEnter() override;
  void onExit() override;
  void render(RenderLock&& lock) override;

  bool isReaderActivity() const final { return true; }
  bool firstPageShown() const { return pageRendered.load(std::memory_order_acquire); }
  bool handleForcedRefresh() final;
};
