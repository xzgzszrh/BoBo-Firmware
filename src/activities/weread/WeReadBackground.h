#pragma once

#include <atomic>

#include "WeReadSkillClient.h"
#include "reading/CoverJobs.h"

// Process-lifetime owner: leaving a tab never destroys an in-flight HTTP
// request. The UI thread and the WeReadStreamer task submit/take jobs; the
// worker publishes once.
class WeReadBackground {
 public:
  enum class Job {
    Recommendations,
    Search,
    Stats,
    Covers,
    BookExtra,
    Reviews,
    // The shelf's books without intro / rating yet (ids in `covers`), one request.
    ShelfExtras,
    LocalCovers,
    Highlights,
    Thoughts,
    ReadingSync,
    CompatibilityProbe,
    Capabilities,
    ReadSyncProbe,
    NativeProgressProbe,
    AddToShelf
  };
  struct CommunityRequest {
    uint32_t chapter = 0, cursor = 0;
    uint64_t syncKey = 0;
    std::string range;
    std::string etag;  // the chapter's saved underlines (a match is not downloaded again)
    bool includeThoughts = false, allChapters = false;
  };
  static WeReadBackground& instance();
  bool startCommunity(Job job, const std::string& bookId, const CommunityRequest& request,
                      bool offlineApproved = false);
  unsigned completed() const { return completed_.load(); }
  unsigned total() const { return total_.load(); }
  bool start(Job job, const std::string& keyword = {}, int cursor = 0,
             const std::vector<WeReadSkill::RecommendBook>* covers = nullptr, bool offlineApproved = false,
             const CommunityRequest* community = nullptr, const covers::Request* local = nullptr, size_t localCount = 0,
             uint32_t* startedGeneration = nullptr);
  void cancel(uint32_t generation = 0);
  void cancelNetwork();
  uint32_t generation() const { return generation_; }
  bool takeResult();
  bool busy() const { return running_.load(); }
  Job activeJob() const { return announcedJob_.load(); }
  bool ready() const { return ready_.load(); }
  bool take(std::vector<WeReadSkill::RecommendBook>& books, std::vector<WeReadSkill::SearchResultItem>& search,
            WeReadSkill::Stats& stats);

 private:
  static void task(void* context);
  void run();
  std::atomic<uint32_t> generation_{0};
  std::vector<covers::Request> localPage_;  // present only during a sized local-cover batch
  Job job_ = Job::Recommendations;
  std::atomic<Job> announcedJob_{Job::Recommendations};
  std::atomic<bool> running_{false};
  std::atomic<bool> ready_{false};
  std::atomic<bool> cancelled_{false};
  std::string keyword_;
  int cursor_ = 0;
  bool succeeded_ = false;
  bool offlineApproved_ = false;
  void fetchBookExtras();
  void buildLocalCovers();
  void fetchCommunity();
  CommunityRequest community_;
  std::atomic<unsigned> completed_{0}, total_{0};
  WeReadCommunity::HighlightPage highlights_;
  WeReadCommunity::ThoughtPage thoughts_;
  std::vector<WeReadSkill::RecommendBook> books_;
  std::vector<WeReadSkill::SearchResultItem> search_;
  WeReadSkill::Stats stats_;
};
