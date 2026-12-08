#pragma once

#include <ComicBook.h>
#include <ComicPageDecoder.h>
#include <HalMemory.h>
#include <bobo/os.h>

#include <atomic>
#include <cstdint>

// Decoded pages for ComicReaderActivity: a few page buffers in PSRAM and one
// decoding task (PSRAM stack). The page after the one on screen decodes while
// it is read, and the page on screen is drawn again for each grayscale plane
// from its buffer, never decoded twice.
class ComicPageCache {
 public:
  static constexpr int kMaxSlots = 3;

  ComicPageCache() = default;
  ComicPageCache(const ComicPageCache&) = delete;
  ComicPageCache& operator=(const ComicPageCache&) = delete;
  ~ComicPageCache() { end(); }

  // `slots` page buffers for boxes up to maxWidth x maxHeight in either
  // orientation, the decoder's work page, and the task.
  bool begin(const comic::ComicBook* book, int maxWidth, int maxHeight, int slots);
  // Stops the task (cancelling a decode in progress) and frees everything.
  void end();

  // The box pages are fitted to and their tone; decoded pages that no longer
  // match are dropped.
  void configure(int boxWidth, int boxHeight, comic::Tone tone);

  // Page `index`, decoded, kept out of reuse until release(). Waits up to
  // timeoutMs; null when it cannot be decoded. `stats` gets how it was decoded.
  const comic::PageRaster* acquire(int index, uint32_t timeoutMs, comic::DecodeStats* stats = nullptr,
                                   bool* wasCached = nullptr);
  void release();
  // Decodes `index` when the task has nothing more urgent (the next page).
  void prefetch(int index);

  int slotCount() const { return slotCount_; }

 private:
  struct Slot {
    HalMemory::PsramBuffer pixels;
    comic::PageRaster raster;
    comic::DecodeStats stats;
    int page = -1;
    bool ready = false;
    bool failed = false;
    uint32_t used = 0;
  };

  static void taskMain(void* arg);
  void run();
  // With mutex_ held.
  int findLocked(int page) const;
  int victimLocked() const;
  bool presentLocked(int page) const;
  size_t pageByteLimit() const;

  const comic::ComicBook* book_ = nullptr;
  comic::PageDecoder decoder_;
  Slot slots_[kMaxSlots];
  int slotCount_ = 0;
  size_t slotBytes_ = 0;

  bobo::os::MutexHandle mutex_ = nullptr;
  bobo::os::SemaphoreHandle wake_ = nullptr;
  bobo::os::SemaphoreHandle done_ = nullptr;
  bobo::os::SemaphoreHandle exited_ = nullptr;
  std::atomic<bool> stop_{false};
  bool running_ = false;

  // Guarded by mutex_.
  int demand_ = -1;
  int ahead_ = -1;
  int busy_ = -1;  // slot being decoded into
  int pinned_ = -1;
  int boxWidth_ = 0;
  int boxHeight_ = 0;
  comic::Tone tone_ = comic::Tone::Gray;
  uint32_t generation_ = 0;
  uint32_t clock_ = 0;
};
