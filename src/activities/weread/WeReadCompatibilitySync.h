#pragma once
#include <atomic>

#include "WeReadNativeRead.h"
namespace WeReadCompatibilitySync {
struct Outcome {
  WeReadNativeRead::Result result = WeReadNativeRead::Result::Rejected;
  bool mayHaveApplied = false;
};
Outcome report(const char* bookId, const WeReadNativeRead::Position& position, uint32_t seconds, const char* owner,
               const std::atomic<bool>* cancelled = nullptr);
// One book's cloud record from the web reader (/web/book/getProgress, about 0.6 KB)
// on the device session's cookies, the session report() uses.
WeReadNativeRead::Result readProgress(const char* bookId, WeReadNativeRead::Remote& out, const char* owner,
                                      const std::atomic<bool>* cancelled = nullptr);
bool inspectProgress(const char* bookId);
WeReadNativeRead::Result addToShelf(const char* bookId, const char* owner, const std::atomic<bool>* cancelled);
bool inspectCurrentSession(const char* bookId, bool checkWrite = false);
}  // namespace WeReadCompatibilitySync
