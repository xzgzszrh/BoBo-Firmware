#include "ComicBooks.h"

#include <ComicBook.h>
#include <ComicPageDecoder.h>
#include <FsHelpers.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <bobo/log.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <Memory.h>

#include <algorithm>
#include <cstring>
#include <vector>

#include "LibraryEvents.h"
#include "activities/reader/ProgressFile.h"

namespace reading::comics {
namespace {
// progress.bin: 'C', version, page (u16 LE), total (u16 LE), flags, 0. Eight
// bytes, a size no EPUB/TXT record has (4, 6 or 10).
constexpr uint8_t kMagic = 'C';
constexpr uint8_t kVersion = 1;
constexpr size_t kRecordBytes = 8;
constexpr size_t kNameBytes = 256;

bool isDirectory(const std::string& path) {
  bobo::storage::File file = bobo::storage::open(path.c_str());
  return file && file.isDirectory();
}
}  // namespace

bool looksLikeComic(const std::string& path) {
  if (comic::hasArchiveExtension(path)) return true;
  if (FsHelpers::hasReflowableBookExtension(path)) return false;
  return isDirectory(path);
}

bool loadProgress(const std::string& bookPath, Progress& out) {
  out = Progress{};
  const std::string cache = bookCachePath(bookPath);
  ProgressFile::recover(cache);
  const std::string record = cache + "/progress.bin";
  // A book never opened has none: no "cannot open" log for every library row.
  if (!bobo::storage::exists(record.c_str())) return false;
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("COMIC", record, file)) return false;
  uint8_t data[kRecordBytes]{};
  if (file.read(data, sizeof(data)) != static_cast<int>(sizeof(data)) || data[0] != kMagic || data[1] != kVersion)
    return false;
  out.page = static_cast<uint16_t>(data[2] | (data[3] << 8));
  out.total = static_cast<uint16_t>(data[4] | (data[5] << 8));
  out.flags = data[6];
  return true;
}

bool saveProgress(const std::string& bookPath, const Progress& progress) {
  const std::string cache = bookCachePath(bookPath);
  if (!bobo::storage::ensureDirectoryExists(cache.c_str())) return false;
  const uint8_t data[kRecordBytes] = {kMagic,
                                      kVersion,
                                      static_cast<uint8_t>(progress.page & 0xFF),
                                      static_cast<uint8_t>(progress.page >> 8),
                                      static_cast<uint8_t>(progress.total & 0xFF),
                                      static_cast<uint8_t>(progress.total >> 8),
                                      progress.flags,
                                      0};
  return ProgressFile::writeAtomic(cache, data, sizeof(data));
}

int percent(const std::string& bookPath) {
  Progress progress;
  if (!loadProgress(bookPath, progress) || progress.total == 0) return -1;
  if (progress.page >= progress.total) return 100;
  // The page on screen counts as read; the last page itself stays below 100.
  return std::clamp((progress.page + 1) * 100 / progress.total, 0, 99);
}

bool setStartPage(const std::string& bookPath, const uint16_t page) {
  Progress progress;
  loadProgress(bookPath, progress);
  progress.page = page;
  if (progress.total <= page) progress.total = static_cast<uint16_t>(page + 1);
  return saveProgress(bookPath, progress);
}

bool buildCover(const std::string& bookPath, const std::string& destPath, const int width, const int height,
                const std::atomic<bool>* cancel) {
  if (width < 1 || height < 1 || width > 512 || height > 512) return false;
  comic::ComicBook book(bookPath);
  return book.load(/*firstPageOnly=*/true) && comic::writeCoverThumb(book, destPath, width, height, cancel);
}

uint32_t folderIdentitySize(const std::string& path) {
  uint32_t size = 0;
  return comic::isImageFolder(path, &size) ? size : 0;
}

bool deleteFolderBook(const std::string& path) {
  if (!comic::isImageFolder(path)) return false;
  std::vector<std::string> pages;
  {
    bobo::storage::File dir = bobo::storage::open(path.c_str());
    if (!dir || !dir.isDirectory()) return false;
    auto name = makeUniqueNoThrow<char[]>(kNameBytes);
    if (!name) return false;
    for (bobo::storage::File entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
      name[0] = '\0';
      entry.getName(name.get(), kNameBytes);
      const bool isDir = entry.isDirectory();
      entry.close();
      if (!isDir && comic::isPageImageName(name.get())) pages.emplace_back(path + "/" + name.get());
    }
  }
  bool ok = true;
  for (const auto& page : pages) ok = bobo::storage::remove(page.c_str()) && ok;
  // Only an empty folder goes; anything else the user kept there stays.
  bobo::storage::rmdir(path.c_str());
  LOG_INF("COMIC", "Deleted %u page images of %s", static_cast<unsigned>(pages.size()), path.c_str());
  return ok;
}

const char* formatLabel(const std::string& path) {
  if (comic::hasArchiveExtension(path)) return "CBZ";
  if (FsHelpers::hasReflowableBookExtension(path)) return nullptr;
  return tr(STR_COMIC_FORMAT_FOLDER);
}

}  // namespace reading::comics
