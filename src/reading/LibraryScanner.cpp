#include "LibraryScanner.h"
#include "reading/WeReadBookPath.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <bobo/storage.h>
#include <bobo/log.h>
#include <cstdint>
#include <bobo/os.h>

#include <mutex>

#include "BookStatusStore.h"
#include "LibraryEvents.h"
#include "apps/AppEngines.h"

namespace reading {
namespace {
// The walk itself is shallow; EPUB metadata reads run expat and the zip
// inflater on this stack, and so do the progress reads of the status sweep.
// The builder's per-library buffers are heap (PSRAM above 4 KB), so the stack
// only carries frames.
constexpr uint32_t kStackBytes = 10 * 1024;
}  // namespace

LibraryScanner& LibraryScanner::instance() {
  static LibraryScanner scanner;
  return scanner;
}

bool LibraryScanner::start(const bool fresh) {
  if (running_.exchange(true)) return false;
  ready_.store(false);
  // Read on the UI task: the settings are not touched from the scan task.
  root_ = libraryRoot();
  fresh_ = fresh;
  extraFormats_ = apps::engines::installedExtraFormats();
  if (!bobo::os::spawn({"LibScan", kStackBytes, 1, bobo::os::Core::Background}, task, this)) {
    running_.store(false);
    LOG_ERR("LIBIDX", "Cannot create the library scan task");
    return false;
  }
  return true;
}

bool LibraryScanner::take(bool& ok, library::BuildStats& stats) {
  if (running_.load() || !ready_.exchange(false)) return false;
  ok = ok_;
  stats = stats_;
  return true;
}

void LibraryScanner::task(void* context) {
  auto& self = *static_cast<LibraryScanner*>(context);
  const uint32_t changesBefore = self.changes_.load();
  if (self.fresh_) {
    std::lock_guard<std::mutex> lock(library::libraryFileMutex());
    if (bobo::storage::exists(library::libraryIndexPath())) bobo::storage::remove(library::libraryIndexPath());
  }
  library::BuildStats stats;
  const bool ok = library::buildLibraryIndex(self.root_.c_str(), stats, /*readMetadata=*/true, self.extraFormats_,
                                           [](const std::string& path) { return bookPathAvailable(path); });
  LOG_INF("LIBIDX",
          "Scan of %s %s: books=%u folders=%u added=%u removed=%u renamed=%u parsed=%u reused=%u skipped=%u walk=%ums",
          self.root_.c_str(), ok ? "done" : "failed", stats.books, stats.folders, stats.added, stats.removed,
          stats.renamed, stats.parsed, stats.metadataReused, stats.unreadableSkipped,
          static_cast<unsigned>(stats.walkMs));
  if (self.changes_.load() != changesBefore) library::markLibraryIndexDirty();
  // Read states of books new to the index (and of every book once per boot).
  if (ok && (stats.indexReplaced || !self.swept_)) {
    BookStatusStore::instance().sweepIndex();
    self.swept_ = true;
  }
  self.ok_ = ok;
  self.stats_ = stats;
  self.scanned_.store(true);
  self.ready_.store(true);
  // Last access to the owner before the task ends.
  self.running_.store(false);
  bobo::os::task_exit();
}

}  // namespace reading
