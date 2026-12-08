#include "WeReadBackground.h"
#include "apps/WeReadInstall.h"
#include <bobo/time.h>
#include <Logging.h>
#include <Memory.h>
#include <bobo/net_wifi.h>
#include <bobo/os.h>

#include "CrossPointSettings.h"
#include <bobo/net.h>
#include "WeReadCommunityStore.h"
#include "WeReadCompatibilitySync.h"
#include "WeReadCoverUi.h"
#include "WeReadNativeRead.h"
#include "WeReadReadingSync.h"
#include "activities/reader/WeReadStreamer.h"
#include "reading/LocalCoverProducer.h"
#include <bobo/sys.h>
WeReadBackground& WeReadBackground::instance() {
  static WeReadBackground worker;
  return worker;
}

bool WeReadBackground::start(Job job, const std::string& keyword, int cursor,
                             const std::vector<WeReadSkill::RecommendBook>* covers, bool offlineApproved,
                             const CommunityRequest* community, const covers::Request* local, size_t localCount,
                             uint32_t* startedGeneration) {
  // Local library thumbnails share this worker, not the WeRead app or account.
  if (job != Job::LocalCovers && !weread::installed()) return false;
  if (localCount && (job != Job::LocalCovers || !local || localCount > covers::CoverJobs::kMaxRequests)) return false;
  bool idle = false;
  if (!running_.compare_exchange_strong(idle, true)) return false;
  auto token = ++generation_;
  if (!token) token = ++generation_;
  if (localCount) localPage_.assign(local, local + localCount);
  ready_.store(false);
  cancelled_.store(false);
  job_ = job;
  announcedJob_.store(job);
  offlineApproved_ = offlineApproved;
  community_ = community ? *community : CommunityRequest{};
  completed_.store(0);
  total_.store(0);
  keyword_ = keyword;
  cursor_ = cursor;
  books_.clear();
  search_.clear();
  stats_ = {};
  if (covers) books_ = *covers;
  succeeded_ = false;
  // HTTP/TLS + image decoder stack; one worker for both tabs, never one per
  // cover. All variable-size results live in this process-lifetime owner. The
  // stack stays in internal RAM: jobs read NVS (the BoBo token) and may start
  // Wi-Fi, which a PSRAM stack must not.
  if (bobo::os::spawn({"WeReadBrowse", 12288, 1, bobo::os::Core::Background}, task, this)) {
    if (startedGeneration) *startedGeneration = token;
    return true;
  }
  std::vector<covers::Request>().swap(localPage_);
  running_.store(false);
  LOG_ERR("WRBG", "Cannot allocate browse worker (internal largest block %u)",
          static_cast<unsigned>(bobo::sys::max_alloc_heap()));
  return false;
}

void WeReadBackground::cancel(uint32_t generation) {
  if (generation == 0 || generation == generation_) cancelled_.store(true);
}

void WeReadBackground::cancelNetwork() { cancelled_.store(true); }

void WeReadBackground::task(void* context) {
  auto& self = *static_cast<WeReadBackground*>(context);
  self.run();
  std::vector<covers::Request>().swap(self.localPage_);
  self.highlights_ = {};
  self.thoughts_ = {};
  self.ready_.store(true);
  // Last access to the owner before deleting this task. A later start can
  // reuse its buffers only after observing running_ == false.
  self.running_.store(false);
  bobo::os::task_exit();
}

