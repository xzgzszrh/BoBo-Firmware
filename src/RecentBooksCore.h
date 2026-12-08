#pragma once

#include <ArduinoJson.h>

#include <string>
#include <vector>

// One 最近阅读 entry. The list logic below is portable (host tests compile it
// with ArduinoJson only); RecentBooksStore keeps the list and writes it.
struct RecentBook {
  std::string path;
  std::string title;
  std::string author;
  std::string coverBmpPath;
  // API 8: the app behind the
  // entry - the reading engine that last opened this local book, or the app
  // that put it on the home page (then path is the identity "app:<id>/<key>",
  // not a file, and coverBmpPath a BMP in the app's folder).
  std::string app;
  std::string ref;    // the app's own position, handed back when it opens the book again
  int progress = -1;  // percent, -1 unknown (the system reader keeps its own)

  bool operator==(const RecentBook& other) const { return path == other.path; }
};

namespace recentbooks {

inline constexpr int kMaxBooks = 10;
inline constexpr int kMaxPerApp = 3;  // home entries one app may hold
inline constexpr size_t kMaxRefBytes = 255;

// "app:<id>/<key>": the identity of an app's home entry.
std::string appEntryPath(const std::string& appId, const std::string& key);
bool isAppEntry(const RecentBook& book);
std::string appEntryKey(const RecentBook& book);

// recent.json {"books": [{path, title, author, coverBmpPath, app?, ref?, progress?}]}: the API 8
// fields are written only when set, so older firmware reads the file unchanged; a file from it
// reads with them empty. A missing or malformed "books" is an empty list.
void toJson(const std::vector<RecentBook>& books, JsonDocument& doc);
void fromJson(JsonVariantConst doc, std::vector<RecentBook>& books);

// The entry for path at the front (moved, not copied, when it is listed; else a new empty one),
// the list cut to kMaxBooks.
RecentBook& touch(std::vector<RecentBook>& books, const std::string& path);

// The system reader showed the book: it opens with the system next time.
void openedBySystem(std::vector<RecentBook>& books, const std::string& path, const std::string& title,
                    const std::string& author, const std::string& cover);
// A reading engine opened the local book: it remembers the engine (and keeps the engine's own ref).
void openedByEngine(std::vector<RecentBook>& books, const std::string& path, const std::string& title,
                    const std::string& author, const std::string& cover, const std::string& app);
// The engine's position in a local book it opened. False when the entry is not that engine's.
bool setEnginePosition(std::vector<RecentBook>& books, const std::string& path, const std::string& app,
                       const std::string& ref, int progress);

// An app's home entry (entry.path is ignored; key gives the identity): to the front; a 4th entry
// of the same app drops that app's oldest.
void putApp(std::vector<RecentBook>& books, const std::string& appId, const std::string& key, RecentBook entry);
bool removeApp(std::vector<RecentBook>& books, const std::string& appId, const std::string& key);
bool clearApp(std::vector<RecentBook>& books, const std::string& appId);
// The app was uninstalled: its home entries go, the books it opened open with the system again.
bool forgetApp(std::vector<RecentBook>& books, const std::string& appId);

// Drops local books whose file is gone and home entries of apps that are not installed.
bool prune(std::vector<RecentBook>& books, bool (*fileMissing)(const std::string& path),
           bool (*appInstalled)(const std::string& appId));

}  // namespace recentbooks
