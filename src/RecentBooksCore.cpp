#include "RecentBooksCore.h"

#include <algorithm>

namespace recentbooks {
namespace {
constexpr const char* kPrefix = "app:";
constexpr size_t kPrefixLen = 4;

int appCount(const std::vector<RecentBook>& books, const std::string& appId) {
  int n = 0;
  for (const auto& b : books)
    if (isAppEntry(b) && b.app == appId) ++n;
  return n;
}
}  // namespace

std::string appEntryPath(const std::string& appId, const std::string& key) { return kPrefix + appId + "/" + key; }

bool isAppEntry(const RecentBook& book) { return book.path.compare(0, kPrefixLen, kPrefix) == 0; }

std::string appEntryKey(const RecentBook& book) {
  if (!isAppEntry(book)) return "";
  const size_t slash = book.path.find('/', kPrefixLen);
  return slash == std::string::npos ? std::string() : book.path.substr(slash + 1);
}

void toJson(const std::vector<RecentBook>& books, JsonDocument& doc) {
  JsonArray arr = doc["books"].to<JsonArray>();
  for (const auto& book : books) {
    JsonObject obj = arr.add<JsonObject>();
    obj["path"] = book.path;
    obj["title"] = book.title;
    obj["author"] = book.author;
    obj["coverBmpPath"] = book.coverBmpPath;
    if (!book.app.empty()) obj["app"] = book.app;
    if (!book.ref.empty()) obj["ref"] = book.ref;
    if (book.progress >= 0) obj["progress"] = book.progress;
  }
}

void fromJson(JsonVariantConst doc, std::vector<RecentBook>& books) {
  books.clear();
  JsonArrayConst arr = doc["books"].as<JsonArrayConst>();
  books.reserve(std::min(arr.size(), static_cast<size_t>(kMaxBooks)));
  for (JsonObjectConst obj : arr) {
    if (static_cast<int>(books.size()) >= kMaxBooks) break;
    RecentBook book;
    book.path = obj["path"] | "";
    book.title = obj["title"] | "";
    book.author = obj["author"] | "";
    book.coverBmpPath = obj["coverBmpPath"] | "";
    book.app = obj["app"] | "";
    book.ref = obj["ref"] | "";
    const int progress = obj["progress"] | -1;
    book.progress = progress >= 0 && progress <= 100 ? progress : -1;
    // An app entry without its app is unusable (a file edited by hand).
    if (isAppEntry(book) && book.app.empty()) continue;
    books.push_back(std::move(book));
  }
}

RecentBook& touch(std::vector<RecentBook>& books, const std::string& path) {
  auto it = std::find_if(books.begin(), books.end(), [&](const RecentBook& b) { return b.path == path; });
  if (it != books.end()) {
    // Rotate instead of copying: the reader calls this after its first render, and fresh string
    // buffers would land among its allocations and split the largest free block once it exits.
    std::rotate(books.begin(), it, it + 1);
  } else {
    RecentBook book;
    book.path = path;
    books.insert(books.begin(), std::move(book));
    if (static_cast<int>(books.size()) > kMaxBooks) books.resize(kMaxBooks);
  }
  return books.front();
}

void openedBySystem(std::vector<RecentBook>& books, const std::string& path, const std::string& title,
                    const std::string& author, const std::string& cover) {
  RecentBook& book = touch(books, path);
  if (book.title != title) book.title = title;
  if (book.author != author) book.author = author;
  if (book.coverBmpPath != cover) book.coverBmpPath = cover;
  if (!book.app.empty()) {
    book.app.clear();
    book.ref.clear();
    book.progress = -1;
  }
}

void openedByEngine(std::vector<RecentBook>& books, const std::string& path, const std::string& title,
                    const std::string& author, const std::string& cover, const std::string& app) {
  RecentBook& book = touch(books, path);
  if (!title.empty()) book.title = title;
  if (!author.empty()) book.author = author;
  if (!cover.empty()) book.coverBmpPath = cover;
  if (book.app != app) {
    // Another engine's (or the system's) position means nothing to this one.
    book.app = app;
    book.ref.clear();
    book.progress = -1;
  }
}

bool setEnginePosition(std::vector<RecentBook>& books, const std::string& path, const std::string& app,
                       const std::string& ref, const int progress) {
  for (auto& b : books) {
    if (b.path != path || b.app != app) continue;
    b.ref = ref.size() > kMaxRefBytes ? ref.substr(0, kMaxRefBytes) : ref;
    b.progress = progress >= 0 && progress <= 100 ? progress : -1;
    return true;
  }
  return false;
}

void putApp(std::vector<RecentBook>& books, const std::string& appId, const std::string& key, RecentBook entry) {
  const std::string path = appEntryPath(appId, key);
  const bool listed = std::any_of(books.begin(), books.end(), [&](const RecentBook& b) { return b.path == path; });
  if (!listed && appCount(books, appId) >= kMaxPerApp) {
    // The app's oldest entry makes room (the list is most recent first).
    for (auto it = books.end(); it != books.begin();) {
      --it;
      if (isAppEntry(*it) && it->app == appId) {
        books.erase(it);
        break;
      }
    }
  }
  RecentBook& book = touch(books, path);
  entry.path = path;
  entry.app = appId;
  if (entry.ref.size() > kMaxRefBytes) entry.ref.resize(kMaxRefBytes);
  if (entry.progress < 0 || entry.progress > 100) entry.progress = -1;
  book = std::move(entry);
}

bool removeApp(std::vector<RecentBook>& books, const std::string& appId, const std::string& key) {
  const std::string path = appEntryPath(appId, key);
  const size_t before = books.size();
  books.erase(std::remove_if(books.begin(), books.end(), [&](const RecentBook& b) { return b.path == path; }),
              books.end());
  return books.size() != before;
}

bool clearApp(std::vector<RecentBook>& books, const std::string& appId) {
  const size_t before = books.size();
  books.erase(std::remove_if(books.begin(), books.end(),
                             [&](const RecentBook& b) { return isAppEntry(b) && b.app == appId; }),
              books.end());
  return books.size() != before;
}

bool forgetApp(std::vector<RecentBook>& books, const std::string& appId) {
  bool changed = clearApp(books, appId);
  for (auto& b : books) {
    if (b.app != appId) continue;
    b.app.clear();
    b.ref.clear();
    b.progress = -1;
    changed = true;
  }
  return changed;
}

bool prune(std::vector<RecentBook>& books, bool (*fileMissing)(const std::string& path),
           bool (*appInstalled)(const std::string& appId)) {
  const size_t before = books.size();
  books.erase(std::remove_if(books.begin(), books.end(),
                             [&](const RecentBook& b) {
                               return isAppEntry(b) ? !appInstalled(b.app) : fileMissing(b.path);
                             }),
              books.end());
  return books.size() != before;
}

}  // namespace recentbooks