void WeReadBackground::run() {
  if (job_ == Job::LocalCovers) {
    buildLocalCovers();
    return;
  }
  if (!weread::installed() || cancelled_.load() ||
      (!offlineApproved_ && SETTINGS.wereadNetworkMode != CrossPointSettings::WEREAD_NETWORK_ONLINE))
    return;
  while (WeReadStreamer::networkBusy() && !cancelled_.load()) bobo::os::sleep_ms(50);
  if (cancelled_.load()) return;
  const auto started = bobo::time::millis();
  // net: one background network job at a time, none during a voice chat.
  bobo::net::JobSlot slot(15000, &cancelled_);
  if (!slot.held() || cancelled_.load()) return;
  // The radio for this job: brought up when it is down, let go when the job ends.
  bobo::net::Lease wifi;
  if (!wifi.wait(8000, &cancelled_) || cancelled_.load()) return;
  bobo::net::Transfer transfer;
  auto& client = WeReadSkill::Client::getInstance();
  switch (job_) {
    case Job::ReadingSync:
      // With a book id: that book only (the upload before sleep).
      succeeded_ = keyword_.empty() ? WeReadReadingSync::synchronize(cursor_ != 0, &cancelled_)
                                    : WeReadReadingSync::uploadBook(keyword_.c_str(), &cancelled_);
      if (!succeeded_)
        LOG_INF("RDSYNC", "Sync failed: %s", WeReadReadingSync::statusName(WeReadReadingSync::status()));
      break;
    case Job::CompatibilityProbe:
      if (cursor_ == 3) {
        succeeded_ = WeReadCompatibilitySync::inspectProgress(keyword_.c_str());
        break;
      }
      if (cursor_ == 4) {
        succeeded_ = WeReadReadingSync::prepareCompatibility(keyword_.c_str());
        break;
      }
      if (cursor_ == 5) {
        succeeded_ = WeReadReadingSync::verifyCompatibility(keyword_.c_str(), 60);
        break;
      }
      succeeded_ = cursor_ == 2 ? WeReadReadingSync::verifyCompatibility(keyword_.c_str())
                                : WeReadCompatibilitySync::inspectCurrentSession(keyword_.c_str(), cursor_ == 1);
      break;
    case Job::Capabilities:
      succeeded_ = client.inspectCapabilities();
      break;
    case Job::NativeProgressProbe:
      WeReadNativeRead::inspectProgress(keyword_.c_str());
      break;
    case Job::AddToShelf:
      succeeded_ = WeReadNativeRead::addToShelf(keyword_.c_str(), &cancelled_) == WeReadNativeRead::Result::Ok;
      break;
    case Job::ReadSyncProbe: {
      // The per-book read-back sync uses; SYNC_READBACK:<id> shows the web reader's record to compare.
      WeReadNativeRead::Remote remote;
      const auto result = WeReadNativeRead::fetch(keyword_.c_str(), remote);
      succeeded_ = result == WeReadNativeRead::Result::Ok;
      if (succeeded_ && cursor_ == 1) {
        const auto sent = WeReadNativeRead::report(keyword_.c_str(), remote.position, 0);
        LOG_INF("RDSYNC", "Unchanged position report result=%u", unsigned(sent));
      }
      LOG_INF("RDSYNC", "Probe result=%u seconds=%u chapter=%u offset=%u progress=%u updated=%u", unsigned(result),
              remote.readingSeconds, remote.position.chapterUid, remote.position.chapterOffset, remote.position.percent,
              remote.updatedAt);
      break;
    }
    case Job::Recommendations:
      succeeded_ = client.fetchRecommendations(books_, 12, cursor_);
      if (succeeded_ && !cancelled_.load()) client.saveCachedRecommendations(books_);
      break;
    case Job::Search:
      succeeded_ = client.search(keyword_.c_str(), search_, 10, 12);
      break;
    case Job::Stats:
      succeeded_ = client.fetchReadData(stats_);
      if (!cancelled_.load()) {
        client.fetchProfile(stats_);
        if (succeeded_) client.saveCachedStats(stats_);
      }
      if (!cancelled_.load() && !stats_.avatarUrl.empty())
        WeReadCoverUi::downloadCoverToBmp("profile-avatar", stats_.avatarUrl);
      break;
    case Job::Highlights:
    case Job::Thoughts:
      fetchCommunity();
      break;
    case Job::LocalCovers:
      break;
    case Job::BookExtra:
    case Job::Reviews:
    case Job::ShelfExtras:
      fetchBookExtras();
      break;
    case Job::Covers: {
      succeeded_ = true;
      // List responses can omit ratings. Fill the visible ones from SD, else one
      // request for all of them; a cached zero is a valid unrated result.
      std::vector<std::string> missing;
      for (auto& book : books_) {
        std::string intro;
        std::vector<WeReadSkill::ReviewItem> reviews;
        if (book.rating == 0 && !client.loadCachedBookExtra(book.bookId.c_str(), intro, book.rating, reviews))
          missing.push_back(book.bookId);
      }
      if (!missing.empty() && !cancelled_.load())
        client.fetchBooks(missing, true, false, [&](WeReadSkill::BookExtra& extra) {
          for (auto& book : books_)
            if (book.bookId == extra.bookId) book.rating = extra.rating;
          client.saveCachedBookExtra(extra.bookId.c_str(), extra.intro, extra.rating, {});
        });
      for (auto& book : books_) {
        if (cancelled_.load()) break;
        if (!book.coverUrl.empty()) WeReadCoverUi::downloadCoverToBmp(book.bookId, book.coverUrl);
      }
      break;
    }
  }
  if (cancelled_.load()) succeeded_ = false;
  LOG_INF("WRBG", "job=%d finished in %lu ms, success=%d", static_cast<int>(job_), bobo::time::millis() - started, succeeded_);
}

