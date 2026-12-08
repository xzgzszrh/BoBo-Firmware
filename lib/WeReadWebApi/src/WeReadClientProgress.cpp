#include "WeReadClient.h"

#ifdef ENABLE_CHINESE_VERSION

#include <bobo/log.h>
#include <cstdint>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "../../../src/activities/weread/WeReadNativeRead.h"
#include "WeReadClientInternal.h"

namespace WeReadClient {

Error Operation::fetchProgressOnce() {
  WeReadNativeRead::Remote remote;
  const auto result = WeReadNativeRead::fetch(book_.bookId, remote, session_.vid);
  if (result != WeReadNativeRead::Result::Ok)
    return result == WeReadNativeRead::Result::Authentication ? Error::SessionExpired : Error::Network;
  if (!WeReadStore::loadSession(session_)) return Error::SessionExpired;
  auto& target = progressSyncResult_.remote;
  snprintf(target.chapterUid, sizeof(target.chapterUid), "%u", unsigned(remote.position.chapterUid));
  target.percent = remote.position.percent;
  target.chapterOffset = remote.position.chapterOffset;
  target.updateTime = remote.updatedAt;
  target.chapterIndex = remote.position.chapterIndex;
  target.readingTime = remote.readingSeconds;
  target.hasChapterOffset = remote.position.chapterUid != 0;
  target.hasUpdateTime = remote.updatedAt != 0;
  return Error::Ok;
}

float Operation::normalizedRemoteProgress() const {
  const auto& remote = progressSyncResult_.remote;
  float remoteFraction = remote.percent / 100.0f;
  if (remote.hasChapterOffset) {
    float mapped = 0.0f;
    if (WeReadStore::mapChapterToFraction(tocPath_, remote.chapterUid, remote.chapterOffset, mapped)) {
      remoteFraction = mapped;
    }
  }
  return std::max(0.0f, std::min(1.0f, remoteFraction));
}

bool Operation::sameRemotePosition() const {
  const auto& remote = progressSyncResult_.remote;
  if (remote.hasChapterOffset && remote.chapterUid[0] && chapter_.chapterUid[0]) {
    return strcmp(remote.chapterUid, chapter_.chapterUid) == 0 && remote.chapterOffset == progressChapterOffset_;
  }
  const uint32_t localMillionths =
      static_cast<uint32_t>(std::max(0.0f, std::min(1.0f, progressSyncInput_.localFraction)) * 1000000.0f + 0.5f);
  const uint32_t remoteMillionths = static_cast<uint32_t>(normalizedRemoteProgress() * 1000000.0f + 0.5f);
  return localMillionths == remoteMillionths;
}

void Operation::persistInitialProgress() {
  const bool hasInitialProgress = initialProgressValid_ && initialProgressFraction_ > 0.0f;
  const bool saved = hasInitialProgress ? WeReadStore::saveInitialProgress(book_.bookId, initialProgressFraction_)
                                        : WeReadStore::clearInitialProgress(book_.bookId);
  if (!saved) {
    LOG_ERR("WR", "Failed to update initial progress for %s", book_.bookId);
    WeReadStore::clearInitialProgress(book_.bookId);
  }

  const bool onlineRead = options_.chapterScope == DownloadOptions::ChapterScope::OnlineRead;
  if (!(hasInitialProgress || onlineRead) || outputPath_.empty()) return;
  WeReadStore::TocRecord currentChapter;
  uint32_t currentOffset = 0;
  uint32_t exactIndex = firstChapterIndex_;
  const bool exact =
      WeReadStore::findTocIndex(tocPath_, progressSyncResult_.remote.chapterUid, exactIndex) || onlineRead;
  if (!exact && !WeReadStore::mapFractionToChapter(tocPath_, initialProgressFraction_, currentChapter, currentOffset)) {
    return;
  }
  const std::string cachePath = epubCachePath(outputPath_);
  const std::string progFile = cachePath + "/progress.bin";
  if (bobo::storage::exists(progFile.c_str())) return;
  bobo::storage::ensureDirectoryExists(cachePath.c_str());
  uint32_t tocIndex = exactIndex;
  if (!exact && !WeReadStore::findTocIndex(tocPath_, currentChapter.chapterUid, tocIndex)) return;
  const uint16_t spineIdx = static_cast<uint16_t>(tocIndex);
  const uint8_t data[4] = {static_cast<uint8_t>(spineIdx & 0xFF), static_cast<uint8_t>((spineIdx >> 8) & 0xFF), 0, 0};
  const std::string tmpPath = cachePath + "/progress.bin.tmp";
  bobo::storage::File f;
  if (bobo::storage::openFileForWrite("WR", tmpPath, f)) {
    f.write(data, sizeof(data));
    f.flush();
    f.close();
    bobo::storage::remove(progFile.c_str());
    bobo::storage::rename(tmpPath.c_str(), progFile.c_str());
    LOG_INF("WR", "seeded initial reader progress: spine=%u at %s", spineIdx, progFile.c_str());
  }
}

Error Operation::decideProgress() {
  const float remoteFraction = normalizedRemoteProgress();
  progressSyncResult_.remote.percent = remoteFraction * 100.0f;
  bool preciseLocal = false;
  const char* basis = "fraction";
  switch (progressSyncInput_.localOffsetBasis) {
    case LocalOffsetBasis::None:
      break;
    case LocalOffsetBasis::VisibleText:
      preciseLocal = WeReadStore::mapVisibleOffsetToChapter(tocPath_, progressSyncInput_.localTocIndex,
                                                            progressSyncInput_.localOffset, chapter_,
                                                            progressChapterOffset_, progressSyncInput_.localFraction);
      if (preciseLocal) basis = "visible_text";
      break;
    case LocalOffsetBasis::RawXhtmlUtf16:
      preciseLocal = WeReadStore::mapNativeOffsetToChapter(
          tocPath_, progressSyncInput_.localTocIndex, progressSyncInput_.localOffset, chapter_, progressChapterOffset_);
      if (preciseLocal) basis = "raw_xhtml_utf16";
      break;
  }
  if (!preciseLocal && !WeReadStore::mapFractionToChapter(tocPath_, progressSyncInput_.localFraction, chapter_,
                                                          progressChapterOffset_)) {
    return Error::Unavailable;
  }
  LOG_INF("WR", "local progress mapping: precise=%u basis=%s toc=%u chapter=%s offset=%u fraction=%lu",
          static_cast<unsigned>(preciseLocal), basis, static_cast<unsigned>(progressSyncInput_.localTocIndex),
          chapter_.chapterUid, static_cast<unsigned>(progressChapterOffset_),
          static_cast<unsigned long>(progressSyncInput_.localFraction * 1000000.0f + 0.5f));
  const bool samePosition = sameRemotePosition();
  const ProgressAction action = progressAction(progressSyncMode_, samePosition);
  LOG_INF("WR", "progress decision: mode=%u same=%u action=%u", static_cast<unsigned>(progressSyncMode_),
          static_cast<unsigned>(samePosition), static_cast<unsigned>(action));
  switch (action) {
    case ProgressAction::AlreadySynced:
      progressSyncResult_.outcome = ProgressSyncOutcome::AlreadySynced;
      break;
    case ProgressAction::SelectDirection:
      progressSyncResult_.outcome = ProgressSyncOutcome::SelectionRequired;
      break;
    case ProgressAction::ApplyRemote:
      progressSyncResult_.outcome = ProgressSyncOutcome::ApplyRemote;
      break;
    case ProgressAction::UploadLocal:
      // Outcome stays Pending; the step machine uploads and then verifies.
      break;
  }
  return Error::Ok;
}

Error Operation::sendProgressOnce() {
  const WeReadNativeRead::Position position{
      static_cast<uint32_t>(strtoul(chapter_.chapterUid, nullptr, 10)), chapter_.chapterIdx, progressChapterOffset_,
      static_cast<uint32_t>(std::clamp(progressSyncInput_.localFraction, 0.0f, 1.0f) * 100.0f)};
  const auto result = WeReadNativeRead::report(book_.bookId, position, 0, session_.vid);
  if (result == WeReadNativeRead::Result::Ok) return Error::Ok;
  if (result == WeReadNativeRead::Result::Authentication) return Error::SessionExpired;
  return result == WeReadNativeRead::Result::Network ? Error::Network : Error::Protocol;
}

}  // namespace WeReadClient

#endif
