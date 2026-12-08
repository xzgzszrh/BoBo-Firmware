#pragma once

#include <ArduinoJson.h>
#include <WeReadStore.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "WeReadCommunityData.h"
#include "WeReadReadingData.h"
#include <Arduino.h>
namespace WeReadSkill {

struct RecommendBook {
  std::string bookId;
  std::string title;
  std::string author;
  std::string coverUrl;
  std::string intro;
  std::string category;
  std::string reason;
  std::string ratingTitle;  // 神作 / 力荐 / 好评如潮 …
  int rating = 0;
  int readingCount = 0;
  int searchIdx = 0;
};

struct ReviewItem {
  std::string authorName;
  int star = 0;  // 20, 40, 60, 80, 100
  std::string content;
};

struct SearchResultItem {
  std::string bookId;
  std::string title;
  std::string author;
  std::string coverUrl;
  std::string category;
  std::string intro;
  int rating = 0;
};

// One book from POST /api/device/v1/weread/books: info (title, author, intro,
// rating, cover) and/or reviews, whichever was asked for and came back.
struct BookExtra {
  std::string bookId, title, author, cover, intro;
  int rating = 0;
  bool info = false, hasReviews = false;
  std::vector<ReviewItem> reviews;
};

class Client {
 public:
  static Client& getInstance();

  // Skill calls go through BoBo Cloud, which holds the API Key (the user's
  // weread-skill connection): available when the device is bound to a BoBo
  // account, no key from older firmware still waits to be moved there
  // (WeReadSkillCloudActivity) and the cloud has not just said it has no key.
  bool isAvailable() const;

  enum class CloudState : uint8_t { Unknown, Ready, Missing };
  // What the last cloud answer said about the key; Missing turns back into
  // Unknown after ten minutes so a key entered on the website is picked up.
  CloudState cloudState() const;
  void noteCloudState(CloudState state);
  struct CloudStatus {
    int http = 0;  // HTTP status of the check, -1 offline
    bool configured = false;
    std::string setupUrl;  // the website page where the key is entered
    std::string keyHint;   // last four characters of the cloud key
  };
  // GET /api/device/v1/weread/skill. Blocking HTTPS: worker tasks only.
  bool fetchCloudStatus(CloudStatus& out);

  // Flash cache (instant local loading)
  bool loadCachedStats(Stats& outStats);
  void saveCachedStats(const Stats& stats);

  bool loadCachedRecommendations(std::vector<RecommendBook>& outBooks);
  void saveCachedRecommendations(const std::vector<RecommendBook>& books);

  bool loadCachedBookExtra(const char* bookId, std::string& outIntro, int& outRating,
                           std::vector<ReviewItem>& outReviews);
  void saveCachedBookExtra(const char* bookId, const std::string& intro, int rating,
                           const std::vector<ReviewItem>& reviews);

  // Endpoints BoBo Cloud trims for the device (docs/API.md §6.8); the replies
  // are streamed, never held whole. Blocking HTTPS: worker tasks only.
  // A chapter's most-read underlines (at most MAX_CHAPTER_HIGHLIGHTS). out.etag
  // goes along; when the cloud says the chapter is unchanged, out is left as is
  // and `unchanged` is set.
  bool fetchChapterUnderlines(const char* bookId, uint32_t chapter, WeReadCommunity::HighlightPage& out,
                              bool& unchanged);
  // The reading statistics the Me page shows: one ~1 KB summary.
  bool fetchReadData(Stats& outStats);
  bool validateApiKey();
  // Up to 15 books in one request; `each` gets every book as its line arrives.
  // False when the reply did not arrive whole.
  bool fetchBooks(const std::vector<std::string>& bookIds, bool info, bool reviews,
                  const std::function<void(BookExtra&)>& each);

  // Gateway calls relayed as they are (POST /api/device/v1/weread/skill).
  bool fetchPopularHighlights(const char* bookId, uint32_t chapter, WeReadCommunity::HighlightPage& out);
  // The account's own highlights in the book (/book/bookmarklist), in reading order.
  bool fetchMyHighlights(const char* bookId, WeReadCommunity::HighlightPage& out);
  bool fetchHighlightThoughts(const char* bookId, const WeReadCommunity::Highlight& highlight, uint32_t cursor,
                              uint64_t syncKey, WeReadCommunity::ThoughtPage& out);
  bool inspectCapabilities();
  bool fetchProfile(Stats& outStats);
  void invalidateStats();
  bool fetchRecommendations(std::vector<RecommendBook>& outBooks, int count = 12, int maxIdx = 0);
  bool search(const char* keyword, std::vector<SearchResultItem>& outResults, int scope = 10, int count = 15);

 private:
  Client() = default;
  std::mutex statsMutex_;
  Stats cachedStats_;
  bool statsLoaded_ = false;
  bool post(const char* apiName, const String& extraJson, String& outResponse);
  // post() and parse the whole response into doc; the raw text is freed on return.
  bool postJson(const char* apiName, const String& extraJson, JsonDocument& doc);
};

// What a WeRead screen shows when a Skill request failed: while a key from
// older firmware still waits on the device, that it must be moved first.
const char* failureText();

}  // namespace WeReadSkill
