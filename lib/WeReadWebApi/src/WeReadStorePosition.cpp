#include "WeReadStore.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

namespace WeReadStore {

bool mapFractionToChapter(const std::string& path, float fraction, TocRecord& chapter, uint32_t& chapterOffset) {
  bobo::storage::File toc;
  uint32_t count = 0;
  if (!openToc(path, toc, count) || count == 0) return false;

  uint64_t totalWords = 0;
  TocRecord record;
  for (uint32_t i = 0; i < count; ++i) {
    if (!readTocRecord(toc, i, record)) return false;
    totalWords += record.wordCount;
  }
  if (totalWords == 0) return false;

  fraction = std::max(0.0f, std::min(1.0f, fraction));
  const uint64_t target = static_cast<uint64_t>(fraction * static_cast<double>(totalWords));
  uint64_t before = 0;
  TocRecord lastNonEmpty;
  uint64_t lastBefore = 0;
  bool foundNonEmpty = false;
  for (uint32_t i = 0; i < count; ++i) {
    if (!readTocRecord(toc, i, record)) return false;
    if (record.wordCount > 0) {
      lastNonEmpty = record;
      lastBefore = before;
      foundNonEmpty = true;
      if (target < before + record.wordCount) {
        chapter = record;
        chapterOffset = static_cast<uint32_t>(target - before);
        return true;
      }
    }
    before += record.wordCount;
  }
  if (!foundNonEmpty) return false;
  chapter = lastNonEmpty;
  chapterOffset =
      static_cast<uint32_t>(std::min<uint64_t>(lastNonEmpty.wordCount, target > lastBefore ? target - lastBefore : 0));
  return true;
}

bool mapVisibleOffsetToChapter(const std::string& path, const uint32_t tocIndex, const uint32_t visibleTextOffset,
                               TocRecord& chapter, uint32_t& chapterOffset, float& fraction) {
  bobo::storage::File toc;
  uint32_t count = 0;
  if (!openToc(path, toc, count) || tocIndex >= count) return false;

  uint64_t totalWords = 0;
  uint64_t wordsBefore = 0;
  TocRecord record;
  for (uint32_t i = 0; i < count; ++i) {
    if (!readTocRecord(toc, i, record)) return false;
    if (i < tocIndex) wordsBefore += record.wordCount;
    if (i == tocIndex) chapter = record;
    totalWords += record.wordCount;
  }
  if (chapter.wordCount == 0 || totalWords == 0) return false;

  chapterOffset = std::min(visibleTextOffset, chapter.wordCount);
  fraction = static_cast<float>(static_cast<double>(wordsBefore + chapterOffset) / static_cast<double>(totalWords));
  return true;
}

bool mapNativeOffsetToChapter(const std::string& path, const uint32_t tocIndex, const uint32_t nativeOffset,
                              TocRecord& chapter, uint32_t& chapterOffset) {
  bobo::storage::File toc;
  uint32_t count = 0;
  if (!openToc(path, toc, count) || tocIndex >= count || !readTocRecord(toc, tocIndex, chapter)) return false;
  chapterOffset = nativeOffset;
  return chapter.chapterUid[0] != '\0';
}

bool mapChapterToPosition(const std::string& path, const char* chapterUid, const uint32_t chapterOffset,
                          uint32_t& tocIndex, float& chapterFraction, float& bookFraction) {
  if (!chapterUid || !chapterUid[0]) return false;
  bobo::storage::File toc;
  uint32_t count = 0;
  if (!openToc(path, toc, count) || count == 0) return false;

  uint64_t totalWords = 0;
  uint64_t matchedWords = 0;
  uint32_t matchedChapterWords = 0;
  bool matched = false;
  TocRecord record;
  for (uint32_t i = 0; i < count; ++i) {
    if (!readTocRecord(toc, i, record)) return false;
    if (!matched && strcmp(record.chapterUid, chapterUid) == 0 && record.wordCount > 0) {
      matchedWords = totalWords + std::min(chapterOffset, record.wordCount);
      matchedChapterWords = record.wordCount;
      tocIndex = i;
      matched = true;
    }
    totalWords += record.wordCount;
  }
  if (!matched || totalWords == 0) return false;
  chapterFraction = static_cast<float>(static_cast<double>(std::min(chapterOffset, matchedChapterWords)) /
                                       static_cast<double>(matchedChapterWords));
  bookFraction = static_cast<float>(static_cast<double>(matchedWords) / static_cast<double>(totalWords));
  return true;
}

bool mapChapterToFraction(const std::string& path, const char* chapterUid, const uint32_t chapterOffset,
                          float& fraction) {
  uint32_t tocIndex = 0;
  float chapterFraction = 0.0f;
  return mapChapterToPosition(path, chapterUid, chapterOffset, tocIndex, chapterFraction, fraction);
}

bool loadInitialProgress(const char* bookId, float& fraction) {
  fraction = 0.0f;
  if (!bookId || !bookId[0]) return false;
  InitialProgress progress;
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("WR", initialProgressPath(bookId), file) || file.fileSize64() != sizeof(progress) ||
      file.read(&progress, sizeof(progress)) != static_cast<int>(sizeof(progress)) ||
      progress.magic != kInitialProgressMagic || progress.millionths > 1000000) {
    return false;
  }
  fraction = static_cast<float>(progress.millionths) / 1000000.0f;
  return true;
}

bool saveInitialProgress(const char* bookId, const float fraction) {
  if (!bookId || !bookId[0] || !std::isfinite(fraction) || fraction < 0.0f || fraction > 1.0f) return false;
  const std::string bookDir = bookDirectory(bookId);
  if (!ensureRoot() || !bobo::storage::ensureDirectoryExists(bookDir.c_str())) return false;
  const std::string finalPath = initialProgressPath(bookId);
  const std::string partPath = finalPath + ".part";
  if (bobo::storage::exists(partPath.c_str())) bobo::storage::remove(partPath.c_str());
  const InitialProgress progress{kInitialProgressMagic, static_cast<uint32_t>(fraction * 1000000.0f + 0.5f)};
  bool written = false;
  {
    bobo::storage::File file;
    written =
        bobo::storage::openFileForWrite("WR", partPath, file) && file.write(&progress, sizeof(progress)) == sizeof(progress);
    if (written) file.flush();
  }
  if (!written) {
    if (bobo::storage::exists(partPath.c_str())) bobo::storage::remove(partPath.c_str());
    return false;
  }
  return atomicReplace(partPath, finalPath);
}

bool clearInitialProgress(const char* bookId) {
  if (!bookId || !bookId[0]) return false;
  const std::string finalPath = initialProgressPath(bookId);
  const std::string partPath = finalPath + ".part";
  bool cleared = true;
  if (bobo::storage::exists(finalPath.c_str())) cleared = bobo::storage::remove(finalPath.c_str());
  if (bobo::storage::exists(partPath.c_str())) cleared = bobo::storage::remove(partPath.c_str()) && cleared;
  return cleared;
}

}  // namespace WeReadStore
