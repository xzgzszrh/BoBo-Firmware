#pragma once
#include <cstdint>
namespace WeReadStreamer {
void start(const char* bookId, uint32_t startingChapter, uint32_t totalChapters, bool temporaryConnection = false);
void notifyUserChapter(uint32_t chapterIndex);
void notifyInteraction();
void stop(bool force = false);
bool requestWholeBook(const char* bookId, bool temporaryConnection = false);
// Stops caching the rest of the book; what is on the card stays.
void cancelWholeBook(const char* bookId);
// True while the book is set to cache whole (download.pending).
bool wholeBookPlanned(const char* bookId);
// True once caching the whole book was turned off for it.
bool wholeBookDeclined(const char* bookId);
bool temporaryDownload(const char* bookId);
bool downloading();
bool activeDownload();
void resumeDownload();
bool networkBusy();
// Includes cancellation unwind and local writes between network transfers.
bool workerRunning();
struct Transfer {
  bool active = false, wholeBook = false;
  uint32_t first = 0, last = 0, total = 0;
};
Transfer transfer();
bool isChapterAvailable(const char* bookId, uint32_t chapterIndex);
bool chapterFailed(const char* bookId, uint32_t chapterIndex);
// That failure was WeRead refusing the chapter to this account (paid, members only).
bool chapterNeedsPurchase(const char* bookId, uint32_t chapterIndex);
}  // namespace WeReadStreamer
