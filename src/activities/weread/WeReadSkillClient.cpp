#include "WeReadSkillClient.h"
#include "apps/WeReadInstall.h"
#include <bobo/time.h>
#include <HalMemory.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <SdPaths.h>
#include <SupportEvents.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>

#include "CrossPointSettings.h"
#include "WeReadNativeRead.h"
#include "network/BoBoCloud.h"
#include "util/PsramJson.h"
#include <bobo/sys.h>
namespace WeReadSkill {

namespace {
constexpr const char* kStatsCachePath = BOBO_SD_WEREAD_DIR "/stats_cache.json";
constexpr const char* kRecCachePath = BOBO_SD_WEREAD_DIR "/rec_cache.json";

// Escape string for JSON
String escapeJson(const char* s) {
  if (!s) return "";
  String out;
  while (*s) {
    if (*s == '"')
      out += "\\\"";
    else if (*s == '\\')
      out += "\\\\";
    else if (*s == '\n')
      out += "\\n";
    else if (*s == '\r')
      out += "\\r";
    else if (*s == '\t')
      out += "\\t";
    else
      out += *s;
    s++;
  }
  return out;
}

// "bookId":"<id>" request parameter.
String bookIdParam(const char* id) {
  String param = "\"bookId\":\"";
  param += escapeJson(id);
  param += "\"";
  return param;
}

// A small JSON cache file into a String; false when absent or unreadable.
bool readCacheFile(const std::string& path, String& out) {
  if (!bobo::storage::exists(path.c_str())) return false;
  bobo::storage::File f;
  if (!bobo::storage::openFileForRead("WR", path, f)) return false;
  char buf[256];
  size_t bytes = 0;
  while ((bytes = f.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf))) > 0) {
    out.concat(buf, bytes);
  }
  return true;
}

void writeJson(bobo::storage::File& f, const JsonDocument& doc) {
  String jsonStr;
  serializeJson(doc, jsonStr);
  f.write(reinterpret_cast<const uint8_t*>(jsonStr.c_str()), jsonStr.length());
}

// The Skill API Key lives only in BoBo Cloud (the user's weread-skill
// connection). Every gateway call goes through BoBo Cloud, which adds the key.
// A "no key in the cloud" answer is remembered for a while so screens stop asking.
std::atomic<uint8_t> lastCloudState{0};
std::atomic<uint32_t> lastCloudStateAt{0};
constexpr uint32_t kMissingRecheckMs = 10 * 60 * 1000;

void noteCloud(const Client::CloudState state) {
  lastCloudState.store(static_cast<uint8_t>(state));
  lastCloudStateAt.store(bobo::time::millis());
}

// A trimmed-endpoint answer: 409 means the cloud has no usable key.
bool noteReply(const char* what, const int status, const std::string& error) {
  support::recordSkillResult(status, status == 200 || status == 304 ? 0 : -1);
  if (status == 200 || status == 304) {
    noteCloud(Client::CloudState::Ready);
    return true;
  }
  if (status == 409) {
    noteCloud(Client::CloudState::Missing);
    LOG_ERR("WRSKILL", "%s: %s - set the Skill API Key on the BoBo website", what, error.c_str());
  } else {
    LOG_ERR("WRSKILL", "%s via BoBo Cloud failed: status=%d %s", what, status, error.c_str());
  }
  return false;
}

// An NDJSON reply one line at a time: only the current line is held (PSRAM, at
// most `cap` bytes), never the reply. ended() when it stopped on a line break.
class Lines {
 public:
  explicit Lines(const size_t cap) : buffer_(HalMemory::allocatePsram(cap)), cap_(cap) {}
  bool ok() const { return buffer_ != nullptr; }
  template <typename Each>
  bool feed(const uint8_t* data, const size_t len, Each&& each) {
    for (size_t i = 0; i < len; ++i) {
      if (data[i] != '\n') {
        if (used_ >= cap_) return false;
        buffer_[used_++] = data[i];
        continue;
      }
      if (used_ && !each(reinterpret_cast<const char*>(buffer_.get()), used_)) return false;
      used_ = 0;
    }
    return true;
  }
  bool ended() const { return used_ == 0; }

 private:
  HalMemory::PsramBuffer buffer_;
  size_t cap_, used_ = 0;
};
}  // namespace

