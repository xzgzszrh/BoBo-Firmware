#pragma once

#include <cstdint>
#include <string>

// How books arriving or leaving outside BoBo阅读 reach its library. The file
// transfer page, WebDAV and USB drive mode call these; the library index is
// then marked dirty (library::markLibraryIndexDirty, the marker CrossPoint's
// uploads set) and BoBo阅读 walks the card on its next open. The walk reuses
// every unchanged book, so it costs a directory pass. A book's reading cache,
// bookmarks, read state and recent entry follow a move or rename done here.
namespace reading {

// The folder BoBo阅读 indexes: "/" or the chosen 书库位置 when it exists.
std::string libraryRoot();
bool inLibraryScope(const std::string& path);
// /.bobo/epub_<hash>: the reader's cache of a local book (the same
// derivation as Epub's constructor for paths outside the 微信读书 folders).
std::string bookCachePath(const std::string& path);

// A file was written (web upload, WebDAV PUT or COPY): a stale cache under
// its path is dropped and a book marks the index dirty.
void noteBookAdded(const char* path);
// A file was deleted: its cache, cover thumbnail, read state and recent entry go too.
void noteBookRemoved(const char* path);
// A file or folder was renamed or moved. Books keep their reading position.
void noteBookMoved(const char* from, const char* to);
// The card changed in ways nobody reported (USB drive session).
void noteLibraryChanged();

// Deletes a book and everything noteBookRemoved drops.
bool deleteBook(const std::string& path);
// Moves a book (file plus its state). False when the target exists or the rename fails.
bool moveBook(const std::string& from, const std::string& to);
// Everything in a local book's cache except its saved position (progress.bin).
bool clearBookLayoutCache(const std::string& path);
// clearBookLayoutCache for every indexed book; returns how many had a cache.
unsigned clearLibraryLayoutCaches();
// 从头开始: forgets the saved position (and the read mark).
void restartBook(const std::string& path);

// A book opened from BoBo阅读: recorded as just opened (最近阅读), the index
// marked dirty when the book is not in it yet, then the reader opens.
// Record an actual open (never a cancelled engine picker). The open route calls it once a reading
// engine's screen exists, or after the system reader's wait message is on the panel, before any path rewrite.
void noteLocalBookOpened(const std::string& path);
void openLocalBook(const std::string& path, const std::string& engine = "");

}  // namespace reading
