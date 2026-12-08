#include "WeReadDownloads.h"
#include "apps/WeReadInstall.h"

#include <GfxRenderer.h>
#include <bobo/storage.h>
#include <Logging.h>
#include <Memory.h>
#include <SdPaths.h>
#include <bobo/net_wifi.h>

#include <algorithm>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

#include "CrossPointSettings.h"
#include <bobo/net.h>
#include "WeReadJobRunner.h"
#include "WeReadShelfActivity.h"
#include "activities/Activity.h"
#include "activities/ActivityManager.h"
#include "activities/reader/WeReadStreamer.h"
#include <bobo/time.h>
extern GfxRenderer renderer;

namespace WeReadDownloads {
namespace {
constexpr uint32_t kWifiTimeoutMs = 20000;

std::mutex lock;  // queue_ and failed_: the shelf reads them from the render task
std::deque<WeReadStore::ShelfRecord> queue_;
std::vector<std::string> failed_, paid_;  // paid_: stopped on chapters the account may not read
std::unique_ptr<WeReadJobRunner> runner_;
bool running_ = false;  // the front book is on the runner
uint32_t waitingForWifiSince_ = 0;
uint8_t percent_ = 0;
uint32_t revision_ = 0;

bool queued(const char* id) {
  return std::any_of(queue_.begin(), queue_.end(), [id](const auto& b) { return !strcmp(b.bookId, id); });
}

void forgetFailure(const char* id) {
  failed_.erase(std::remove(failed_.begin(), failed_.end(), std::string(id)), failed_.end());
  paid_.erase(std::remove(paid_.begin(), paid_.end(), std::string(id)), paid_.end());
}

// The front book is done (or failed): next.
void popFront(const bool ok, const bool paid = false) {
  std::lock_guard<std::mutex> guard(lock);
  if (queue_.empty()) return;
  if (!ok) (paid ? paid_ : failed_).emplace_back(queue_.front().bookId);
  LOG_INF("WRDL", "%s: %s", queue_.front().bookId,
          ok ? "downloaded" : paid ? "needs a purchase or membership" : "failed");
  queue_.pop_front();
  running_ = false;
  percent_ = 0;
  ++revision_;
}

bool startFront() {
  if (!runner_) runner_ = makeUniqueNoThrow<WeReadJobRunner>(renderer);
  if (!runner_) return false;
  WeReadClient::DownloadOptions options;
  options.chapterScope = WeReadClient::DownloadOptions::ChapterScope::WholeBook;
  options.imagePolicy = WeReadStore::ImagePolicy::Embed;
  std::lock_guard<std::mutex> guard(lock);
  if (queue_.empty()) return false;
  running_ = runner_->start(WeReadJobRunner::Job::DownloadBook, &queue_.front(), options);
  percent_ = 0;
  ++revision_;
  return running_;
}
}  // namespace

void enqueue(const std::vector<WeReadStore::ShelfRecord>& books) {
  if (!weread::installed()) return;
  std::lock_guard<std::mutex> guard(lock);
  for (const auto& book : books) {
    if (!book.bookId[0] || queued(book.bookId) || WeReadStore::isBookComplete(book.bookId)) continue;
    forgetFailure(book.bookId);
    queue_.push_back(book);
  }
  ++revision_;
}

Status status(const char* id) {
  std::lock_guard<std::mutex> guard(lock);
  if (!queue_.empty() && !strcmp(queue_.front().bookId, id) && running_) return {State::Downloading, percent_};
  if (queued(id)) return {State::Queued, 0};
  if (std::find(failed_.begin(), failed_.end(), std::string(id)) != failed_.end()) return {State::Failed, 0};
  if (std::find(paid_.begin(), paid_.end(), std::string(id)) != paid_.end()) return {State::NeedsPurchase, 0};
  return {};
}

uint32_t revision() {
  std::lock_guard<std::mutex> guard(lock);
  return revision_;
}

void cancelAll() {
  if (runner_ && runner_->busy()) runner_->cancel();
  if (runner_) runner_->reset();
  {
    std::lock_guard<std::mutex> guard(lock);
    queue_.clear();
    failed_.clear();
    paid_.clear();
    running_ = false;
    waitingForWifiSince_ = 0;
    ++revision_;
  }
}

void tick() {
  if (!weread::installed()) return;
  bool empty;
  {
    std::lock_guard<std::mutex> guard(lock);
    empty = queue_.empty();
  }
  if (empty) return;

  // A book is open: hand it the network and the heap, resume after.
  if (activityManager.isReaderActivity()) {
    if (running_ && runner_) {
      runner_->cancel();
      runner_->reset();
      std::lock_guard<std::mutex> guard(lock);
      running_ = false;
      ++revision_;
    }
    return;
  }

  if (running_) {
    if (!runner_->poll()) return;
    switch (runner_->state()) {
      case WeReadJobRunner::State::Running: {
        const uint32_t total = runner_->total();
        const auto percent =
            static_cast<uint8_t>(total ? std::min<uint32_t>(99, runner_->completed() * 100 / total) : 0);
        std::lock_guard<std::mutex> guard(lock);
        if (percent != percent_) {
          percent_ = percent;
          ++revision_;
        }
        return;
      }
      case WeReadJobRunner::State::Succeeded:
      case WeReadJobRunner::State::Failed:
      case WeReadJobRunner::State::Cancelled:
      case WeReadJobRunner::State::AwaitingScan: {
        const bool ok = runner_->state() == WeReadJobRunner::State::Succeeded;
        const bool paid = !ok && runner_->error() == WeReadClient::Error::PaymentRequired;
        runner_->reset();
        popFront(ok, paid);
        WeReadShelfActivity::markDirty();
        std::lock_guard<std::mutex> guard(lock);
        if (queue_.empty()) runner_.reset();
        return;
      }
      default:
        return;
    }
  }

  if (!bobo::net::online()) {
    if (!waitingForWifiSince_) {
      waitingForWifiSince_ = bobo::time::millis();
      bobo::net::request();
    } else if (bobo::time::millis() - waitingForWifiSince_ > kWifiTimeoutMs) {
      waitingForWifiSince_ = 0;
      std::lock_guard<std::mutex> guard(lock);
      LOG_ERR("WRDL", "No network: dropping %u queued book(s)", static_cast<unsigned>(queue_.size()));
      for (const auto& book : queue_) failed_.emplace_back(book.bookId);
      queue_.clear();
      ++revision_;
    }
    return;
  }
  waitingForWifiSince_ = 0;
  // The streamer writes the same chapter files; a whole-book job must not race it.
  if (WeReadStreamer::downloading()) WeReadStreamer::stop(true);
  if (!startFront()) popFront(false);
}

bool deleteDownloaded(const char* id) {
  if (!weread::installed() || !id || !*id) return false;
  {
    std::lock_guard<std::mutex> guard(lock);
    if (!queue_.empty() && !strcmp(queue_.front().bookId, id) && running_) return false;  // downloading now
    queue_.erase(std::remove_if(queue_.begin(), queue_.end(), [id](const auto& b) { return !strcmp(b.bookId, id); }),
                 queue_.end());
    forgetFailure(id);
    ++revision_;
  }
  WeReadStreamer::cancelWholeBook(id);
  const std::string dir = WeReadStore::bookDirectory(id);
  const std::string reader = dir + "/reader.bobo";
  bobo::storage::remove((dir + "/complete.bin").c_str());
  bobo::storage::remove((dir + "/download.scan.v2").c_str());
  bobo::storage::removeDir((dir + "/text").c_str());
  bobo::storage::remove(reader.c_str());
  // The layout the reader built from it (Epub's cache directory naming).
  const std::string cache = sdpaths::epubCacheDir(reader);
  bobo::storage::removeDir((cache + "/sections").c_str());
  bobo::storage::removeDir((cache + "/html").c_str());
  bobo::storage::remove((cache + "/book.bin").c_str());
  WeReadShelfActivity::markDirty();
  LOG_INF("WRDL", "%s: download deleted", id);
  return true;
}

}  // namespace WeReadDownloads