const char* failureText() { return SETTINGS.wereadLegacyKey[0] ? tr(STR_WRK_MOVE_FIRST) : tr(STR_WR_REQUEST_FAILED); }

Client& Client::getInstance() {
  static Client client;
  return client;
}

Client::CloudState Client::cloudState() const {
  const auto state = static_cast<CloudState>(lastCloudState.load());
  if (state == CloudState::Missing && bobo::time::millis() - lastCloudStateAt.load() >= kMissingRecheckMs) return CloudState::Unknown;
  return state;
}

void Client::noteCloudState(const CloudState state) { noteCloud(state); }

bool Client::isAvailable() const {
  return weread::installed() && bobocloud::status().bound && !SETTINGS.wereadLegacyKey[0] && cloudState() != CloudState::Missing;
}

bool Client::fetchCloudStatus(CloudStatus& out) {
  out = {};
  JsonDocument doc(psramJson());
  out.http = bobocloud::wereadRequest("GET", "/skill", "", doc);
  if (out.http != 200) return false;
  out.configured = doc["configured"] | false;
  out.setupUrl = doc["setupUrl"] | "";
  out.keyHint = doc["keyHint"] | "";
  noteCloud(out.configured ? CloudState::Ready : CloudState::Missing);
  return true;
}

bool Client::post(const char* apiName, const String& extraJson, String& outResponse) {
  outResponse = "";
  if (!isAvailable()) return false;
  std::string reqBody = "{\"api_name\":\"";
  reqBody += apiName;
  reqBody += "\",\"params\":{";
  reqBody += extraJson.c_str();
  reqBody += "}}";
  // Large Strings land in PSRAM where there is one.
  const size_t maxResponse = bobo::sys::psram_size() > 0 ? 512 * 1024 : 64 * 1024;
  std::string error;
  const int status = bobocloud::wereadSkill(reqBody, outResponse, maxResponse, error);
  support::recordSkillResult(status, status == 200 ? 0 : -1);
  if (status != 200) {
    if (status == 409) {
      // weread_key_missing / weread_key_rejected: the key is set on the BoBo website.
      noteCloud(CloudState::Missing);
      LOG_ERR("WRSKILL", "API %s: %s - set the Skill API Key on the BoBo website", apiName, error.c_str());
    } else {
      LOG_ERR("WRSKILL", "API %s via BoBo Cloud failed: status=%d %s", apiName, status, error.c_str());
    }
    return false;
  }
  noteCloud(CloudState::Ready);
  JsonDocument check(psramJson());
  JsonDocument filter(psramJson());
  filter["errcode"] = true;
  filter["errCode"] = true;
  filter["errmsg"] = true;
  filter["errMsg"] = true;
  filter["upgrade_info"] = true;
  if (deserializeJson(check, outResponse, DeserializationOption::Filter(filter)) != DeserializationError::Ok) {
    LOG_ERR("WRSKILL", "API %s: response is not JSON (%u bytes)", apiName, static_cast<unsigned>(outResponse.length()));
    return false;
  }
  const int errcode = check["errcode"] | (check["errCode"] | 0);
  support::recordSkillResult(status, errcode);
  if (errcode != 0) {
    LOG_ERR("WRSKILL", "API %s rejected: errcode=%d %s", apiName, errcode, check["errmsg"] | (check["errMsg"] | ""));
    return false;
  }
  // upgrade_info only says a newer skill version exists; the data in the same
  // response is still valid, so it must not fail every call.
  if (!check["upgrade_info"].isNull()) LOG_INF("WRSKILL", "API %s: gateway suggests a skill upgrade", apiName);
  return true;
}

bool Client::postJson(const char* apiName, const String& extraJson, JsonDocument& doc) {
  String response;
  return post(apiName, extraJson, response) && deserializeJson(doc, response) == DeserializationError::Ok;
}

