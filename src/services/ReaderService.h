#pragma once

#include "ServiceTypes.h"

namespace bobo::svc {

// Both fields come from the host, never from ELF/Lua. A relaunch (including
// an account change) gets a fresh session, even if the owner did not change.
struct ReaderCaller {
  OwnerId owner;
  uint32_t session;
};

struct ReaderRef {
  uint32_t token;  // Index/key in the host grant table, not a path or pointer.
};
using ReaderHandle = uint32_t;

enum class ReaderOutcome : uint8_t { Completed = 0, Cancelled = 1, Failed = 2 };  // SD ticket v1.
struct ReaderReturn {
  ReaderHandle handle = 0;
  ReaderOutcome outcome = ReaderOutcome::Failed;
  int16_t percent = -1;  // Latest known whole-book position (0..100), or unknown.
};

class ReaderHost {
 public:
  // Admission gate, on the host loop. Check the current reader.open grant AND
  // resolve this ref for this exact caller (picker grant or owned content).
  // Ok means local work for this triple was queued; any error queues nothing.
  // Do not enter the reader or call back into the service inline. Pin the
  // resource or revalidate at use; never let the app substitute a path.
  virtual Result queueOpen(ReaderCaller caller, ReaderRef ref, ReaderHandle handle) = 0;

 protected:
  ~ReaderHost() = default;  // Borrowed; never destroyed through this interface.
};

// One instance per host loop; serialized, non-reentrant. No render-task calls.
// One system reader, one outstanding request INCLUDING its unconsumed return.
// The service outlives activities; neither app nor reader pointers are retained.
class ReaderService {
 public:
  explicit ReaderService(ReaderHost& host) : host_(host) {}
  ReaderService(const ReaderService&) = delete;
  ReaderService& operator=(const ReaderService&) = delete;

  // Binding entry. Only ref comes from the app. On failure outHandle is zero.
  Result request(ReaderCaller caller, ReaderRef ref, ReaderHandle& outHandle);

  // Trusted reader adapter only. Claim the queued request BEFORE navigation;
  // if stale, drop the queued work. Failed/Cancelled are legal before begin.
  Result begin(ReaderCaller caller, ReaderHandle handle);
  Result progress(ReaderCaller caller, ReaderHandle handle, int32_t percent);
  Result finish(ReaderCaller caller, ReaderHandle handle, ReaderOutcome outcome);

  // Host dispatches reader.result only after the SAME foreground session is
  // resumed. Success consumes it; on failure out is empty (handle == 0).
  Result takeReturn(ReaderCaller caller, ReaderHandle handle, ReaderReturn& out);
  // On actual session death/revocation, not temporary reader suspension.
  Result discardSession(ReaderCaller caller);

 private:
  friend class ReaderNavigation;  // Trusted adapter; restore only after a host grant was redeemed.
  enum class Phase : uint8_t { Idle, Queued, Reading, Returned };
  Result matchSession(ReaderCaller caller) const;
  Result match(ReaderCaller caller, ReaderHandle handle) const;
  void clear();

  ReaderHost& host_;
  ReaderCaller caller_{};
  ReaderHandle lastHandle_ = 0;  // Never reset by clear(), never wraps.
  int16_t percent_ = -1;
  ReaderOutcome outcome_ = ReaderOutcome::Failed;
  Phase phase_ = Phase::Idle;
};

}  // namespace bobo::svc
