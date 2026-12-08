#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

#include "WeReadReadingLedger.h"
#include "reading/ProgressDecision.h"
namespace WeReadReadingSync {
enum class Status : uint8_t {
  Idle,
  Pending,
  Syncing,
  Synced,
  NetworkError,
  LoginRequired,
  VerificationPending,
  Unsupported,
  StorageError,
  TimePending
};
void begin(const char* bookId);
void end();
// A page is on screen. The first call after begin() is where the book opened
// (not a move); later calls with a different position are real moves.
void notePosition(uint32_t spine, uint32_t visibleOffset, uint32_t percent);
void tick(bool textVisible, bool interaction, bool allowAutomatic = true);
void accountUpdated();
// The app is closing: hand unsent positions to one last upload, even though
// automatic sync is off outside the app.
void requestClosingSync();
// That closing sync has not ended yet (net keeps the radio up for it): true from
// requestClosingSync() until the sync finished, or was dropped (nothing to send,
// sync off, login required, or no room to start within 20 s).
bool closingPending();
// Lock / sleep (main.cpp enterDeepSleep): beforeSleep() persists the open book
// and, when its position moved since the last upload, starts sending it (the
// job's lease brings the radio up); finishBeforeSleep() waits for that upload (bounded,
// cancelled after budgetMs) once the lock screen is on the panel.
void beforeSleep();
void finishBeforeSleep(uint32_t budgetMs);
// One book's unsent position (or time): the ReadingSync job given a book id.
bool uploadBook(const char* bookId, const std::atomic<bool>* cancelled);
// The app opened: send what earlier sessions left unsent, soon.
void appOpened();
void flush();
bool prepareCompatibility(const char* bookId);
bool verifyCompatibility(const char* bookId, uint32_t seconds = 15);
bool synchronize(bool all = false, const std::atomic<bool>* cancelled = nullptr);
Status status();
const char* statusName(Status value);  // one word or two for logs
uint32_t pendingSeconds();
uint32_t pendingBooks();
uint32_t pendingPositions();
std::string pendingDescription();
void refreshPending();
// With foreground/background writers stopped, discard RAM-only uploads too. Retry if the boot scan still owns them.
bool discardForUninstall();
void inspectRecord(const char* bookId);
void inspectPending();
bool activeBook();

// --- The open book against the cloud (WeReadProgressSync) -------------------
// Compare the open book with the cloud on the next sync run (soon, in the
// background; never blocks the reader).
void requestCloudCheck();
// The reader turned a page or jumped since the book opened.
bool movedSinceOpen();
// Snapshot of the open book's record; false when no book is open.
bool openRecord(Ledger& out);
// A cloud position that beat the open book's, once per decision.
bool takeOffer(CloudMark& mark, reading::SyncVerdict& verdict);
// The reader moved to `mark` (counts as reconciled, not as a local move).
void adoptCloud(const CloudMark& mark);
// The reader stayed: the cloud position is seen and the current page becomes
// a local move, so the next upload wins.
void keepLocal(const CloudMark& mark);
// The decision for `record` against `cloud`, as background sync makes it
// (exposed for the open-time check and the serial inspector).
reading::SyncVerdict verdictFor(const Ledger& record, const CloudMark& cloud, bool localMapped, uint32_t localChapter,
                                uint32_t localOffset);
// The cloud mark as an offer target: false for a position that is no reading
// at all (start of the book with no progress).
bool offerable(const CloudMark& cloud);
bool cloudMoved(const CloudMark& seen, const CloudMark& cloud);
}  // namespace WeReadReadingSync
