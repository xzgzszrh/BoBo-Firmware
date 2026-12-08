#include "EpisodeDownload.h"

#include <CryptoPsa.h>
#include <bobo/os.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>

#include "EpisodeCache.h"
#include <bobo/net.h>
#include "RadioProtocol.h"
#include "RadioWire.h"
#include "media/ResolvedSource.h"
#include "network/BoBoCloud.h"

namespace media::podcast {
namespace {
using namespace cache;
namespace net = media::radio::detail;
using radio::Codec;
using radio::MediaRef;
std::mutex writer; // Never queue a stale click. No card/lifecycle hook takes this mutex.

// Strict elementary Layer III subset: one optional bounded ID3v2.3/4 header, then whole frames
// (VBR allowed). No playlists, free-format, arbitrary junk between frames or trailing tags.
// Validate incrementally across arbitrary HTTP read boundaries; no allocation from tag/frame sizes.
class Frames {
 public:
  bool push(const uint8_t* p, size_t n) {
    while (n) {
      if (skip_) {
        const auto m = std::min<size_t>(skip_, n);
        p += m; n -= m; skip_ -= m;
        continue;
      }
      head_[held_++] = *p++;
      --n;
      if (held_ < 4) continue;
      if (first_ && !memcmp(head_, "ID3", 3)) {
        if (held_ < 10) continue;
        if ((head_[3] != 3 && head_[3] != 4) || head_[4] == 255 || (head_[5] & 0x1f)) return false;
        for (unsigned i = 6; i < 10; ++i) {
          if (head_[i] & 0x80) return false;
          skip_ = (skip_ << 7) | head_[i];
        }
        if (skip_ > (256u << 10)) return false;
      } else {
        const auto bytes = net::frameLength(Codec::Mp3, head_);
        if (bytes < 4 || (head_[3] & 3) == 2) return false;
        const auto profile = (head_[1] & 0x18) | (head_[2] & 0x0c) >> 2;
        if (frames_ && profile != profile_) return false;
        profile_ = profile;
        skip_ = bytes - 4;
        ++frames_;
      }
      held_ = 0;
      first_ = false;
    }
    return true;
  }
  bool complete() const { return !held_ && !skip_ && frames_ >= 2; }
 private:
  uint8_t head_[10]{};
  unsigned held_ = 0, frames_ = 0;
  size_t skip_ = 0;
  int profile_ = -1;
  bool first_ = true;
};

// These buffers exceed the normal worker stack. Single bounded allocation, SPIRAM only.
struct Buffers {
  sources::FixedResolved source;
  char headers[4096], request[896];
  uint8_t input[kChunk], page[kChunk];
};
struct Socket : net::Wire { ~Socket() { close(); } };
class Admission final : public radio::SystemOutput {
 public:
  explicit Admission(const Job& job) : job_(job) {}
  Result permit(uint32_t generation, MediaRef ref) override {
    return ref == 1 && job_.generation == generation ? job_.check(true) : Result::Denied;
  }
  Result pcm(uint32_t, unsigned, const int16_t*, size_t, size_t&) override { return Result::Unsupported; }
 private:
  const Job& job_;
};
Result get(const Job& job, const sources::FixedResolved& src, Socket& socket, Buffers& buf) {
  // Local correlation id for this one Wire/admission pair, not a playback/ELF grant. DNS name
  // comes from the trusted resolver's separate policy; never extract allowedHost from the URL.
  net::View host, path;
  auto rc = net::endpoint({bobo::svc::MediaKind::Https, src.url, src.host, 1}, host, path);
  if (rc != Result::Ok) return rc;
  const int n = snprintf(buf.request, sizeof(buf.request),
                         "GET %.*s HTTP/1.1\r\nHost: %s\r\nAccept: audio/mpeg\r\nConnection: close\r\n\r\n",
                         int(path.size()), path.data(), src.host);
  if (n <= 0 || size_t(n) >= sizeof(buf.request)) return Result::Invalid;
  for (;;) {
    rc = job.check();
    if (rc != Result::Ok) return rc;
    rc = socket.open(src.host);
    if (rc != Result::Busy) break;
    bobo::os::sleep_ticks(1);
  }
  if (rc != Result::Ok) return rc;
  Admission admission(job);
  return socket.send(buf.request, size_t(n), admission, job.generation, 1);
}

// Wire is nonblocking after the handshake. Revoke/cancel is polled on every WANT_READ tick;
// never call DNS, connect, Wi-Fi wait or a resolver after acquiring the candidate's card scope.
Result receive(const Job& job, Socket& s, Buffers& buf, size_t& n, uint32_t since, uint32_t limit) {
  for (;;) {
    auto rc = job.check();
    if (rc != Result::Ok) return rc;
    if (net::clockMs() - since >= limit) return Result::Io;
    rc = s.read(buf.input, sizeof(buf.input), n);
    if (rc != Result::Busy) return rc;
    bobo::os::sleep_ticks(1);
  }
}
Result download(const Job& job, const Index& index, Socket& s, Buffers& buf) {
  size_t h = 0, n = 0, at = 0;
  const auto start = net::clockMs();
  do {
    auto rc = receive(job, s, buf, n, start, 6000);
    if (rc != Result::Ok || !n) return rc == Result::Ok ? Result::Io : rc;
    for (at = 0; at < n;) {
      if (h == sizeof(buf.headers)) return Result::Invalid;
      buf.headers[h++] = char(buf.input[at++]);
      if (h >= 4 && !memcmp(buf.headers + h - 4, "\r\n\r\n", 4)) break;
    }
  } while (h < 4 || memcmp(buf.headers + h - 4, "\r\n\r\n", 4));
  uint64_t length;
  auto rc = net::response({buf.headers, h}, Codec::Mp3, length);
  if (rc != Result::Ok) return rc;
  if (length == UINT64_MAX) return Result::Invalid;
  if (!length || length > kFileLimit) return Result::NoSpace;
  uint32_t left = uint32_t(length);
  CardUse card;
  if (card.result != Result::Ok) return card.result;
  Candidate tmp;
  rc = tmp.begin(job, index, left);
  if (rc != Result::Ok) return rc;
  Frames frames;
  crypto::Sha256 sha;
  size_t used = 0;
  for (;;) {
    const uint8_t* p = buf.input + at;
    size_t bytes = n - at;
    if (bytes > left) return Result::Invalid;
    if (bytes && (!frames.push(p, bytes) || !sha.update(p, bytes))) return Result::Invalid;
    left -= bytes;
    while (bytes) {
      const auto take = std::min(bytes, sizeof(buf.page) - used);
      memcpy(buf.page + used, p, take);
      used += take; p += take; bytes -= take;
      if (used == sizeof(buf.page)) {
        rc = job.check();
        if (rc != Result::Ok) return rc;
        rc = tmp.append(buf.page, used);
        if (rc != Result::Ok) return rc;
        used = 0;
      }
    }
    if (!left) break;  // HTTP message is framed by its mandatory, unique Content-Length.
    rc = receive(job, s, buf, n, net::clockMs(), 8000);
    if (rc != Result::Ok || !n) return rc == Result::Ok ? Result::Io : rc;
    at = 0;
  }
  if (!frames.complete()) return Result::Unsupported;
  // We requested Connection: close. Reject surplus bytes even in a later TLS record, or a
  // peer that never ends the response, rather than publishing a convenient prefix of a file.
  rc = receive(job, s, buf, n, net::clockMs(), 8000);
  if (rc != Result::Ok || n) return rc == Result::Ok ? Result::Invalid : rc;
  Digest digest;
  if (!sha.finish(digest.data())) return Result::Io;
  rc = job.check(true);
  if (rc == Result::Ok && used) rc = tmp.append(buf.page, used);
  return rc == Result::Ok ? tmp.publish(job, index, digest, buf.page) : rc;
}
}  // namespace

bobo::svc::Result downloadEpisode(const std::string& id, uint32_t generation, const std::atomic<bool>& cancelled) {
  std::unique_lock<std::mutex> lock(writer, std::try_to_lock);
  if (!lock) return Result::Busy;
  const auto account = bobocloud::accountKey();
  Job job{account, generation, cancelled, net::clockMs()};
  Index index;
  auto rc = lookup(job, id, index);
  if (rc != Result::Ok) return rc;
  if (index.key < 0) return Result::NoSpace;
  std::unique_ptr<void, decltype(&net::deallocate)> mem(net::allocate(sizeof(Buffers)), net::deallocate);
  if (!mem) return Result::NoSpace;
  auto& buf = *new (mem.get()) Buffers;
  if (index.found) {
    CardUse card;
    if (card.result != Result::Ok) return card.result;
    VerifiedEpisode existing;
    rc = verify(job, index, buf.page, nullptr, existing);
    // A verified hit is idempotent and offline. Repair a missing/corrupt copy only into a NEW
    // slot. Read/crypto errors, logout etc. must not initiate a repair.
    if (rc != Result::NotFound && rc != Result::Invalid) return rc;
  }
  if ((rc = job.check(true)) != Result::Ok) return rc;
  bobo::net::Lease wifi(true, true);
  if (!wifi.wait(8000, &cancelled)) return cancelled.load() ? Result::Denied : Result::Io;
  if ((rc = job.check(true)) != Result::Ok) return rc;
  if ((rc = sources::resolve(id, generation, buf.source)) != Result::Ok) return rc;
  if ((rc = job.check(true)) != Result::Ok) return rc;
  Socket s;
  rc = get(job, buf.source, s, buf);
  return rc == Result::Ok ? download(job, index, s, buf) : rc;
}
}  // namespace media::podcast
