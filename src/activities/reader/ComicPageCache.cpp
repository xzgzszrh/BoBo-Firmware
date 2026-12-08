#include "ComicPageCache.h"

#include <Arduino.h>
#include <Logging.h>

#include <algorithm>

#include "ai/PsramTask.h"
#include <bobo/os.h>
#include <bobo/time.h>
namespace {
// SD reads and the decoders only (no flash writes), so a PSRAM stack is fine.
// PNGdec keeps a few KB of state on the stack. One task for the firmware,
// reused by every comic opened.
voice::PsramTask decodeTask{20 * 1024};
// A page's encoded bytes are read whole into PSRAM, up to this much and
// leaving kPsramReserve for everything else.
constexpr size_t kMaxPageBytes = 12u * 1024 * 1024;
constexpr size_t kPsramReserve = 512u * 1024;
// Wait for the task to finish its page when the reader closes.
constexpr bobo::os::Ticks kExitWait = bobo::os::ms(15000);

struct Locked {
  bobo::os::MutexHandle mutex;
  explicit Locked(bobo::os::MutexHandle m) : mutex(m) { bobo::os::mutex_lock(mutex); }
  ~Locked() { bobo::os::mutex_unlock(mutex); }
};
}  // namespace

bool ComicPageCache::begin(const comic::ComicBook* book, const int maxWidth, const int maxHeight, int slots) {
  end();
  book_ = book;
  slots = std::clamp(slots, 1, kMaxSlots);
  slotBytes_ =
      std::max(comic::PageRaster::bytesFor(maxWidth, maxHeight), comic::PageRaster::bytesFor(maxHeight, maxWidth));
  for (int i = 0; i < slots; ++i) {
    slots_[i] = Slot{};
    slots_[i].pixels = HalMemory::allocatePsram(slotBytes_);
    if (!slots_[i].pixels) break;
    slotCount_ = i + 1;
  }
  // A box is maxWidth x maxHeight or turned: the same pixel count.
  if (slotCount_ == 0 || !decoder_.begin(maxWidth, maxHeight)) {
    LOG_ERR("COMIC", "OOM: page cache (%u slots of %u bytes)", static_cast<unsigned>(slots),
            static_cast<unsigned>(slotBytes_));
    end();
    return false;
  }
  mutex_ = bobo::os::mutex_create();
  wake_ = bobo::os::sem_create_binary();
  done_ = bobo::os::sem_create_binary();
  exited_ = bobo::os::sem_create_binary();
  if (!mutex_ || !wake_ || !done_ || !exited_) {
    end();
    return false;
  }
  stop_.store(false);
  decoder_.setCancel(&stop_);
  if (!decodeTask.start(&ComicPageCache::taskMain, "comic_decode", this, 1, bobo::os::Core::Background)) {
    LOG_ERR("COMIC", "Cannot start the decode task");
    end();
    return false;
  }
  running_ = true;
  return true;
}

void ComicPageCache::end() {
  if (running_) {
    stop_.store(true);
    bobo::os::sem_give(wake_);
    // The task works on this object's buffers: nothing is freed before it is out.
    while (!bobo::os::sem_take(exited_, kExitWait)) LOG_ERR("COMIC", "Waiting for the decode task to stop");
    running_ = false;
  }
  for (auto& slot : slots_) slot = Slot{};
  slotCount_ = 0;
  decoder_.end();
  // The mutex and the semaphores are different bobo::os handle types (SiFli: rt_mutex / rt_sem): each by its own call.
  if (mutex_) bobo::os::mutex_destroy(mutex_);
  mutex_ = nullptr;
  for (bobo::os::SemaphoreHandle* s : {&wake_, &done_, &exited_}) {
    if (*s) bobo::os::sem_destroy(*s);
    *s = nullptr;
  }
  demand_ = ahead_ = busy_ = pinned_ = -1;
  book_ = nullptr;
}

void ComicPageCache::configure(const int boxWidth, const int boxHeight, const comic::Tone tone) {
  if (!mutex_) return;
  Locked lock(mutex_);
  if (boxWidth == boxWidth_ && boxHeight == boxHeight_ && tone == tone_) return;
  boxWidth_ = boxWidth;
  boxHeight_ = boxHeight;
  tone_ = tone;
  ++generation_;  // a decode in progress lands nowhere
  for (int i = 0; i < slotCount_; ++i) {
    slots_[i].page = -1;
    slots_[i].ready = slots_[i].failed = false;
  }
  demand_ = ahead_ = -1;
}

int ComicPageCache::findLocked(const int page) const {
  for (int i = 0; i < slotCount_; ++i)
    if (i != busy_ && slots_[i].page == page && (slots_[i].ready || slots_[i].failed)) return i;
  return -1;
}

bool ComicPageCache::presentLocked(const int page) const {
  return findLocked(page) >= 0 || (busy_ >= 0 && slots_[busy_].page == page);
}