bool Client::loadCachedStats(Stats& outStats) {
  std::lock_guard<std::mutex> guard(statsMutex_);
  if (statsLoaded_) {
    outStats = cachedStats_;
    return outStats.valid;
  }
  statsLoaded_ = true;
  String jsonStr;
  if (!readCacheFile(kStatsCachePath, jsonStr)) return false;
  JsonDocument doc(psramJson());
  if (deserializeJson(doc, jsonStr) != DeserializationError::Ok) return false;
  outStats.totalReadTime = doc["totalReadTime"] | 0;
  outStats.readDays = doc["readDays"] | 0;
  outStats.monthReadTime = doc["monthReadTime"] | 0;
  outStats.monthReadDays = doc["monthReadDays"] | 0;
  outStats.userRank = doc["userRank"] | 0;
  outStats.notesCount = doc["notesCount"] | 0;
  outStats.nickname = doc["nickname"] | "";
  outStats.preferCategory = doc["preferCategory"] | "";
  outStats.avatarUrl = doc["avatarUrl"] | "";
  outStats.rankText = doc["rankText"] | "";
  outStats.preferTime = doc["preferTime"] | "";
  outStats.preferAuthor = doc["preferAuthor"] | "";
  outStats.readCount = doc["readCount"] | "";
  outStats.finishedCount = doc["finishedCount"] | "";
  outStats.notesText = doc["notesText"] | "";
  outStats.monthAverage = doc["monthAverage"] | 0;
  outStats.monthValid = doc["monthValid"] | false;
  outStats.weekValid = doc["weekValid"] | false;
  for (size_t i = 0; i < outStats.longest.size(); ++i) {
    outStats.longest[i].title = doc["longest"][i]["title"] | "";
    outStats.longest[i].seconds = doc["longest"][i]["seconds"] | 0;
  }
  outStats.valid = true;
  cachedStats_ = outStats;
  return true;
}

void Client::invalidateStats() {
  std::lock_guard<std::mutex> guard(statsMutex_);
  cachedStats_ = {};
  statsLoaded_ = false;
}

void Client::saveCachedStats(const Stats& stats) {
  if (!stats.valid) return;
  std::lock_guard<std::mutex> guard(statsMutex_);
  cachedStats_ = stats;
  statsLoaded_ = true;
  bobo::storage::mkdir(sdpaths::kDataDir);
  bobo::storage::mkdir(sdpaths::kWeReadDir);
  bobo::storage::File f;
  if (!bobo::storage::openFileForWrite("WR", kStatsCachePath, f)) return;
  JsonDocument doc(psramJson());
  doc["totalReadTime"] = stats.totalReadTime;
  doc["readDays"] = stats.readDays;
  doc["monthReadTime"] = stats.monthReadTime;
  doc["monthReadDays"] = stats.monthReadDays;
  doc["userRank"] = stats.userRank;
  doc["notesCount"] = stats.notesCount;
  doc["nickname"] = stats.nickname;
  doc["preferCategory"] = stats.preferCategory;
  doc["avatarUrl"] = stats.avatarUrl;
  doc["rankText"] = stats.rankText;
  doc["preferTime"] = stats.preferTime;
  doc["preferAuthor"] = stats.preferAuthor;
  doc["readCount"] = stats.readCount;
  doc["finishedCount"] = stats.finishedCount;
  doc["notesText"] = stats.notesText;
  doc["monthAverage"] = stats.monthAverage;
  doc["monthValid"] = stats.monthValid;
  doc["weekValid"] = stats.weekValid;
  for (const auto& book : stats.longest) {
    auto entry = doc["longest"].add<JsonObject>();
    entry["title"] = book.title;
    entry["seconds"] = book.seconds;
  }
  writeJson(f, doc);
}

bool Client::loadCachedRecommendations(std::vector<RecommendBook>& outBooks) {
  String jsonStr;
  if (!readCacheFile(kRecCachePath, jsonStr)) return false;
  JsonDocument doc(psramJson());
  if (deserializeJson(doc, jsonStr) != DeserializationError::Ok) return false;
  outBooks.clear();
  outBooks.reserve(std::min(size_t(24), doc.size()));
  for (JsonObject b : doc.as<JsonArray>()) {
    if (outBooks.size() >= 24) break;
    RecommendBook item;
    item.bookId = b["id"] | "";
    item.title = b["t"] | "";
    item.author = b["a"] | "";
    item.coverUrl = b["c"] | "";
    item.intro = b["i"] | "";
    item.category = b["cat"] | "";
    item.reason = b["r"] | "";
    item.rating = b["rat"] | 0;
    item.ratingTitle = b["rt"] | "";
    item.readingCount = b["rc"] | 0;
    item.searchIdx = b["idx"] | 0;
    outBooks.push_back(std::move(item));
  }
  return !outBooks.empty();
}

