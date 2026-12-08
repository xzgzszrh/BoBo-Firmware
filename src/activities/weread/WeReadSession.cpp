#include "WeReadSession.h"
#include "apps/WeReadInstall.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <HalMemory.h>
#include <Logging.h>

#include <atomic>

#include "WeReadBackground.h"
#include "WeReadDiscoverActivity.h"
#include "WeReadDownloads.h"
#include "WeReadReadingSync.h"
#include "WeReadShelfActivity.h"
#include "WeReadStyle.h"
#include "activities/reader/WeReadStreamer.h"
#include <bobo/time.h>
namespace WeReadSession {
namespace {
std::atomic<bool> open{false};

// Opening the app needs room for TLS sessions next to the reader's working set.
// Once Wi-Fi and TLS have run, the largest block settles near 31 KB on the S3
// boards (their buffers stay resident); below these marks the heap is
// fragmented and a silent restart is cheaper than an app that fails its
// downloads.
constexpr size_t kMinLargestBlock = 24 * 1024;
constexpr size_t kMinFree = 64 * 1024;
constexpr uint32_t kBootGraceMs = 20000;
}  // namespace

void logHeap(const char* reason) {
  const auto heap = HalMemory::getInternalHeap();
  LOG_INF("WRAPP", "%s: internal free=%zu min=%zu largest=%zu", reason, heap.freeBytes, heap.minFreeBytes,
          heap.largestBlockBytes);
}

bool active() { return open.load(); }

void enter() {
  if (!weread::installed() || open.exchange(true)) return;
  const uint32_t began = bobo::time::millis();
  WeReadReadingSync::appOpened();
  LOG_DBG("WRAPP", "enter: reading records scanned in %lu ms", static_cast<unsigned long>(bobo::time::millis() - began));
  logHeap("enter");
}

void leave() {
  if (!open.exchange(false)) return;
  WeReadBackground::instance().cancelNetwork();
  WeReadDownloads::cancelAll();
  WeReadStreamer::stop(true);
  WeReadDiscoverActivity::releaseRetained();
  WeReadShelfActivity::releaseRetained();
  wrui::releaseFonts();
  if (weread::installed()) WeReadReadingSync::requestClosingSync();
  logHeap("leave");
}

bool needsFreshHeap() {
  // Just booted: the heap is as fresh as it gets, and a restart would loop.
  if (bobo::time::millis() < kBootGraceMs) return false;
  const auto heap = HalMemory::getInternalHeap();
  const bool fragmented = heap.largestBlockBytes < kMinLargestBlock || heap.freeBytes < kMinFree;
  if (fragmented) LOG_INF("WRAPP", "Fresh heap needed: free=%zu largest=%zu", heap.freeBytes, heap.largestBlockBytes);
  return fragmented;
}

}  // namespace WeReadSession