// An empty slot, else the least recently shown; never the one on screen.
int ComicPageCache::victimLocked() const {
  int best = -1;
  for (int i = 0; i < slotCount_; ++i) {
    if (i == pinned_ || i == busy_) continue;
    if (slots_[i].page < 0) return i;
    if (best < 0 || slots_[i].used < slots_[best].used) best = i;
  }
  return best;
}

size_t ComicPageCache::pageByteLimit() const {
  const size_t largest = HalMemory::getPsramHeap().largestBlockBytes;
  return largest > kPsramReserve ? std::min(kMaxPageBytes, largest - kPsramReserve) : 0;
}

const comic::PageRaster* ComicPageCache::acquire(const int index, const uint32_t timeoutMs, comic::DecodeStats* stats,
                                                 bool* wasCached) {
  if (!running_ || !book_ || index < 0 || index >= static_cast<int>(book_->pageCount())) return nullptr;
  const uint32_t start = bobo::time::millis();
  bool waited = false;
  for (;;) {
    {
      Locked lock(mutex_);
      const int at = findLocked(index);
      if (at >= 0) {
        Slot& slot = slots_[at];
        if (demand_ == index) demand_ = -1;
        if (stats) *stats = slot.stats;
        if (wasCached) *wasCached = !waited;
        if (!slot.ready) return nullptr;
        pinned_ = at;
        slot.used = ++clock_;
        return &slot.raster;
      }
      demand_ = index;
    }
    bobo::os::sem_give(wake_);
    if (bobo::time::millis() - start >= timeoutMs) {
      LOG_ERR("COMIC", "Page %d not decoded within %u ms", index, static_cast<unsigned>(timeoutMs));
      return nullptr;
    }
    waited = true;
    bobo::os::sem_take(done_, bobo::os::ms(50));
  }
}

void ComicPageCache::release() {
  if (!mutex_) return;
  Locked lock(mutex_);
  pinned_ = -1;
}

void ComicPageCache::prefetch(const int index) {
  if (!running_ || !book_ || index < 0 || index >= static_cast<int>(book_->pageCount())) return;
  {
    Locked lock(mutex_);
    if (presentLocked(index)) return;
    ahead_ = index;
  }
  bobo::os::sem_give(wake_);
}

void ComicPageCache::taskMain(void* arg) {
  static_cast<ComicPageCache*>(arg)->run();
  voice::PsramTask::finish();
}

void ComicPageCache::run() {
  while (!stop_.load()) {
    bobo::os::sem_take(wake_, bobo::os::kForever);
    while (!stop_.load()) {
      int page = -1, slot = -1, width = 0, height = 0;
      comic::Tone tone = comic::Tone::Gray;
      uint32_t generation = 0;
      {
        Locked lock(mutex_);
        if (demand_ >= 0 && !presentLocked(demand_))
          page = demand_;
        else if (ahead_ >= 0 && !presentLocked(ahead_))
          page = ahead_;
        if (page == ahead_) ahead_ = -1;
        if (page >= 0) slot = victimLocked();
        if (page < 0 || slot < 0 || boxWidth_ <= 0) break;
        busy_ = slot;
        slots_[slot].page = page;
        slots_[slot].ready = slots_[slot].failed = false;
        width = boxWidth_;
        height = boxHeight_;
        tone = tone_;
        generation = generation_;
      }
      comic::DecodeStats stats;
      comic::PageRaster raster;
      bool ok;
      const uint32_t t0 = bobo::time::millis();
      {
        comic::PageBytes bytes;
        ok = book_->readPage(page, bytes, pageByteLimit()) &&
             decoder_.decode(bytes, width, height, comic::Fit::Contain, tone, slots_[slot].pixels.get(), slotBytes_,
                             raster, &stats);
      }
      const uint32_t total = bobo::time::millis() - t0;
      if (ok)
        LOG_INF("COMIC", "page %d: %ux%u -> %ux%u in %u ms (read %u, decode %u, dither %u)%s", page,
                stats.sourceWidth, stats.sourceHeight, raster.width, raster.height, static_cast<unsigned>(total),
                static_cast<unsigned>(total - stats.decodeMs - stats.ditherMs), static_cast<unsigned>(stats.decodeMs),
                static_cast<unsigned>(stats.ditherMs), stats.progressive ? " progressive" : "");
      {
        Locked lock(mutex_);
        busy_ = -1;
        Slot& s = slots_[slot];
        if (generation == generation_ && !stop_.load()) {
          s.raster = raster;
          s.stats = stats;
          s.ready = ok;
          s.failed = !ok;
          s.used = ++clock_;
        } else {
          s.page = -1;
          s.ready = s.failed = false;
        }
      }
      bobo::os::sem_give(done_);
    }
  }
  bobo::os::sem_give(exited_);
}