void Client::saveCachedRecommendations(const std::vector<RecommendBook>& books) {
  bobo::storage::mkdir(sdpaths::kDataDir);
  bobo::storage::mkdir(sdpaths::kWeReadDir);
  bobo::storage::File f;
  if (!bobo::storage::openFileForWrite("WR", kRecCachePath, f)) return;
  JsonDocument doc(psramJson());
  JsonArray arr = doc.to<JsonArray>();
  for (const auto& b : books) {
    JsonObject obj = arr.add<JsonObject>();
    obj["id"] = b.bookId;
    obj["t"] = b.title;
    obj["a"] = b.author;
    obj["c"] = b.coverUrl;
    obj["i"] = b.intro;
    obj["cat"] = b.category;
    obj["r"] = b.reason;
    obj["rat"] = b.rating;
    obj["rt"] = b.ratingTitle;
    obj["rc"] = b.readingCount;
    obj["idx"] = b.searchIdx;
  }
  writeJson(f, doc);
}

bool Client::loadCachedBookExtra(const char* bookId, std::string& outIntro, int& outRating,
                                 std::vector<ReviewItem>& outReviews) {
  if (!bookId || bookId[0] == '\0') return false;
  String jsonStr;
  if (!readCacheFile(WeReadStore::bookDirectory(bookId) + "/meta.json", jsonStr)) return false;
  JsonDocument doc(psramJson());
  if (deserializeJson(doc, jsonStr) != DeserializationError::Ok) return false;
  outIntro = doc["intro"] | "";
  outRating = doc["rating"] | 0;

  outReviews.clear();
  outReviews.reserve(5);
  for (JsonObject r : doc["reviews"].as<JsonArray>()) {
    if (outReviews.size() >= 5) break;
    ReviewItem item;
    item.authorName = r["author"] | tr(STR_WRX_REVIEWER);
    item.star = r["star"] | 0;
    item.content = r["content"] | "";
    outReviews.push_back(std::move(item));
  }
  return true;
}

void Client::saveCachedBookExtra(const char* bookId, const std::string& intro, int rating,
                                 const std::vector<ReviewItem>& reviews) {
  if (!bookId || bookId[0] == '\0') return;
  const std::string bookDir = WeReadStore::bookDirectory(bookId);
  bobo::storage::ensureDirectoryExists(bookDir.c_str());
  const std::string path = bookDir + "/meta.json";
  bobo::storage::File f;
  if (!bobo::storage::openFileForWrite("WR", path, f)) return;
  JsonDocument doc(psramJson());
  doc["intro"] = intro;
  doc["rating"] = rating;
  JsonArray revArr = doc["reviews"].to<JsonArray>();
  for (const auto& r : reviews) {
    JsonObject obj = revArr.add<JsonObject>();
    obj["author"] = r.authorName;
    obj["star"] = r.star;
    obj["content"] = r.content;
  }
  writeJson(f, doc);
}

