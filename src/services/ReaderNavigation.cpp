#include "ReaderNavigation.h"

#include <algorithm>
#include <string_view>

namespace bobo::svc {
namespace {
bool equalFold(std::string_view a, std::string_view b) {
  return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
    return (x >= 'A' && x <= 'Z' ? x + ('a' - 'A') : x) == y;
  });
}

// Scope/identity checks belong to the grant authority, NOT to a filename prefix. This is a
// second format/route fence: the ordinary reader must not interpret a grant as an image folder,
// URL, or a route to the WeRead private reader. No symlink/8.3/alias resolution here.
Result supported(const ReaderBook& book) {
  const std::string_view p = book.path;
  if (p.empty() || p.size() > 512 || p[0] != '/' || p.find_first_of("\\:") != p.npos ||
      p.find_first_of("*?\"<>|") != p.npos ||
      std::any_of(p.begin(), p.end(), [](unsigned char c) { return c < 32 || c == 127; })) return Result::Denied;
  for (size_t i = 1; i <= p.size();) {
    const auto end = p.find('/', i);
    const auto part = p.substr(i, end - i);
    if (part.empty() || part == "." || part.back() == '.' || part.back() == ' ' || equalFold(part, "weread"))
      return Result::Denied;
    if (book.source == ReaderSource::PublicPicker && (part[0] == '.' || (i == 1 && equalFold(part, "apps"))))
      return Result::Denied;
    if (end == p.npos) break;
    i = end + 1;
  }
  const auto dot = p.find_last_of('.');
  if (dot == p.npos) return Result::Unsupported;
  const auto ext = p.substr(dot);
  if (book.source != ReaderSource::AppPrivate && book.source != ReaderSource::PublicPicker) return Result::Denied;
  if (equalFold(ext, ".cbz")) return Result::Ok;
  // EPUB/TXT layout and bookmark caches are still shared; never downgrade private content to a picker grant.
  if (book.source == ReaderSource::PublicPicker && (equalFold(ext, ".epub") || equalFold(ext, ".txt") ||
                                                   equalFold(ext, ".md"))) return Result::Ok;
  return Result::Unsupported;
}

bool hasProof(const ReaderTicket& t) {
  return std::any_of(t.proof.begin(), t.proof.end(), [](uint8_t b) { return b != 0; });
}
bool validWake(ReaderWake reason) { return reason == ReaderWake::DeepSleep || reason == ReaderWake::SilentReader; }
}  // namespace

bool ReaderNavigation::attach(ReaderAuthority& authority) {
  if (authority_) return false;
  authority_ = &authority;
  return true;
}

Result ReaderNavigation::open(ReaderRef ref, ReaderHandle& handle) {
  handle = 0;
  if (!authority_) return Result::Unsupported;
  if (parked_) return Result::NotReady;
  ReaderCaller caller{};
  const auto rc = authority_->foreground(caller);
  return rc == Result::Ok ? service_.request(caller, ref, handle) : rc;
}
Result ReaderNavigation::queueOpen(ReaderCaller caller, ReaderRef ref, ReaderHandle handle) {
  const ReaderKey k{caller, ref, handle};
  ReaderBook book;
  Result rc = authority_->suspend(k, book);
  if (rc != Result::Ok) return rc;
  rc = supported(book);
  if (rc != Result::Ok) authority_->release(k);
  else ref_ = ref;
  return rc;
}

