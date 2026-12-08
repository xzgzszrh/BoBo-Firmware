#pragma once

#include <array>
#include <string>

#include "ReaderService.h"

namespace bobo::svc {

struct ReaderKey {
  ReaderCaller caller{};
  ReaderRef ref{};
  ReaderHandle handle = 0;
};
enum class ReaderSource { None, PublicPicker, AppPrivate };
struct ReaderBook {
  ReaderSource source = ReaderSource::None;
  std::string path;  // Host's canonical, pinned local regular file. Never an app parameter.
};
enum class ReaderWake : uint8_t { SilentReader = 1, DeepSleep };
struct ReaderTicket {
  // V1: version, wake, 0=reopen / 1..3=terminal outcome+1, percent+1, LE32 handle.
  std::array<uint8_t, 8> record{};
  std::array<uint8_t, 32> proof{};
};
static_assert(sizeof(ReaderTicket) == 40);

// Trusted system port, never an ELF/Lua ABI. Serialized on the host loop. No inline UI re-entry.
class ReaderAuthority {
 public:
  virtual Result foreground(ReaderCaller&) = 0;  // Exact live session, confirmed account and reader.open grant.
  // Validate picker grant or owner-private grant, including FAT aliases, WeRead/system exclusions,
  // regular file identity/type and cache safety. Suspend LOGICAL session, not its Activity/VM pointer.
  // Pin the same object until release (including destruction of the old Activity). Error retains nothing.
  virtual Result suspend(ReaderKey, ReaderBook&) = 0;
  virtual Result revalidate(ReaderKey, ReaderBook&) = 0;
  virtual void requestResume(ReaderKey) = 0;  // Schedule only the suspended logical session; no fallback by name.
  virtual void release(ReaderKey) = 0;        // Drop pin, suspension and outstanding recovery authorization.

  // Issue a device-bound one-use authorization for EXACT record + key, invalidating prior tickets.
  // redeem must verify all record bytes, expected wake, confirmed account, installation generation,
  // suspension and live grant, durably burn before success, and reconstruct the SAME logical session/ref.
  // A signature without a trusted anti-replay store is NOT sufficient (the SD is removable/rollbackable).
  virtual Result issue(ReaderKey, const std::array<uint8_t, 8>& record, std::array<uint8_t, 32>& proof) = 0;
  virtual Result redeem(const ReaderTicket&, ReaderWake, ReaderKey&) = 0;
  virtual void invalidateTicket(ReaderKey) = 0;
 protected:
  ~ReaderAuthority() = default;
};

class ReaderTicketCard {
 public:
  virtual Result save(const ReaderTicket&) = 0;
  virtual Result take(ReaderTicket&) = 0;  // Exact length; remove before exposing bytes, never promote .tmp.
 protected:
  ~ReaderTicketCard() = default;
};

class ReaderNavigation final : private ReaderHost {
 public:
  ReaderNavigation();  // System SD ticket store.
  explicit ReaderNavigation(ReaderTicketCard& card) : card_(card), service_(*this) {}
  bool attach(ReaderAuthority& authority);  // Once, system lifetime. Unbound production default is unavailable.
  Result open(ReaderRef ref, ReaderHandle& handle);
  // Only call after reserving event space in the foreground queue; no poll of arbitrary callers' results.
  Result takeReturn(ReaderHandle handle, ReaderReturn& out);
  Result discard(ReaderCaller caller);  // Session death/revocation; also close its reader on the UI loop.

  bool active() const { return service_.phase_ != ReaderService::Phase::Idle; }
  ReaderCaller suspendedCaller() const { return service_.caller_; }  // Trusted lifecycle teardown only.
  bool queued() const;
  Result claim(ReaderKey&, ReaderBook&);
  Result beforeLoad(ReaderKey, const std::string& path, ReaderSource);
  void notePosition(ReaderKey key, int percent);
  int checkpointPercent() const { return service_.percent_; }
  Result finish(ReaderKey, ReaderOutcome, int percent, bool resume);
  void dispatchResume();  // After exiting the reader, outside RenderLock.
  Result park(ReaderWake);
  Result restore(ReaderWake);  // Boot only, fresh service, prior to accepting new requests.
 private:
  Result queueOpen(ReaderCaller, ReaderRef, ReaderHandle) override;
  ReaderKey key() const { return {service_.caller_, ref_, service_.lastHandle_}; }
  ReaderTicketCard& card_;
  ReaderService service_;
  ReaderAuthority* authority_ = nullptr;
  ReaderRef ref_{};
  bool resume_ = false;
  bool parked_ = false;  // Frozen until reset; still revocable if reset is suppressed.
};

ReaderNavigation& systemReader();  // Firmware SD adapter; does not install an authority.
}  // namespace bobo::svc
