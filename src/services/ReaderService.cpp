#include "ReaderService.h"

namespace bobo::svc {

Result ReaderService::request(ReaderCaller caller, ReaderRef ref, ReaderHandle& outHandle) {
  outHandle = 0;
  if (!caller.owner || !caller.session || !ref.token) return Result::Invalid;
  if (phase_ != Phase::Idle) return Result::Busy;
  if (lastHandle_ == INT32_MAX) return Result::NoSpace;  // Positive signed ABI range, no ABA on exhaustion.

  const ReaderHandle next = lastHandle_ + 1;
  const Result admitted = host_.queueOpen(caller, ref, next);
  if (admitted != Result::Ok) return admitted;
  caller_ = caller;
  phase_ = Phase::Queued;
  outHandle = lastHandle_ = next;
  return Result::Ok;
}

Result ReaderService::matchSession(ReaderCaller caller) const {
  if (!caller.owner || !caller.session) return Result::Invalid;
  // Foreign and stale keys are indistinguishable; neither may inspect the slot.
  if (phase_ == Phase::Idle || caller.owner != caller_.owner || caller.session != caller_.session)
    return Result::NotFound;
  return Result::Ok;
}

Result ReaderService::match(ReaderCaller caller, ReaderHandle handle) const {
  if (!handle) return Result::Invalid;
  const Result rc = matchSession(caller);
  if (rc != Result::Ok) return rc;
  return handle == lastHandle_ ? Result::Ok : Result::NotFound;
}

Result ReaderService::begin(ReaderCaller caller, ReaderHandle handle) {
  const Result rc = match(caller, handle);
  if (rc != Result::Ok) return rc;
  if (phase_ != Phase::Queued) return Result::NotReady;
  phase_ = Phase::Reading;
  return Result::Ok;
}

Result ReaderService::progress(ReaderCaller caller, ReaderHandle handle, int32_t percent) {
  const Result rc = match(caller, handle);
  if (rc != Result::Ok) return rc;
  if (phase_ != Phase::Reading) return Result::NotReady;
  if (percent < 0 || percent > 100) return Result::Invalid;
  percent_ = static_cast<int16_t>(percent);  // A backwards page turn is legitimate.
  return Result::Ok;
}

Result ReaderService::finish(ReaderCaller caller, ReaderHandle handle, ReaderOutcome outcome) {
  const Result rc = match(caller, handle);
  if (rc != Result::Ok) return rc;
  if (phase_ == Phase::Returned) return Result::NotReady;
  switch (outcome) {
    case ReaderOutcome::Completed:
      if (phase_ != Phase::Reading) return Result::NotReady;
      break;
    case ReaderOutcome::Cancelled:
    case ReaderOutcome::Failed:
      break;
    default:
      return Result::Invalid;
  }
  outcome_ = outcome;
  phase_ = Phase::Returned;
  return Result::Ok;
}

Result ReaderService::takeReturn(ReaderCaller caller, ReaderHandle handle, ReaderReturn& out) {
  out = {};
  const Result rc = match(caller, handle);
  if (rc != Result::Ok) return rc;
  if (phase_ != Phase::Returned) return Result::NotReady;
  out = {lastHandle_, outcome_, percent_};
  clear();
  return Result::Ok;
}

Result ReaderService::discardSession(ReaderCaller caller) {
  const Result rc = matchSession(caller);
  if (rc == Result::Ok) clear();
  return rc;
}

void ReaderService::clear() {
  caller_ = {};
  percent_ = -1;
  outcome_ = ReaderOutcome::Failed;
  phase_ = Phase::Idle;
}

}  // namespace bobo::svc
