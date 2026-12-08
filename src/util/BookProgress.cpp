#include "BookProgress.h"
#include "apps/WeReadInstall.h"
#include "reading/WeReadBookPath.h"

#include <Epub.h>
#include <FsHelpers.h>
#include <bobo/storage.h>
#include <bobo/log.h>
#include <cstdint>
#include <string>
#include <Memory.h>
#include <SdPaths.h>
#include <WeReadStore.h>

#include <algorithm>

#include "activities/reader/ProgressFile.h"
#include "reading/ComicBooks.h"

namespace {
// The EPUB / TXT place: book percent, and when `out` is given the chapter.
int loadReflowable(const std::string& path, BookPosition* out) {
  // Metadata objects exceed the stack budget; only the featured book is loaded, once per entry.
  auto epub = makeUniqueNoThrow<Epub>(path, sdpaths::kDataDir);
  if (!epub) {
    LOG_ERR("HOME", "OOM: progress metadata");
    return -1;
  }
  if (!epub->load(false, true)) return -1;
  if (out) out->chapters = std::max(0, epub->getTocItemsCount());
  bobo::storage::File file;
  ProgressFile::recover(epub->getCachePath());
  if (!bobo::storage::openFileForRead("HOME", epub->getCachePath() + "/progress.bin", file)) return -1;
  uint8_t data[10]{};
  const int size = file.read(data, sizeof(data));
  if (size != 4 && size != 6 && size != 10) return -1;
  const int spine = data[0] | (data[1] << 8);
  const int page = data[2] | (data[3] << 8);
  const int total = size >= 6 ? data[4] | (data[5] << 8) : 0;
  if (epub->getSpineItemsCount() <= 0 || epub->getBookSize() == 0) return -1;
  if (spine == epub->getSpineItemsCount()) return 100;
  if (spine > epub->getSpineItemsCount()) return -1;
  if (out) {
    const int toc = epub->getTocIndexForSpineIndex(spine);
    if (toc >= 0) out->chapter = epub->getTocItem(toc).title;
  }
  const float fraction = total > 0 && page != UINT16_MAX ? std::clamp(float(page) / total, 0.0f, 1.0f) : 0;
  return std::clamp(static_cast<int>(epub->calculateProgress(spine, fraction) * 100 + 0.5f), 0, 100);
}
}  // namespace

int loadBookProgress(const std::string& path) {
  if (!reading::bookPathAvailable(path)) return -1;
  char bookId[64] = {};
  float saved = 0;
  if (weread::installed() && reading::isWeReadBookPath(path) && WeReadStore::findBookIdForPath(path, bookId, sizeof(bookId))) {
    // The further of this device's place and the cloud's.
    float local = 0;
    const bool hasLocal = WeReadStore::loadLocalProgress(bookId, local);
    const bool hasCloud = WeReadStore::loadInitialProgress(bookId, saved);
    if (hasLocal || hasCloud)
      return std::clamp(static_cast<int>(std::max(local, saved) * 100.0f + 0.5f), 0, 100);
  }
  if (reading::comics::looksLikeComic(path)) return reading::comics::percent(path);
  if (!FsHelpers::hasReflowableBookExtension(path)) return -1;
  return loadReflowable(path, nullptr);
}

bool loadBookPosition(const std::string& path, BookPosition& out) {
  out = BookPosition{};
  if (!reading::bookPathAvailable(path)) return false;
  if (reading::comics::looksLikeComic(path)) {
    out.percent = reading::comics::percent(path);
    return out.percent >= 0;
  }
  if (!FsHelpers::hasReflowableBookExtension(path)) return false;
  out.percent = loadReflowable(path, &out);
  return out.percent >= 0 || out.chapters > 0;
}
