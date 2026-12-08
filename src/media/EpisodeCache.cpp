#include "EpisodeCache.h"

#include <CryptoPsa.h>
#include <SdPaths.h>
#include <bobo/kv.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <utility>

#include "RadioWire.h"
#include "network/BoBoCloud.h"

namespace media::podcast {
namespace wire = media::radio::detail;
namespace {
constexpr unsigned kBusy = 1, kRevoked = 2, kSlots = 8;
std::atomic<unsigned> gate{0};
constexpr char kDir[] = BOBO_SD_DATA_DIR "/episodes";
static_assert(sizeof(kDir) + 12 < sizeof(VerifiedEpisode::path));
void path(char (&out)[64], unsigned slot, bool staging) {
  snprintf(out, sizeof(out), "%s/e%u.%s", kDir, slot, staging ? "part" : "mp3");
}
// Versioned, bounded keys in the namespace cleared by firmware FactoryReset. Never erase/open
// another subsystem's key. NVS blob replacement (one key) is the only publication point.
struct Nvs {
  bobo::storage::kv::Handle h = 0;
  bool opened = false;
  bobo::storage::kv::Err open(bobo::storage::kv::Mode mode) {
    auto rc = bobo::storage::kv::open("bobo", mode, &h);
    opened = rc == bobo::storage::kv::kOk;
    return rc;
  }
  ~Nvs() { if (opened) bobo::storage::kv::close(h); }
};
void key(char (&s)[12], unsigned i) { snprintf(s, sizeof(s), "ep1r%u", i); }
bool episodeId(const std::string& id) {
  return id.size() == 72 && !id.compare(0, 8, "episode.") &&
         id.find_first_not_of("0123456789abcdef", 8) == std::string::npos;
}
}  // namespace

void revokeEpisodeIO() { gate.fetch_or(kRevoked); }
bool episodeCardIdle() { return gate.load() == kRevoked; }

namespace cache {
static_assert(sizeof(Receipt) == 72); // 2 digests, 2 little-endian uint32s on both targets
CardUse::CardUse() {
  unsigned state = 0;
  result = gate.compare_exchange_strong(state, kBusy) ? Result::Ok : state & kRevoked ? Result::Denied : Result::Busy;
}
CardUse::~CardUse() { if (result == Result::Ok) gate.fetch_and(~kBusy); }
Result Job::check(bool identity) const {
  if (cancelled.load() || (gate.load() & kRevoked) || !generation || generation != bobocloud::accountGeneration())
    return Result::Denied;
  if (wire::clockMs() - started >= 240000) return Result::Io;
  if (identity) {
    // status() is a local snapshot, NOT a check-in. A cached NVS id without live confirmation
    // must not grant access (even on an intact card copied from this very device).
    const auto state = bobocloud::status();
    if (!state.registered || !state.bound || !state.lastCheckinOk || state.ownerId.empty() ||
        account.compare(0, 3, "id:") || account.compare(3, std::string::npos, state.ownerId) ||
        generation != bobocloud::accountGeneration() || cancelled.load() || (gate.load() & kRevoked)) return Result::Denied;
  }
  return Result::Ok;
}
Result lookup(const Job& job, const std::string& id, Index& index) {
  index = {};
  if (!episodeId(id)) return Result::Invalid;
  auto rc = job.check(true);
  if (rc != Result::Ok) return rc;
  // id is exactly 72 bytes, so concatenation of account and id is unambiguous. Neither is a path.
  crypto::Sha256 sha;
  Digest binding;
  if (!sha.update(job.account.data(), job.account.size()) || !sha.update(id.data(), id.size()) ||
      !sha.finish(binding.data())) return Result::Io;
  index.receipt.binding = binding;
  Nvs nvs;
  const auto err = nvs.open(bobo::storage::kv::ReadOnly);
  if (err == bobo::storage::kv::kNotFound) { index.key = 0; return Result::Ok; }
  if (err != bobo::storage::kv::kOk) return Result::Io;
  for (unsigned i = 0; i < kSlots; ++i) {
    char name[12];
    key(name, i);
    Receipt r;
    size_t n = sizeof(r);
    const auto e = bobo::storage::kv::get_blob(nvs.h, name, &r, &n);
    if (e == bobo::storage::kv::kNotFound) {
      if (index.key < 0) index.key = int(i);
      continue;
    }
    if (e != bobo::storage::kv::kOk || n != sizeof(r) || !r.bytes || r.bytes > kFileLimit || r.slot >= kSlots ||
        (index.reserved & (1u << r.slot))) return Result::Io;
    if (r.bytes > kTotalLimit - index.committedBytes) return Result::Io;
    index.committedBytes += r.bytes;
    index.reserved |= 1u << r.slot;
    if (r.binding == binding) {
      if (index.found) return Result::Io;
      index.found = true;
      index.key = int(i);
      index.receipt = r;
    }
  }
  return Result::Ok;
}
namespace {
Result hashFile(const Job& job, bobo::storage::File& f, uint32_t size, const Digest& expected, uint8_t* scratch) {
  if (!f || f.isDirectory() || f.fileSize64() != size) return Result::Invalid;
  crypto::Sha256 sha;
  for (uint32_t left = size; left;) {
    auto rc = job.check();
    if (rc != Result::Ok) return rc;
    const auto n = std::min<size_t>(kChunk, left);
    if (f.read(scratch, n) != int(n) || !sha.update(scratch, n)) return Result::Io;
    left -= n;
  }
  Digest got;
  if (!sha.finish(got.data())) return Result::Io;
  if (got != expected || f.fileSize64() != size) return Result::Invalid;
  if (!f.seekSet(0)) return Result::Io;
  return job.check(true);
}
}  // namespace
Result verify(const Job& job, const Index& index, uint8_t* scratch, bobo::storage::File* opened, VerifiedEpisode& out) {
  if (!index.found) return Result::NotFound;
  const auto& r = index.receipt;
  VerifiedEpisode v;
  path(v.path, r.slot, false);
  if (!bobo::storage::ready()) return Result::NotReady;
  if (!bobo::storage::exists(v.path)) return Result::NotFound;
  auto f = bobo::storage::open(v.path, O_RDONLY);
  if (!f) return Result::Io;
  auto rc = hashFile(job, f, r.bytes, r.hash, scratch);
  if (rc != Result::Ok) return rc;
  v.bytes = r.bytes;
  v.sha256 = r.hash;
  if (opened) *opened = std::move(f);
  out = v;
  return Result::Ok;
}

Candidate::~Candidate() {
  // Never recover/adopt a stale .part. Only an exclusive create in THIS operation sets created_.
  if (created_) {
    if (file_) file_.close();
    bobo::storage::remove(temp_);
  }
}
Result Candidate::begin(const Job& job, const Index& index, uint32_t bytes) {
  const auto retained = index.committedBytes - (index.found ? index.receipt.bytes : 0);
  if (!bytes || bytes > kFileLimit || index.key < 0 || bytes > kTotalLimit - retained) return Result::NoSpace;
  if (!bobo::storage::ready()) return Result::NotReady;
  if (!bobo::storage::ensureDirectoryExists(kDir)) return Result::Io;
  uint32_t total = bytes;
  // This receipt may reuse its own ABSENT slot on a replacement card. Either a final file
  // or a leftover temp marks it occupied below; every other receipt stays reserved even if absent.
  unsigned occupied = index.reserved & ~(index.found ? (1u << index.receipt.slot) : 0u);
  for (unsigned i = 0; i < kSlots; ++i) {
    for (bool staging : {false, true}) {
      auto rc = job.check();
      if (rc != Result::Ok) return rc;
      char p[64];
      path(p, i, staging);
      if (!bobo::storage::exists(p)) continue;
      occupied |= 1u << i;
      auto f = bobo::storage::open(p, O_RDONLY);
      if (!f) return Result::Io;
      if (f.isDirectory()) continue; // name collision, never traverse or remove it
      const auto n = f.fileSize64();
      if (n > kTotalLimit - total) return Result::NoSpace;
      total += uint32_t(n);
    }
  }
  if (bobo::storage::freeBytes() < bytes + (1u << 20)) return Result::NoSpace;
  for (; slot_ < kSlots; ++slot_) {
    if (occupied & (1u << slot_)) continue;
    path(temp_, slot_, true);
    path(final_, slot_, false);
    auto rc = job.check(true);
    if (rc != Result::Ok) return rc;
    file_ = bobo::storage::open(temp_, O_CREAT | O_EXCL | O_WRONLY); // never truncate/append to a pre-existing file
    if (!file_) return Result::Io;
    created_ = true;
    size_ = bytes;
    return Result::Ok;
  }
  return Result::NoSpace;
}
Result Candidate::append(const uint8_t* p, size_t n) {
  if (!created_ || n > size_ - written_) return Result::Invalid;
  if (file_.write(p, n) != n) return Result::Io; // includes ENOSPC after a stale free-space estimate
  written_ += n;
  return Result::Ok;
}
Result Candidate::publish(const Job& job, const Index& index, const Digest& digest, uint8_t* scratch) {
  if (!created_ || written_ != size_ || !file_.close()) return Result::Io;
  {
    auto f = bobo::storage::open(temp_, O_RDONLY);
    auto rc = hashFile(job, f, size_, digest, scratch);
    if (rc != Result::Ok) return rc;
    // Rename the verified HANDLE (SdFat exclusive destination, NOT replaceFile); do not look
    // the source up again. A power cut here can leave a charged but non-authoritative orphan.
    if (!f.rename(final_)) return Result::Io;
    created_ = false;
    if (!f.close()) return Result::Io;
  }
  Nvs nvs;
  if (nvs.open(bobo::storage::kv::ReadWrite) != bobo::storage::kv::kOk) return Result::Io;
  char name[12];
  key(name, index.key);
  const Receipt r{index.receipt.binding, digest, size_, slot_};
  auto rc = job.check(true);
  if (rc != Result::Ok) return rc;
  // Linearization: once admitted to this single-key NVS update, do not roll back by path even if
  // the caller cancels, the account changes or the commit result is uncertain. The immutable old
  // file still exists and either receipt can authorize ONLY its exact account/id/bytes.
  auto e = bobo::storage::kv::set_blob(nvs.h, name, &r, sizeof(r));
  if (e == bobo::storage::kv::kOk) e = bobo::storage::kv::commit(nvs.h);
  if (e == bobo::storage::kv::kNoSpace) return Result::NoSpace;
  return e == bobo::storage::kv::kOk ? job.check(true) : Result::Io;
}
}  // namespace cache

namespace {
using namespace cache;
Result offline(const std::string& account, const std::string& id, uint32_t generation,
               const std::atomic<bool>& cancelled, bobo::storage::File* opened, VerifiedEpisode& out) {
  out = {};
  if (opened && *opened) return Result::Invalid;
  Job job{account, generation, cancelled, wire::clockMs()};
  CardUse card;
  if (card.result != Result::Ok) return card.result;
  Index index;
  auto rc = lookup(job, id, index);
  if (rc != Result::Ok || !index.found) return rc == Result::Ok ? Result::NotFound : rc;
  std::unique_ptr<void, decltype(&wire::deallocate)> buf(wire::allocate(kChunk), wire::deallocate);
  if (!buf) return Result::NoSpace;
  return verify(job, index, static_cast<uint8_t*>(buf.get()), opened, out);
}
}  // namespace
bobo::svc::Result verifyCachedEpisode(const std::string& account, const std::string& id, uint32_t generation,
                                      const std::atomic<bool>& cancelled, VerifiedEpisode& out) {
  return offline(account, id, generation, cancelled, nullptr, out);
}
bobo::svc::Result openVerifiedEpisode(const std::string& account, const std::string& id, uint32_t generation,
                                      const std::atomic<bool>& cancelled, bobo::storage::File& file, VerifiedEpisode& out) {
  return offline(account, id, generation, cancelled, &file, out);
}
}  // namespace media::podcast
