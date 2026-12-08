#pragma once
#include <ArduinoJson.h>
#include <PersistableStore.h>
#include <SdPaths.h>

#include <atomic>
#include <string>
#include <vector>

#include "RecentBooksCore.h"

class RecentBooksStore : public PersistableStore<RecentBooksStore> {
 public:
  static constexpr int MAX_RECENT_BOOKS = recentbooks::kMaxBooks;

 private:
  std::vector<RecentBook> recentBooks;
  std::atomic<uint32_t> revision_{0};
  bool saveChanges() {
    ++revision_;
    return saveToFile();
  }

  RecentBooksStore() = default;
  ~RecentBooksStore() = default;

  friend class PersistableStore<RecentBooksStore>;

 public:
  uint32_t revision() const { return revision_.load(); }
  static const char* getFilePath() { return sdpaths::kRecentBooksFile; }
  void toJson(JsonDocument& doc) const;
  bool fromJson(JsonVariantConst doc);

  // The system reader showed the book: to the front (it opens with the system next time).
  void addBook(const std::string& path, const std::string& title, const std::string& author,
               const std::string& coverBmpPath);

  void updateBook(const std::string& path, const std::string& title, const std::string& author,
                  const std::string& coverBmpPath);

  // API 8: a reading engine opened a local book, its
  // position in it, and the home entries of apps with "home.books". Main task only; each persists.
  void addEngineBook(const std::string& path, const std::string& title, const std::string& author,
                     const std::string& coverBmpPath, const std::string& appId);
  bool setEnginePosition(const std::string& path, const std::string& appId, const std::string& ref, int progress);
  void putAppBook(const std::string& appId, const std::string& key, RecentBook entry);
  bool removeAppBook(const std::string& appId, const std::string& key);
  bool clearAppBooks(const std::string& appId);
  // Uninstall: remove app-owned entries and clear the remembered handler for local books.
  bool forgetApp(const std::string& appId);
  const RecentBook* find(const std::string& path) const;

  // Remove the entry whose path matches (used when a book is removed from recents or finished/read).
  // Returns true if an entry was found and removed (no-op + false otherwise).
  // Persistence is best-effort: a failed save is logged, not reflected in the return.
  bool removeByPath(const std::string& path);

  // Repoint an entry's path (and coverBmpPath, if it lived under the old cache dir) after the
  // backing file and cache dir were moved on disk. No-op if no entry matches oldPath.
  // Persists on success. Keeps the entry's list position (does not reorder).
  void updatePath(const std::string& oldPath, const std::string& newPath, const std::string& oldCachePath,
                  const std::string& newCachePath);

  // True if the book's backing file is no longer present on the SD card, or, for an app's home
  // entry (recentbooks::isAppEntry), the app is not installed.
  static bool isMissing(const RecentBook& book);

  // Remove entries whose backing file is no longer on the SD card, and home entries of apps
  // that are no longer installed. Returns true if any entry was removed. Does not persist.
  bool pruneMissing();

  // Get the list of recent books (most recent first)
  const std::vector<RecentBook>& getBooks() const { return recentBooks; }

  // Get the count of recent books
  int getCount() const { return static_cast<int>(recentBooks.size()); }
};

// Helper macro to access recent books store
#define RECENT_BOOKS RecentBooksStore::getInstance()