bool Client::fetchChapterUnderlines(const char* id, uint32_t chapter, WeReadCommunity::HighlightPage& out,
                                    bool& unchanged) {
  unchanged = false;
  if (!id) return false;
  if (!WeReadCommunity::sharedCommunity(id)) {
    out = {};
    out.chapterRanges = true;
    return true;
  }
  if (!WeReadCommunity::validBookId(id) || !chapter || !isAvailable()) return false;
  // GET underlines: a header line, then one [start,end,readers] per line, most
  // read first, already cut to the 256 the reader keeps (about 5 KB).
  char path[160];
  snprintf(path, sizeof(path), "/underlines?bookId=%s&chapterUid=%u&limit=%u", id, static_cast<unsigned>(chapter),
           static_cast<unsigned>(WeReadCommunity::MAX_CHAPTER_HIGHLIGHTS));
  WeReadCommunity::HighlightPage page;
  page.chapterRanges = true;
  page.etag = out.etag;
  long expected = -1;
  Lines lines(256);
  if (!lines.ok()) return false;
  std::string error;
  const int status = bobocloud::wereadStream(
      "GET", path, "", &page.etag,
      [&](const uint8_t* data, size_t len) {
        return lines.feed(data, len, [&](const char* line, size_t n) {
          if (expected < 0) {
            JsonDocument header;
            if (deserializeJson(header, line, n) != DeserializationError::Ok) return false;
            page.total = header["total"] | 0U;
            expected = header["count"] | 0L;
            page.items.reserve(std::min<size_t>(expected, WeReadCommunity::MAX_CHAPTER_HIGHLIGHTS));
            return true;
          }
          char text[48];
          unsigned long start = 0, end = 0, readers = 0;
          if (n >= sizeof(text)) return false;
          memcpy(text, line, n);
          text[n] = '\0';
          if (sscanf(text, "[%lu,%lu,%lu]", &start, &end, &readers) != 3 || end <= start) return false;
          if (page.items.size() >= WeReadCommunity::MAX_CHAPTER_HIGHLIGHTS) return true;
          WeReadCommunity::Highlight h;
          h.chapterUid = chapter;
          h.start = start;
          h.end = end;
          h.readers = readers;
          snprintf(text, sizeof(text), "%lu-%lu", start, end);
          h.range = text;
          page.items.push_back(std::move(h));
          return true;
        });
      },
      error);
  if (!noteReply("underlines", status, error)) return false;
  if (status == 304) {
    unchanged = true;
    return true;
  }
  if (!lines.ended() || expected < 0 || page.items.size() != static_cast<size_t>(expected)) {
    LOG_ERR("WRSKILL", "underlines chapter=%u: reply cut short (%u of %ld)", chapter,
            static_cast<unsigned>(page.items.size()), expected);
    return false;
  }
  out = std::move(page);
  LOG_DBG("COMM", "chapter=%u underline ranges=%u total=%u", chapter, static_cast<unsigned>(out.items.size()),
          out.total);
  return true;
}

namespace {
// GET readdata (about 1 KB) into a bounded buffer; one parse.
bool readSummary(const char* path, Stats& out) {
  std::string body, error;
  const int status = bobocloud::wereadStream(
      "GET", path, "", nullptr,
      [&body](const uint8_t* data, size_t len) {
        if (body.size() + len > 8 * 1024) return false;
        body.append(reinterpret_cast<const char*>(data), len);
        return true;
      },
      error);
  if (!noteReply("readdata", status, error)) return false;
  JsonDocument doc(psramJson());
  if (deserializeJson(doc, body) != DeserializationError::Ok || !parseReadSummary(doc.as<JsonVariantConst>(), out)) {
    LOG_ERR("WRSKILL", "readdata: unexpected reply (%u bytes)", static_cast<unsigned>(body.size()));
    return false;
  }
  return true;
}
}  // namespace

bool Client::fetchReadData(Stats& outStats) {
  outStats = {};
  return isAvailable() && readSummary("/readdata", outStats);
}

bool Client::validateApiKey() {
  auto stats = makeUniqueNoThrow<Stats>();
  return stats && isAvailable() && readSummary("/readdata?modes=overall", *stats);
}

bool Client::fetchBooks(const std::vector<std::string>& ids, const bool info, const bool reviews,
                        const std::function<void(BookExtra&)>& each) {
  if (ids.empty() || !isAvailable()) return false;
  std::string body;
  {
    JsonDocument request;
    auto list = request["bookIds"].to<JsonArray>();
    for (const auto& id : ids) list.add(id);
    request["info"] = info;
    request["reviews"] = reviews;
    serializeJson(request, body);
  }
  // One line per book (intro ≤ 2000 characters, five reviews ≤ 1000 each).
  Lines lines(32 * 1024);
  if (!lines.ok()) return false;
  size_t received = 0;
  std::string error;
  const int status = bobocloud::wereadStream(
      "POST", "/books", body, nullptr,
      [&](const uint8_t* data, size_t len) {
        return lines.feed(data, len, [&](const char* line, size_t n) {
          JsonDocument doc(psramJson());
          if (deserializeJson(doc, line, n) != DeserializationError::Ok) return false;
          ++received;
          if (!doc["error"].isNull()) {
            LOG_INF("WRSKILL", "book %s: %s", doc["bookId"] | "", doc["error"] | "");
            return true;  // this book failed; the others go on
          }
          BookExtra book;
          book.bookId = doc["bookId"] | "";
          book.info = !doc["title"].isNull();
          book.title = doc["title"] | "";
          book.author = doc["author"] | "";
          book.cover = doc["cover"] | "";
          book.intro = doc["intro"] | "";
          book.rating = doc["rating"] | 0;
          book.hasReviews = doc["reviews"].is<JsonArrayConst>();
          for (JsonObjectConst r : doc["reviews"].as<JsonArrayConst>()) {
            ReviewItem item;
            item.authorName = r["author"] | tr(STR_WRX_REVIEWER);
            item.star = r["star"] | 0;
            item.content = r["content"] | "";
            book.reviews.push_back(std::move(item));
          }
          if (!book.bookId.empty()) each(book);
          return true;
        });
      },
      error);
  if (!noteReply("books", status, error)) return false;
  if (!lines.ended() || received != ids.size()) {
    LOG_ERR("WRSKILL", "books: reply cut short (%u of %u)", static_cast<unsigned>(received),
            static_cast<unsigned>(ids.size()));
    return false;
  }
  return true;
}