bool ReaderNavigation::queued() const { return !parked_ && service_.phase_ == ReaderService::Phase::Queued; }
Result ReaderNavigation::claim(ReaderKey& k, ReaderBook& book) {
  k = {};
  book = {};
  if (!queued()) return Result::NotReady;
  const ReaderKey pending = key();
  auto rc = authority_->revalidate(pending, book);
  if (rc == Result::Ok) rc = supported(book);
  if (rc != Result::Ok) {
    book = {};
    finish(pending, ReaderOutcome::Failed, -1, true);
    return rc;
  }
  rc = service_.begin(pending.caller, pending.handle);
  if (rc == Result::Ok) k = pending;
  return rc;
}
Result ReaderNavigation::beforeLoad(ReaderKey k, const std::string& path, ReaderSource source) {
  if (parked_ || service_.match(k.caller, k.handle) != Result::Ok || k.ref.token != ref_.token ||
      service_.phase_ != ReaderService::Phase::Reading) return Result::NotFound;
  ReaderBook pinned;
  const auto rc = authority_->revalidate(k, pinned);
  if (rc != Result::Ok) return rc;
  return path == pinned.path && source == pinned.source ? supported(pinned) : Result::Denied;
}
void ReaderNavigation::notePosition(ReaderKey k, int percent) {
  if (!parked_ && k.ref.token == ref_.token) service_.progress(k.caller, k.handle, percent);
}
Result ReaderNavigation::finish(ReaderKey k, ReaderOutcome outcome, int percent, bool resume) {
  if (parked_ || k.ref.token != ref_.token) return Result::NotFound;
  if (percent >= 0 && percent <= 100) service_.progress(k.caller, k.handle, percent);
  const auto rc = service_.finish(k.caller, k.handle, outcome);
  if (rc == Result::Ok) resume_ = resume;
  return rc;
}
void ReaderNavigation::dispatchResume() {
  if (!resume_) return;
  resume_ = false;
  authority_->requestResume(key());
}
Result ReaderNavigation::takeReturn(ReaderHandle handle, ReaderReturn& out) {
  out = {};
  if (!authority_) return Result::Unsupported;
  if (parked_) return Result::NotReady;
  ReaderCaller caller{};
  auto rc = authority_->foreground(caller);
  if (rc != Result::Ok) return rc;
  const ReaderKey k = key();
  rc = service_.takeReturn(caller, handle, out);
  if (rc == Result::Ok) {
    resume_ = parked_ = false;
    authority_->release(k);
  }
  return rc;
}
Result ReaderNavigation::discard(ReaderCaller caller) {
  const ReaderKey k = key();
  const auto rc = service_.discardSession(caller);
  if (rc == Result::Ok) {
    resume_ = parked_ = false;
    authority_->release(k);
  }
  return rc;
}

Result ReaderNavigation::park(ReaderWake wake) {
  if (!validWake(wake)) return Result::Invalid;
  if (service_.phase_ == ReaderService::Phase::Idle) return Result::NotFound;
  const auto k = key();
  ReaderTicket t;
  t.record[0] = 1;
  t.record[1] = static_cast<uint8_t>(wake);
  if (service_.phase_ == ReaderService::Phase::Returned) t.record[2] = 1 + static_cast<uint8_t>(service_.outcome_);
  t.record[3] = static_cast<uint8_t>(service_.percent_ + 1);
  for (unsigned i = 0; i < 4; ++i) t.record[4+i] = static_cast<uint8_t>(k.handle >> (8*i));
  auto rc = authority_->issue(k, t.record, t.proof);
  if (rc == Result::Ok) rc = hasProof(t) ? card_.save(t) : Result::Denied;
  if (rc != Result::Ok) {
    authority_->invalidateTicket(k);  // Includes uncertain writes. A copied card must not restore this grant.
    if (wake == ReaderWake::DeepSleep) discard(k.caller);  // Cannot veto sleep. No return to a replacement VM.
    return rc;
  }
  resume_ = false;
  parked_ = true;
  return Result::Ok;
}
Result ReaderNavigation::restore(ReaderWake wake) {
  if (!validWake(wake)) return Result::Invalid;
  if (!authority_) return Result::Unsupported;
  if (service_.lastHandle_ != 0) return Result::Busy;  // Boot hook only; never replace a live or consumed slot.
  ReaderTicket t;
  auto rc = card_.take(t);
  if (rc != Result::Ok) return rc;
  ReaderHandle h = 0;
  for (unsigned i = 0; i < 4; ++i) h |= uint32_t(t.record[4+i]) << (8*i);
  if (t.record[0] != 1 || t.record[1] != static_cast<uint8_t>(wake) || t.record[2] > 3 || t.record[3] > 101 ||
      h == 0 || h > INT32_MAX || !hasProof(t)) return Result::Denied;
  ReaderKey k{};
  rc = authority_->redeem(t, wake, k);
  if (rc != Result::Ok) return rc;
  if (!k.caller.owner || !k.caller.session || !k.ref.token || k.handle != h) {
    authority_->release(k);
    return Result::Denied;
  }
  ref_ = k.ref;
  service_.caller_ = k.caller;
  service_.lastHandle_ = h;
  service_.percent_ = static_cast<int>(t.record[3]) - 1;
  resume_ = t.record[2] != 0;
  service_.phase_ = resume_ ? ReaderService::Phase::Returned : ReaderService::Phase::Queued;
  if (resume_) service_.outcome_ = static_cast<ReaderOutcome>(t.record[2] - 1);
  return Result::Ok;
}
}  // namespace bobo::svc
