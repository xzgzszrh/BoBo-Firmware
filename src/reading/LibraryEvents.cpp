#include "LibraryEvents.h"
#include "reading/WeReadBookPath.h"
#include "apps/AppEngines.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <bobo/storage.h>
#include <Logging.h>
#include <Memory.h>
#include <SdPaths.h>

#include <algorithm>
#include <functional>
#include <mutex>
#include <utility>
#include <vector>

#include "BookStatusStore.h"
#include "ComicBooks.h"
#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "LibraryScanner.h"
#include "LocalShelfSource.h"
#include "RecentBooksStore.h"
#include "activities/ActivityManager.h"
#include "library/LibraryBuilder.h"
#include "library/LibraryIndexFile.h"
#include "library/LibraryText.h"
#include "util/BookmarkUtil.h"
#include "util/PsramString.h"
#include "util/TaskWatchdog.h"
#include <bobo/time.h>
namespace reading {
namespace {
constexpr uint16_t kRecordChunk = 32;

std::string baseName(const std::string& path) {
  const size_t slash = path.find_last_of('/');
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

void markChanged() {
  library::markLibraryIndexDirty();
  LibraryScanner::instance().noteChange();
}

bool isDirectory(const char* path) {
  bobo::storage::File file = bobo::storage::open(path);
  return file && file.isDirectory();
}

void renameIfPresent(const std::string& from, const std::string& to) {
  if (from == to || !bobo::storage::exists(from.c_str())) return;
  if (bobo::storage::exists(to.c_str())) {
    if (isDirectory(to.c_str()))
      bobo::storage::removeDir(to.c_str());
    else
      bobo::storage::remove(to.c_str());
  }
  if (!bobo::storage::rename(from.c_str(), to.c_str())) LOG_ERR("LIBEVT", "Cannot move %s -> %s", from.c_str(), to.c_str());
}

void removeIfPresent(const std::string& path, const bool directory) {
  if (!bobo::storage::exists(path.c_str())) return;
  if (directory)
    bobo::storage::removeDir(path.c_str());
  else
    bobo::storage::remove(path.c_str());
}

// What follows a book that moved from `from` to `to` (the file itself has moved).
void moveBookState(const std::string& from, const std::string& to) {
  const std::string oldCache = bookCachePath(from);
  const std::string newCache = bookCachePath(to);
  renameIfPresent(oldCache, newCache);
  renameIfPresent(BookmarkUtil::getBookmarkPath(from), BookmarkUtil::getBookmarkPath(to));
  renameIfPresent(LocalShelfSource::coverPathFor(from), LocalShelfSource::coverPathFor(to));
  auto& store = BookStatusStore::instance();
  store.rekey(BookStatusStore::hashOf(from), BookStatusStore::hashOf(to));
  RECENT_BOOKS.updatePath(from, to, oldCache, newCache);
  if (APP_STATE.openEpubPath == from) {
    APP_STATE.openEpubPath = to;
    APP_STATE.saveToFile();
  }
  LOG_INF("LIBEVT", "Book moved: %s -> %s", from.c_str(), to.c_str());
}

// Books of the index under folder `from` (now `to`), moved one by one.
void moveFolderState(const std::string& from, const std::string& to) {
  const std::string prefix = from + "/";
  std::vector<psram::String, psram::Allocator<psram::String>> books;
  {
    std::lock_guard<std::mutex> lock(library::libraryFileMutex());
    library::LibraryIndexFile index;
    if (!bobo::storage::exists(library::libraryIndexPath()) || !index.open(library::libraryIndexPath())) return;
    std::vector<std::string> folders;
    if (!index.readFolderPaths(folders)) return;
    std::vector<uint8_t> inside(folders.size(), 0);
    bool any = false;
    for (size_t i = 0; i < folders.size(); ++i) {
      inside[i] = folders[i] == from || folders[i].rfind(prefix, 0) == 0;
      any = any || inside[i];
    }
    if (!any) return;
    auto chunk = makeUniqueNoThrow<library::ClixRecord[]>(kRecordChunk);
    if (!chunk) return;
    const uint16_t total = index.bookCount();
    std::string name;
    for (uint16_t first = 0; first < total; first += kRecordChunk) {
      const uint16_t n = std::min<uint16_t>(kRecordChunk, total - first);
      if (!index.readRecords(first, n, chunk.get())) break;
      for (uint16_t i = 0; i < n; ++i) {
        if (chunk[i].folderId >= inside.size() || !inside[chunk[i].folderId] || !index.readName(chunk[i], name))
          continue;
        const std::string path = library::joinLibraryPath(folders[chunk[i].folderId], name);
        books.emplace_back(path.data(), path.size());
      }
    }
  }
  for (const auto& book : books) {
    const std::string oldPath(book.data(), book.size());
    moveBookState(oldPath, to + oldPath.substr(from.size()));
  }
}

// Every indexed book path, in record order.
void indexedPaths(std::vector<psram::String, psram::Allocator<psram::String>>& out) {
  out.clear();
  std::lock_guard<std::mutex> lock(library::libraryFileMutex());
  library::LibraryIndexFile index;
  if (!bobo::storage::exists(library::libraryIndexPath()) || !index.open(library::libraryIndexPath())) return;
  std::vector<std::string> folders;
  if (!index.readFolderPaths(folders)) return;
  auto chunk = makeUniqueNoThrow<library::ClixRecord[]>(kRecordChunk);
  if (!chunk) return;
  const uint16_t total = index.bookCount();
  out.reserve(total);
  std::string name;
  for (uint16_t first = 0; first < total; first += kRecordChunk) {
    const uint16_t n = std::min<uint16_t>(kRecordChunk, total - first);
    if (!index.readRecords(first, n, chunk.get())) break;
    for (uint16_t i = 0; i < n; ++i) {
      if (chunk[i].folderId >= folders.size() || !index.readName(chunk[i], name)) continue;
      const std::string path = library::joinLibraryPath(folders[chunk[i].folderId], name);
      if (bookPathAvailable(path)) out.emplace_back(path.data(), path.size());
    }
  }
}

bool indexed(const std::string& path, const uint32_t size) {
  std::lock_guard<std::mutex> lock(library::libraryFileMutex());
  library::LibraryIndexFile index;
  if (!bobo::storage::exists(library::libraryIndexPath()) || !index.open(library::libraryIndexPath())) return false;
  const library::BookIdentity book{BookStatusStore::hashOf(path), size};
  uint16_t row = 0xFFFF;
  return index.recentRowsFor(&book, 1, &row) && row != 0xFFFF;
}

uint32_t fileSizeOf(const std::string& path) {
  {
    bobo::storage::File file = bobo::storage::open(path.c_str());
    if (!file) return 0;
    if (!file.isDirectory()) return static_cast<uint32_t>(file.fileSize());
  }
  // An image-folder book: its size in the index (LibraryBuilder).
  return comics::folderIdentitySize(path);
}

// What goes with a book that is gone: its cache, cover, bookmarks, status and
// recent entry.
void forgetBook(const std::string& book) {
  removeIfPresent(bookCachePath(book), true);
  removeIfPresent(LocalShelfSource::coverPathFor(book), false);
  removeIfPresent(BookmarkUtil::getBookmarkPath(book), false);
  BookStatusStore::instance().erase(BookStatusStore::hashOf(book));
  BookStatusStore::instance().save();
  RECENT_BOOKS.removeByPath(book);
  markChanged();
  LOG_INF("LIBEVT", "Book removed: %s", book.c_str());
}
}  // namespace

// File notifications may run off the UI task. Track all potential book formats;
// visibility is decided separately using a snapshot of the installed engines.
static bool potentialBook(const std::string& path) {
  const auto name = baseName(path);
  return apps::engines::bookFileListed(name, UINT16_MAX) &&
         (!apps::engines::engineOnly(apps::engines::formatOf(name)) || apps::engines::publicBookPath(path));
}

std::string libraryRoot() {
  if (SETTINGS.boboReadScope != 1 || SETTINGS.boboReadFolder[0] != '/') return "/";
  std::string root(SETTINGS.boboReadFolder);
  while (root.size() > 1 && root.back() == '/') root.pop_back();
  if (root.size() <= 1 || !bookPathAvailable(root) || !isDirectory(root.c_str())) return "/";
  return root;
}

bool inLibraryScope(const std::string& path) {
  if (!bookPathAvailable(path)) return false;
  const std::string root = libraryRoot();
  if (root != "/" && path.rfind(root + "/", 0) != 0) return false;
  // The walk skips hidden folders (/.bobo among them) and stops LIBRARY_MAX_DEPTH levels down.
  int depth = 0;
  for (size_t i = root == "/" ? 1 : root.size() + 1; i < path.size(); ++i) {
    if ((i == 0 || path[i - 1] == '/') && path[i] == '.') return false;
    if (path[i] == '/') ++depth;
  }
  return depth <= library::LIBRARY_MAX_DEPTH;
}

std::string bookCachePath(const std::string& path) { return sdpaths::epubCacheDir(path); }

void noteBookAdded(const char* path) {
  if (!path || !potentialBook(path)) return;
  const std::string book(path);
  // A file written over an old one: the old one's layout, cover and state are stale.
  removeIfPresent(bookCachePath(book), true);
  removeIfPresent(LocalShelfSource::coverPathFor(book), false);
  BookStatusStore::instance().erase(BookStatusStore::hashOf(book));
  BookStatusStore::instance().save();
  markChanged();
  LOG_INF("LIBEVT", "Book arrived: %s", path);
}

void noteBookRemoved(const char* path) {
  if (!path || !potentialBook(path)) return;
  forgetBook(path);
}

void noteBookMoved(const char* from, const char* to) {
  if (!from || !to) return;
  const std::string oldPath(from), newPath(to);
  if (oldPath == newPath) return;
  if (isDirectory(to)) {
    moveFolderState(oldPath, newPath);
    BookStatusStore::instance().save();
    markChanged();
    return;
  }
  const bool wasBook = potentialBook(oldPath);
  const bool isBook = potentialBook(newPath);
  if (wasBook && isBook) {
    moveBookState(oldPath, newPath);
    BookStatusStore::instance().save();
  } else if (wasBook) {
    noteBookRemoved(from);  // renamed away from a book extension
    return;
  } else if (isBook) {
    noteBookAdded(to);
    return;
  }
  if (wasBook || isBook) markChanged();
}

void noteLibraryChanged() { markChanged(); }

bool deleteBook(const std::string& path) {
  if (isDirectory(path.c_str())) {
    // An image-folder book (lib/Comic): its pages go, the folder only if nothing else is in it.
    if (!comics::deleteFolderBook(path)) {
      LOG_ERR("LIBEVT", "Cannot delete %s", path.c_str());
      return false;
    }
    forgetBook(path);
    return true;
  }
  if (!bobo::storage::remove(path.c_str())) {
    LOG_ERR("LIBEVT", "Cannot delete %s", path.c_str());
    return false;
  }
  noteBookRemoved(path.c_str());
  return true;
}

bool moveBook(const std::string& from, const std::string& to) {
  if (from == to || bobo::storage::exists(to.c_str())) return false;
  if (!bobo::storage::rename(from.c_str(), to.c_str())) {
    LOG_ERR("LIBEVT", "Cannot move %s -> %s", from.c_str(), to.c_str());
    return false;
  }
  noteBookMoved(from.c_str(), to.c_str());
  return true;
}

bool clearBookLayoutCache(const std::string& path) {
  const std::string cache = bookCachePath(path);
  bobo::storage::File dir = bobo::storage::open(cache.c_str());
  if (!dir || !dir.isDirectory()) return false;
  // Names first, deletions after: the directory is not walked while it shrinks.
  std::vector<std::pair<std::string, bool>> children;
  char name[128];
  for (bobo::storage::File entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
    name[0] = '\0';
    entry.getName(name, sizeof(name));
    const bool isDir = entry.isDirectory();
    entry.close();
    if (name[0] && strcmp(name, "progress.bin") != 0) children.emplace_back(cache + "/" + name, isDir);
  }
  dir.close();
  for (const auto& [child, isDir] : children) removeIfPresent(child, isDir);
  return true;
}

unsigned clearLibraryLayoutCaches() {
  std::vector<psram::String, psram::Allocator<psram::String>> paths;
  indexedPaths(paths);
  unsigned cleared = 0;
  for (const auto& path : paths) {
    if (clearBookLayoutCache(std::string(path.data(), path.size()))) ++cleared;
    resetTaskWatchdogIfSubscribed();  // runs on the main task
    bobo::time::delay(1);
  }
  LOG_INF("LIBEVT", "Cleared the layout cache of %u books", cleared);
  return cleared;
}

void restartBook(const std::string& path) {
  removeIfPresent(bookCachePath(path) + "/progress.bin", false);
  BookStatusStore::instance().restart(BookStatusStore::hashOf(path));
  BookStatusStore::instance().save();
}

void openLocalBook(const std::string& path, const std::string& engine) {
  if (path.empty()) return;
  // Same entry policy as Home: the first page takes the fast refresh, the reader's
  // refresh cadence (refreshFrequency) handles the cleanup. The route records the open.
  activityManager.goToReader(path, true, ActivityManager::ReaderEntry::LocalLibrary, nullptr, engine);
}

void noteLocalBookOpened(const std::string& path) {
  const uint32_t size = fileSizeOf(path);
  BookStatusStore::instance().touchOpened(BookStatusStore::hashOf(path), size);
  BookStatusStore::instance().save();
  if (inLibraryScope(path) && !indexed(path, size)) {
    LOG_INF("LIBEVT", "Opened a book the library has not indexed: %s", path.c_str());
    markChanged();
  }
}

}  // namespace reading