bool Client::fetchPopularHighlights(const char* id, uint32_t chapter, WeReadCommunity::HighlightPage& out) {
  if (!id) return false;
  if (!WeReadCommunity::sharedCommunity(id)) {
    out = {};
    return true;
  }
  if (!WeReadCommunity::validBookId(id)) return false;
  String params = bookIdParam(id);
  params += ",\"chapterUid\":";
  params += chapter;
  String response;
  if (!post("/book/bestbookmarks", params, response)) return false;
  JsonDocument doc(psramJson());
  const bool ok = deserializeJson(doc, response) == DeserializationError::Ok &&
                  WeReadCommunity::parseHighlights(doc.as<JsonVariantConst>(), out);
  LOG_DBG("COMM", "book=%s chapter=%u highlights=%u total=%u ok=%d", id, chapter,
          static_cast<unsigned>(out.items.size()), out.total, ok);
  return ok;
}

bool Client::fetchMyHighlights(const char* id, WeReadCommunity::HighlightPage& out) {
  out = {};
  if (!id || !WeReadCommunity::validBookId(id)) return false;
  String response;
  if (!post("/book/bookmarklist", bookIdParam(id), response)) return false;
  JsonDocument doc(psramJson());
  if (deserializeJson(doc, response) != DeserializationError::Ok) return false;
  const JsonVariantConst root = doc.as<JsonVariantConst>();
  if ((root["errcode"] | (root["errCode"] | 0)) != 0) return false;
  // Chapter titles and reading order come alongside the marks.
  struct Chapter {
    uint32_t uid, index;
    std::string title;
  };
  std::vector<Chapter> chapters;
  for (JsonObjectConst c : root["chapters"].as<JsonArrayConst>())
    chapters.push_back(
        {c["chapterUid"] | 0U, c["chapterIdx"] | 0U, WeReadCommunity::boundedText(c["title"] | "", 120)});
  const auto chapterOf = [&chapters](uint32_t uid) -> const Chapter* {
    for (const auto& c : chapters)
      if (c.uid == uid) return &c;
    return nullptr;
  };
  for (JsonObjectConst mark : root["updated"].as<JsonArrayConst>()) {
    if (out.items.size() >= WeReadCommunity::MAX_CHAPTER_HIGHLIGHTS) break;
    WeReadCommunity::Highlight h;
    h.chapterUid = mark["chapterUid"] | 0U;
    h.range = static_cast<const char*>(mark["range"] | "");
    h.text = WeReadCommunity::boundedText(mark["markText"] | "", 600);
    if (h.text.empty() || !WeReadCommunity::parseRange(h.range, h.start, h.end)) continue;
    if (const Chapter* c = chapterOf(h.chapterUid)) h.chapter = c->title;
    out.items.push_back(std::move(h));
  }
  std::sort(out.items.begin(), out.items.end(), [&chapterOf](const auto& a, const auto& b) {
    const Chapter* ca = chapterOf(a.chapterUid);
    const Chapter* cb = chapterOf(b.chapterUid);
    const uint32_t ia = ca ? ca->index : a.chapterUid, ib = cb ? cb->index : b.chapterUid;
    return ia != ib ? ia < ib : a.start < b.start;
  });
  out.total = static_cast<uint32_t>(out.items.size());
  LOG_DBG("COMM", "book=%s my highlights=%u", id, out.total);
  return true;
}

