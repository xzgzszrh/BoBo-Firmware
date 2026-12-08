#pragma once

#include <atomic>

namespace apps::authcallback {
// Exclusive ownership, not a mutex held across SDK calls. A stopped app task's
// owner can release its lease without inheriting a dead task's lock.
class Lease final {
 public:
  bool acquire(const void* owner) {
    if (!owner) return false;
    const void* empty = nullptr;
    return holder.compare_exchange_strong(empty, owner);
  }
  bool owns(const void* owner) const { return owner && holder.load() == owner; }
  void release(const void* owner) {
    if (owner) holder.compare_exchange_strong(owner, nullptr);
  }

 private:
  std::atomic<const void*> holder{nullptr};
};
}  // namespace apps::authcallback
