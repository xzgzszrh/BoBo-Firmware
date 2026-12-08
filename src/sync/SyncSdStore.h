#pragma once

#include <SyncJournal.h>

namespace bobosync {
// Single executor; no SD handle is retained between calls. Quiesce the executor
// and invalidate Journal tickets before removing the card or offering USB MSC.
class SdStore final : public Store {
 public:
  SdStore() = default;
  SdStore(const SdStore&) = delete;
  SdStore& operator=(const SdStore&) = delete;
  Result open(const char* owner, void* meta, size_t size) override;
  bool readAt(uint32_t off, void* dst, size_t size) override;
  bool writeAt(uint32_t off, const void* src, size_t size) override;
  bool flush() override;
  bool replaceMeta(const void* meta, size_t size) override;

 private:
  char dir_[80] = {};
  uint64_t generation_ = 0;
};
}  // namespace bobosync