bool WeReadBackground::take(std::vector<WeReadSkill::RecommendBook>& books,
                            std::vector<WeReadSkill::SearchResultItem>& search, WeReadSkill::Stats& stats) {
  if (running_.load() || !ready_.exchange(false)) return false;
  books = std::move(books_);
  search = std::move(search_);
  stats = std::move(stats_);
  return succeeded_;
}

// Intro, rating, cover and reviews in one request: the book page's book
// (BookExtra, Reviews) or the shelf's books that have none yet (ShelfExtras,
// ids in books_). Each book lands in its meta.json as it arrives; covers are
// downloaded once the request is done (never two TLS sessions at once).
void WeReadBackground::fetchBookExtras() {
  auto& client = WeReadSkill::Client::getInstance();
  std::vector<std::string> ids;
  std::vector<std::pair<std::string, std::string>> covers;
  if (job_ == Job::ShelfExtras)
    for (const auto& book : books_) ids.push_back(book.bookId);
  else
    ids.push_back(keyword_);
  total_.store(ids.size());
  const bool info = job_ != Job::Reviews;
  const bool reviews = job_ == Job::Reviews || cursor_ != 0;
  unsigned saved = 0;
  client.fetchBooks(ids, info, reviews, [&](WeReadSkill::BookExtra& book) {
    if (cancelled_.load()) return;
    std::string intro;
    int rating = 0;
    std::vector<WeReadSkill::ReviewItem> kept;
    client.loadCachedBookExtra(book.bookId.c_str(), intro, rating, kept);
    if (book.info) {
      intro = std::move(book.intro);
      rating = book.rating;
      if (!book.cover.empty()) covers.emplace_back(book.bookId, std::move(book.cover));
    }
    if (book.hasReviews) kept = std::move(book.reviews);
    client.saveCachedBookExtra(book.bookId.c_str(), intro, rating, kept);
    completed_.store(++saved);
  });
  for (const auto& [id, url] : covers) {
    if (cancelled_.load()) break;
    WeReadCoverUi::downloadCoverToBmp(id, url);
  }
  succeeded_ = saved > 0;
}

bool WeReadBackground::takeResult() {
  if (running_.load() || !ready_.exchange(false)) return false;
  return succeeded_;
}

void WeReadBackground::buildLocalCovers() {
  // Keep legacy system-home destinations working. S6 passes the visible page
  // directly, without putting filesystem paths in a network response type.
  for (const auto& request : localPage_) {
    if (cancelled_.load()) return;
    succeeded_ |= covers::buildLocal(request, covers::CoverJobs::pathFor(request), cancelled_);
  }
  if (cursor_ > 0 && cursor_ <= 512) {
    for (const auto& request : books_) {
      if (cancelled_.load()) return;
      succeeded_ |= covers::buildLocal({request.bookId, cursor_ * 3 / 5, cursor_}, request.coverUrl, cancelled_);
    }
  }
  LOG_DBG("WRBG", "Local thumbnail cache pass finished");
}

