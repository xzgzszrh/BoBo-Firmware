#pragma once

#include <atomic>
#include <cstdint>
#include <string>

// The reading core's view of comic books (lib/Comic): a .cbz file or a folder
// of images, opened by ComicReaderActivity through the normal open-book route
// (ReaderActivity::create). Their place is kept like any book's, in
// <bookCachePath>/progress.bin (ProgressFile), so restart, delete, move and the
// library's progress all work unchanged; only the record differs (Progress).
namespace reading::comics {

struct Progress {
  static constexpr uint8_t kMono = 1;    // black and white instead of four grays
  static constexpr uint8_t kRotate = 2;  // turned a quarter (spreads in landscape)
  uint16_t page = 0;   // 0-based; == total once the end page was reached
  uint16_t total = 0;  // the page count when saved
  uint8_t flags = 0;
};

// A .cbz, or a path without a book extension that is a folder (one open, no walk).
bool looksLikeComic(const std::string& path);

bool loadProgress(const std::string& bookPath, Progress& out);
bool saveProgress(const std::string& bookPath, const Progress& progress);
// Read share in percent, -1 without a saved place. 100 only past the last page.
int percent(const std::string& bookPath);
// Next open starts at `page` (keeps the book's display flags).
bool setStartPage(const std::string& bookPath, uint16_t page);

// The library thumbnail (1-bit, the first page cropped to `width` x `height`).
bool buildCover(const std::string& bookPath, const std::string& destPath, int width, int height,
                const std::atomic<bool>* cancel = nullptr);

// An image folder's size in the library index (the bytes of its images), 0 for
// anything else.
uint32_t folderIdentitySize(const std::string& path);
// Deletes an image folder book: its page images, then the folder if that
// leaves it empty. Other files are kept.
bool deleteFolderBook(const std::string& path);

// The format shown for a library book: "CBZ", the image-folder label for a
// path without a book extension (only image folders are indexed without one,
// see LibraryBuilder), nullptr for the reflowable formats.
const char* formatLabel(const std::string& path);

}  // namespace reading::comics