bool Client::fetchHighlightThoughts(const char* id, const WeReadCommunity::Highlight& highlight, uint32_t cursor,
                                    uint64_t syncKey, WeReadCommunity::ThoughtPage& out) {
  uint32_t start, end;
  if (!WeReadCommunity::validBookId(id) || !WeReadCommunity::parseRange(highlight.range, start, end)) return false;
  JsonDocument params(psramJson());
  params["bookId"] = id;
  params["chapterUid"] = highlight.chapterUid;
  auto range = params["reviews"].add<JsonObject>();
  range["range"] = highlight.range;
  range["maxIdx"] = cursor;
  range["count"] = WeReadCommunity::MAX_THOUGHTS;
  range["synckey"] = syncKey;
  String body;
  serializeJson(params, body);
  String response;
  if (!post("/book/readreviews", body.substring(1, body.length() - 1), response)) return false;
  JsonDocument doc(psramJson());
  const bool ok = deserializeJson(doc, response) == DeserializationError::Ok &&
                  WeReadCommunity::parseThoughts(doc.as<JsonVariantConst>(), highlight.range, cursor, out);
  LOG_DBG("COMM", "thoughts chapter=%u count=%u total=%u next=%u ok=%d", highlight.chapterUid,
          static_cast<unsigned>(out.items.size()), out.total, out.next, ok);
  return ok;
}

bool Client::inspectCapabilities() {
  String response;
  if (!post("/_list", "", response)) return false;
  LOG_INF("WRSKILL", "CAPABILITIES_START");
  for (size_t at = 0; at < response.length(); at += 192)
    LOG_INF("WRSKILL", "%.*s", static_cast<int>(std::min(size_t(192), response.length() - at)), response.c_str() + at);
  LOG_INF("WRSKILL", "CAPABILITIES_END");
  return true;
}

bool Client::fetchProfile(Stats& outStats) {
  if (WeReadNativeRead::cachedProfile(outStats.nickname, outStats.avatarUrl)) return true;
  // Preserve the local profile from an earlier successful sign-in during migration.
  auto cached = makeUniqueNoThrow<Stats>();
  if (!cached || !loadCachedStats(*cached)) return false;
  outStats.nickname = cached->nickname;
  outStats.avatarUrl = cached->avatarUrl;
  return !outStats.nickname.empty();
}

bool Client::fetchRecommendations(std::vector<RecommendBook>& outBooks, int count, int maxIdx) {
  String param = "\"maxIdx\":";
  param += maxIdx;
  param += ",\"count\":";
  param += count;
  JsonDocument doc(psramJson());
  if (!postJson("/book/recommend", param, doc)) return false;

  outBooks.clear();
  outBooks.reserve(std::min(size_t(24), doc["books"].size()));
  for (JsonObject b : doc["books"].as<JsonArray>()) {
    if (outBooks.size() >= 24) break;
    RecommendBook item;
    item.bookId = b["bookId"] | "";
    item.title = b["title"] | "";
    item.author = b["author"] | "";
    item.coverUrl = b["cover"] | "";
    item.intro = b["intro"] | "";
    item.category = b["category"] | "";
    item.reason = b["reason"] | "";
    item.rating = b["newRating"] | 0;
    item.ratingTitle = b["newRatingDetail"]["title"] | "";
    item.readingCount = b["readingCount"] | 0;
    item.searchIdx = b["searchIdx"] | 0;
    outBooks.push_back(std::move(item));
  }
  return !outBooks.empty();
}

bool Client::search(const char* keyword, std::vector<SearchResultItem>& outResults, int scope, int count) {
  String param = "\"keyword\":\"";
  param += escapeJson(keyword);
  param += "\",\"scope\":";
  param += scope;
  param += ",\"count\":";
  param += count;

  JsonDocument doc(psramJson());
  if (!postJson("/store/search", param, doc)) return false;

  outResults.clear();
  outResults.reserve(24);
  for (JsonObject group : doc["results"].as<JsonArray>()) {
    for (JsonObject b : group["books"].as<JsonArray>()) {
      if (outResults.size() >= 24) break;
      JsonObject info = b["bookInfo"];
      if (info.isNull()) continue;
      SearchResultItem item;
      item.bookId = info["bookId"] | "";
      item.title = info["title"] | "";
      item.author = info["author"] | "";
      item.coverUrl = info["cover"] | "";
      item.category = info["category"] | "";
      item.intro = info["intro"] | "";
      item.rating = b["newRating"] | 0;
      outResults.push_back(std::move(item));
    }
  }
  return !outResults.empty();
}

}  // namespace WeReadSkill
