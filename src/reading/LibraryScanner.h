#pragma once

#include <atomic>
#include <cstdint>
#include <string>

#include "library/LibraryBuilder.h"

namespace reading {

// Rebuilds the BoBo阅读 index (/.bobo/library/index.idx) off the UI task.
// The builder reconciles with the previous index, so a rescan of an unchanged
// card re-reads no book; only the directory walk is repeated. It walks the
// 书库位置 (libraryRoot()), then lets BookStatusStore record the books it has
// not seen. Process-lifetime: leaving the screen never kills a scan halfway
// through its SD writes (the new index only goes live by rename at the end).
class LibraryScanner {
 public:
  static LibraryScanner& instance();
  // False while a scan runs or when its task cannot be created. `fresh`
  // drops the index first (重建书库): every book's metadata is read again.
  bool start(bool fresh = false);
  bool busy() const { return running_.load(); }
  // Once per finished scan: true with its result.
  bool take(bool& ok, library::BuildStats& stats);
  // A scan finished since boot (the card is walked once per boot at least).
  bool scannedThisBoot() const { return scanned_.load(); }
  // The folder the last scan walked (empty before the first); main task.
  const std::string& lastRoot() const { return root_; }
  // A book arrived, left or moved. One reported while a scan runs leaves the
  // index dirty after it, since the walk may already have passed its folder.
  void noteChange() { changes_.fetch_add(1); }

 private:
  static void task(void* context);
  std::atomic<bool> running_{false};
  std::atomic<bool> ready_{false};
  std::atomic<bool> scanned_{false};
  std::atomic<uint32_t> changes_{0};
  uint16_t extraFormats_ = 0;  // UI snapshot; the walk never touches the app registry.
  bool fresh_ = false;
  bool swept_ = false;
  std::string root_;
  bool ok_ = false;
  library::BuildStats stats_{};
};

}  // namespace reading
