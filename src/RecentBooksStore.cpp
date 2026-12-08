#include "RecentBooksStore.h"
#include "reading/WeReadBookPath.h"

#include <bobo/log.h>
#include <bobo/storage.h>

#include <algorithm>
#include <cstddef>
#include <string>

#include "apps/AppRegistry.h"
#include "apps/ReaderEngines.h"

namespace {
bool fileMissing(const std::string& path) {
  // A deactivated app is not a missing book. Preserve its history for reinstall.
  if (!reading::bookPathAvailable(path)) return false;
  if (path.empty()) return true;
  bobo::storage::File f = bobo::storage::open(path.c_str());
  if (!f) return true;
  // Keep the native stale/stub rule. Engine files have no such header or
  // minimum size; a same-suffix image folder is a system book, not a stub.
  const bool extra = apps::engines::engineOnly(apps::engines::formatOf(path));
  const bool stub = extra ? !f.isDirectory() && f.fileSize() == 0 : f.fileSize() <= 16;
  f.close();
  return stub;
}

bool appInstalled(const std::string& appId) {
  return apps::validId(appId.c_str()) && bobo::storage::exists(apps::appFile(appId, "app.json").c_str());
}
}  // namespace

void RecentBooksStore::toJson(JsonDocument& doc) const { recentbooks::toJson(recentBooks, doc); }

bool RecentBooksStore::fromJson(JsonVariantConst doc) {
  // Tolerate a missing/invalid 'books' key (treat as empty list); only a
  // JSON parse error is fatal. A null JsonArray iterates zero times.
  recentbooks::fromJson(doc, recentBooks);
  ++revision_;
  LOG_DBG("RBS", "Recent books loaded from file (%d entries)", getCount());
  return true;
}

void RecentBooksStore::addBook(const std::string& path, const std::string& title, const std::string& author,
                               const std::string& coverBmpPath) {
  // Drop stale entries first so a new add can't evict a valid book in their stead.
  pruneMissing();
  recentbooks::openedBySystem(recentBooks, path, title, author, coverBmpPath);
  saveChanges();
}

void RecentBooksStore::updateBook(const std::string& path, const std::string& title, const std::string& author,
                                  const std::string& coverBmpPath) {
  auto it =
      std::find_if(recentBooks.begin(), recentBooks.end(), [&](const RecentBook& book) { return book.path == path; });
  if (it != recentBooks.end()) {
    RecentBook& book = *it;
    book.title = title;
    book.author = author;
    book.coverBmpPath = coverBmpPath;
    saveChanges();
  }
}

void RecentBooksStore::addEngineBook(const std::string& path, const std::string& title, const std::string& author,
                                     const std::string& coverBmpPath, const std::string& appId) {
  pruneMissing();
  recentbooks::openedByEngine(recentBooks, path, title, author, coverBmpPath, appId);
  saveChanges();
}

bool RecentBooksStore::setEnginePosition(const std::string& path, const std::string& appId, const std::string& ref,
                                         const int progress) {
  if (!recentbooks::setEnginePosition(recentBooks, path, appId, ref, progress)) return false;
  saveChanges();
  return true;
}

void RecentBooksStore::putAppBook(const std::string& appId, const std::string& key, RecentBook entry) {
  pruneMissing();
  recentbooks::putApp(recentBooks, appId, key, std::move(entry));
  saveChanges();
}

bool RecentBooksStore::removeAppBook(const std::string& appId, const std::string& key) {
  if (!recentbooks::removeApp(recentBooks, appId, key)) return false;
  saveChanges();
  return true;
}

bool RecentBooksStore::clearAppBooks(const std::string& appId) {
  if (!recentbooks::clearApp(recentBooks, appId)) return false;
  saveChanges();
  return true;
}

bool RecentBooksStore::forgetApp(const std::string& appId) {
  if (!recentbooks::forgetApp(recentBooks, appId)) return false;
  saveChanges();
  return true;
}

const RecentBook* RecentBooksStore::find(const std::string& path) const {
  for (const auto& b : recentBooks)
    if (b.path == path) return &b;
  return nullptr;
}

bool RecentBooksStore::removeByPath(const std::string& path) {
  auto it =
      std::find_if(recentBooks.begin(), recentBooks.end(), [&](const RecentBook& book) { return book.path == path; });
  if (it == recentBooks.end()) {
    return false;
  }
  recentBooks.erase(it);
  if (!saveChanges()) {
    LOG_ERR("RBS", "Failed to persist removal of recent book: %s", path.c_str());
  }
  return true;
}

void RecentBooksStore::updatePath(const std::string& oldPath, const std::string& newPath,
                                  const std::string& oldCachePath, const std::string& newCachePath) {
  auto it = std::find_if(recentBooks.begin(), recentBooks.end(),
                         [&](const RecentBook& book) { return book.path == oldPath; });
  if (it == recentBooks.end()) {
    return;
  }
  it->path = newPath;
  if (!oldCachePath.empty() && !it->coverBmpPath.empty() && it->coverBmpPath.rfind(oldCachePath, 0) == 0) {
    it->coverBmpPath = newCachePath + it->coverBmpPath.substr(oldCachePath.size());
  }
  saveChanges();
}

bool RecentBooksStore::isMissing(const RecentBook& book) {
  return recentbooks::isAppEntry(book) ? !appInstalled(book.app) : fileMissing(book.path);
}

bool RecentBooksStore::pruneMissing() {
  if (!recentbooks::prune(recentBooks, &fileMissing, &appInstalled)) return false;
  ++revision_;
  return true;
}