bool WeReadBackground::startCommunity(Job job, const std::string& id, const CommunityRequest& request, bool approved) {
  return start(job, id, 0, nullptr, approved, &request);
}

void WeReadBackground::fetchCommunity() {
  if (community_.chapter == WeReadCommunity::kMyNotes) {
    if (WeReadSkill::Client::getInstance().fetchMyHighlights(keyword_.c_str(), highlights_) && !cancelled_.load())
      succeeded_ = WeReadCommunity::saveHighlights(keyword_.c_str(), WeReadCommunity::kMyNotes, highlights_);
    return;
  }
  if (!WeReadCommunity::sharedCommunity(keyword_)) {
    succeeded_ = true;
    return;
  }
  auto& client = WeReadSkill::Client::getInstance();
  if (job_ == Job::Thoughts) {
    WeReadCommunity::Highlight highlight;
    highlight.chapterUid = community_.chapter;
    highlight.range = community_.range;
    if (client.fetchHighlightThoughts(keyword_.c_str(), highlight, community_.cursor, community_.syncKey, thoughts_) &&
        !cancelled_.load())
      succeeded_ = WeReadCommunity::saveThoughts(keyword_.c_str(), highlight, community_.cursor, thoughts_);
    return;
  }
  bool unchanged = false;
  highlights_.etag = community_.etag;
  const bool loaded = community_.chapter
                          ? client.fetchChapterUnderlines(keyword_.c_str(), community_.chapter, highlights_, unchanged)
                          : client.fetchPopularHighlights(keyword_.c_str(), 0, highlights_);
  if (!loaded || cancelled_.load()) return;
  if (unchanged) {
    // The chapter's saved copy still holds: no parse, no re-anchoring, no SD write.
    succeeded_ = true;
    return;
  }
  if (community_.chapter) WeReadCommunity::populateChapterText(keyword_.c_str(), community_.chapter, highlights_);
  succeeded_ = WeReadCommunity::saveHighlights(keyword_.c_str(), community_.chapter, highlights_);
  if (!community_.allChapters) return;
  bobo::storage::File toc;
  uint32_t count = 0;
  auto record = makeUniqueNoThrow<WeReadStore::TocRecord>();
  if (!record || !WeReadStore::openToc(WeReadStore::tocPath(keyword_.c_str()), toc, count)) {
    succeeded_ = false;
    return;
  }
  bool complete = succeeded_;
  total_.store(count);
  for (uint32_t i = 0; i < count; ++i) {
    if (cancelled_.load()) return;
    if (!WeReadStore::readTocRecord(toc, i, *record)) {
      complete = false;
      break;
    }
    const uint32_t uid = strtoul(record->chapterUid, nullptr, 10);
    if (uid && record->wordCount) {
      highlights_.etag.clear();
      if (client.fetchChapterUnderlines(keyword_.c_str(), uid, highlights_, unchanged)) {
        WeReadCommunity::populateChapterText(keyword_.c_str(), uid, highlights_);
        complete &= WeReadCommunity::saveHighlights(keyword_.c_str(), uid, highlights_);
        if (community_.includeThoughts) {
          std::sort(highlights_.items.begin(), highlights_.items.end(),
                    [](const auto& a, const auto& b) { return a.readers > b.readers; });
          for (size_t j = 0; j < std::min(size_t(3), highlights_.items.size()) && !cancelled_.load(); ++j) {
            const auto& highlight = highlights_.items[j];
            if (client.fetchHighlightThoughts(keyword_.c_str(), highlight, 0, 0, thoughts_))
              complete &= WeReadCommunity::saveThoughts(keyword_.c_str(), highlight, 0, thoughts_);
            else
              complete = false;
          }
        }
      } else
        complete = false;
    }
    completed_.store(i + 1);
  }
  succeeded_ = complete;
}
