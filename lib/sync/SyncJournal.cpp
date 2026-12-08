#include "SyncJournal.h"

#include <string.h>

namespace bobosync {
namespace {
bool digit(char c) { return c >= '0' && c <= '9'; }
bool lower(char c) { return c >= 'a' && c <= 'z'; }
bool uuid(const char* s, bool v4) {
  if (!s || strlen(s) != 36) return false;
  for (unsigned i = 0; i < 36; ++i) {
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (s[i] != '-') return false;
    } else if (!digit(s[i]) && !(s[i] >= 'a' && s[i] <= 'f'))
      return false;
  }
  return !v4 || (s[14] == '4' && strchr("89ab", s[19]));
}
bool key(const char* s) {
  if (!s || !(lower(*s) || digit(*s)) || strlen(s) > 96) return false;
  for (; *s; ++s)
    if (!lower(*s) && !digit(*s) && !strchr("_.-", *s)) return false;
  return true;
}
bool fields(const Op& op, bool incoming) {
  if (!key(op.ns) || !key(op.key) || !op.kind) return false;
  // Reserved for versioned/transactional bridges, not transportable as small KV.
  if (!strcmp(op.ns, "agent.memory") || !strcmp(op.ns, "planner.note") || !strcmp(op.ns, "planner.item")) return false;
  if (strcmp(op.kind, "del") == 0) return !op.json;
  if (!op.json || !*op.json || strlen(op.json) > ValueLimit) return false;
  if (strcmp(op.kind, "put") == 0) return true;  // full JSON/schema validation belongs to Policy
  if (incoming || strcmp(op.kind, "inc") || *op.json == '0') return false;
  for (const char* p = op.json; *p; ++p)
    if (!digit(*p)) return false;
  return true;
}
// Wire type stays a decimal string; the service allocates consecutive per-owner cursors 1..100000.
int cursorNumber(const char* s) {
  if (!s || !*s || (*s == '0' && s[1])) return -1;
  int n = 0;
  for (; *s; ++s) {
    if (!digit(*s)) return -1;
    n = 10 * n + (*s - '0');
    if (n > 100000) return -1;
  }
  return n;
}
uint32_t crc(const char* p, size_t n) {
  uint32_t c = ~uint32_t(0);
  while (n--) {
    c ^= static_cast<unsigned char>(*p++);
    for (unsigned i = 0; i < 8; ++i) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u)));
  }
  return ~c;
}
void store32(char* p, uint32_t x) {
  for (unsigned i = 0; i < 4; ++i, x >>= 8) p[i] = static_cast<char>(x);
}
uint32_t load32(const char* p) {
  uint32_t x = 0;
  for (unsigned i = 0; i < 4; ++i) x |= uint32_t(static_cast<unsigned char>(p[i])) << (i * 8);
  return x;
}
// BSJ1 | LE head,used | owner[37] | decimal cursor[65] | LE crc32. No native struct layout.
constexpr size_t MetaSize = JournalMetaBytes;
static_assert(MetaSize == 4 + 8 + 37 + 65 + 4, "BSJ1 metadata");
class Writer {
 public:
  explicit Writer(Sink& out) : out_(out) {}
  bool text(const char* s) {
    const size_t n = strlen(s);
    if (n > RequestLimit - bytes_ || !out_.append(s, n)) return false;
    bytes_ += n;
    return true;
  }

 private:
  Sink& out_;
  size_t bytes_ = 0;
};
}  // namespace

Result Journal::invalidate(Result why) {
  owner_[0] = 0;
  push_ = pull_ = 0;
  return why;
}
Result Journal::save(uint32_t h, uint32_t u, const char* c) {
  char m[MetaSize] = {};
  memcpy(m, "BSJ1", 4);
  store32(m + 4, h);
  store32(m + 8, u);
  memcpy(m + 12, owner_, 37);
  strcpy(m + 49, c);
  store32(m + MetaSize - 4, crc(m, MetaSize - 4));
  if (!store_.replaceMeta(m, sizeof(m))) return invalidate(Result::Io);
  head_ = h;
  used_ = u;
  if (!u) memset(seen_, 0, sizeof(seen_));
  strcpy(cursor_, m + 49);
  return Result::Ok;
}
bool Journal::mark(const char* id) {
  const uint32_t bits = crc(id, 36);
  auto& bucket = seen_[bits & 255];
  const uint8_t mask = 1u << ((bits >> 8) & 7);
  const bool maybe = bucket & mask;
  bucket |= mask;
  return maybe;
}
Result Journal::bind(const char* owner) {
  invalidate(Result::Stale);
  memset(seen_, 0, sizeof(seen_));
  if (!uuid(owner, false)) return Result::Invalid;
  char m[MetaSize];
  const Result r = store_.open(owner, m, sizeof(m));
  strcpy(owner_, owner);
  epoch_ = ++serial_;
  if (r == Result::Empty) return save(0, 0, "0");
  if (r != Result::Ok) return invalidate(r);
  head_ = load32(m + 4);
  used_ = load32(m + 8);
  if (memcmp(m, "BSJ1", 4) || load32(m + MetaSize - 4) != crc(m, MetaSize - 4) || memcmp(m + 12, owner_, 37) ||
      head_ >= QueueLimit || used_ > QueueLimit || !memchr(m + 49, 0, 65) || cursorNumber(m + 49) < 0)
    return invalidate(Result::Corrupt);
  strcpy(cursor_, m + 49);
  // Bytes outside [head, head+used) were never committed (or already acked). Never salvage
  // a bad *committed* frame by dropping it or by scanning forward for an apparent new header.
  for (uint32_t at = 0, n; at < used_; at += n) {
    Op op;
    const Result rr = frame(at, op, n);
    if (rr != Result::Ok) return rr;
    mark(op.id);
  }
  return Result::Ok;
}
bool Journal::ring(bool write, uint32_t pos, char* data, size_t n) {
  pos %= QueueLimit;
  while (n) {
    const size_t piece = n < QueueLimit - pos ? n : QueueLimit - pos;
    if (!(write ? store_.writeAt(pos, data, piece) : store_.readAt(pos, data, piece))) return false;
    pos = 0;
    data += piece;
    n -= piece;
  }
  return true;
}
Result Journal::frame(uint32_t at, Op& out, uint32_t& bytes) {
  char hdr[8];
  if (used_ - at < sizeof(hdr)) return invalidate(Result::Corrupt);
  if (!ring(false, head_ + at, hdr, sizeof(hdr))) return invalidate(Result::Io);
  const uint32_t len = load32(hdr);
  if (len > sizeof(buf_) || len > used_ - at - sizeof(hdr)) return invalidate(Result::Corrupt);
  if (!ring(false, head_ + at + sizeof(hdr), buf_, len)) return invalidate(Result::Io);
  if (crc(buf_, len) != load32(hdr + 4)) return invalidate(Result::Corrupt);
  const char* f[5];
  const char* p = buf_;
  for (auto& field : f) {
    field = p;
    const void* end = memchr(p, 0, (buf_ + len) - p);
    if (!end) return invalidate(Result::Corrupt);
    p = static_cast<const char*>(end) + 1;
  }
  out = {f[0], f[1], f[2], f[3], *f[4] ? f[4] : nullptr};
  if (p != buf_ + len || !uuid(out.id, true) || !fields(out, false)) return invalidate(Result::Corrupt);
  bytes = len + sizeof(hdr);
  return Result::Ok;
}
Result Journal::enqueue(uint64_t s, const Op& op) {
  if (!s || s != session()) return Result::Stale;
  if (!uuid(op.id, true) || !fields(op, false) || !policy_.allow(owner_, op.ns, op.key, op.kind, op.json, false))
    return Result::Invalid;
  const bool maybe = mark(op.id);
  for (uint32_t at = 0, n; maybe && at < used_; at += n) {
    Op old;
    Result r = frame(at, old, n);
    if (r != Result::Ok) return r;
    if (!strcmp(old.id, op.id)) {
      if (strcmp(old.ns, op.ns) || strcmp(old.key, op.key) || strcmp(old.kind, op.kind) ||
          (op.json && strcmp(old.json, op.json)))
        return Result::Conflict;
      return Result::Ok;
    }
  }
  const char* f[] = {op.id, op.ns, op.key, op.kind, op.json ? op.json : ""};
  size_t len = 0;
  for (auto field : f) {
    const size_t n = strlen(field) + 1;
    memcpy(buf_ + len, field, n);
    len += n;
  }
  char hdr[8];
  if (len + sizeof(hdr) > QueueLimit - used_) return Result::Full;
  store32(hdr, len);
  store32(hdr + 4, crc(buf_, len));
  if (!ring(true, head_ + used_, hdr, sizeof(hdr)) || !ring(true, head_ + used_ + sizeof(hdr), buf_, len) ||
      !store_.flush())
    return invalidate(Result::Io);
  pull_ = 0;  // a new overlay makes a previously issued snapshot ticket unsafe
  return save(head_, used_ + sizeof(hdr) + len, cursor_);
}
Result Journal::preparePush(uint64_t s, Sink& body, uint64_t& ticket) {
  ticket = 0;
  if (!s || s != session()) return Result::Stale;
  push_ = 0;
  if (!used_) return Result::Empty;
  Writer w(body);
  if (!w.text("{\"account\":\"") || !w.text(owner_) || !w.text("\",\"ops\":[")) return Result::Io;
  uint32_t at = 0;
  size_t count = 0;
  while (count < PageLimit && at < used_) {
    Op op;
    uint32_t n;
    const Result r = frame(at, op, n);
    if (r != Result::Ok) return r;
    if (!policy_.allow(owner_, op.ns, op.key, op.kind, op.json, false)) return Result::Invalid;
    if ((count && !w.text(",")) || !w.text("{\"id\":\"") || !w.text(op.id) || !w.text("\",\"ns\":\"") ||
        !w.text(op.ns) || !w.text("\",\"key\":\"") || !w.text(op.key) || !w.text("\",\"kind\":\"") ||
        !w.text(op.kind) || !w.text("\"") || (op.json && (!w.text(",\"value\":") || !w.text(op.json))) || !w.text("}"))
      return Result::Io;
    at += n;
    ++count;
  }
  if (!w.text("]}")) return Result::Io;
  count_ = count;
  sent_ = at;
  ticket = push_ = ++serial_;
  return Result::Ok;
}
Result Journal::acceptAck(uint64_t ticket, const char* const* acked, size_t count) {
  if (!ticket || push_ != ticket) return Result::Stale;
  if (count != count_ || !acked) return Result::Invalid;
  uint32_t mask = 0;
  for (uint32_t at = 0, n; at < sent_; at += n) {
    Op op;
    Result r = frame(at, op, n);
    if (r != Result::Ok) return r;
    size_t i = 0;
    while (i < count && ((mask & (1u << i)) || !acked[i] || strcmp(acked[i], op.id))) ++i;
    if (i == count) return Result::Invalid;
    mask |= 1u << i;
  }
  if (mask != (1u << count) - 1) return Result::Invalid;
  push_ = 0;
  return save((head_ + sent_) % QueueLimit, used_ - sent_, cursor_);  // NOT a pull cursor
}
Result Journal::preparePull(uint64_t s, Sink& path, uint64_t& ticket) {
  ticket = 0;
  if (!s || s != session()) return Result::Stale;
  pull_ = 0;
  // Unknown push outcome + an absolute counter snapshot cannot safely be added to an inc overlay.
  if (used_) return Result::Conflict;
  Writer w(path);
  if (!w.text("/api/sync/v1/pull?account=") || !w.text(owner_) || !w.text("&since=") || !w.text(cursor_) ||
      !w.text("&limit=16"))
    return Result::Io;
  ticket = pull_ = ++serial_;
  return Result::Ok;
}
Result Journal::applyPull(uint64_t ticket, const Change* changes, size_t count, const char* next, bool more,
                          Projection& projection) {
  if (!ticket || ticket != pull_) return Result::Stale;
  if (count > PageLimit || (count && !changes) || cursorNumber(next) < 0 ||
      (more && (!count || cursorNumber(next) == 100000)))
    return Result::Invalid;
  const char* last = cursor_;
  for (size_t i = 0; i < count; ++i) {
    const Change& c = changes[i];
    Op op = {nullptr, c.ns, c.key, c.kind, c.json};
    if (cursorNumber(c.cursor) != cursorNumber(last) + 1 || !fields(op, true) ||
        !policy_.allow(owner_, c.ns, c.key, c.kind, c.json, true))
      return Result::Invalid;
    last = c.cursor;
  }
  if (strcmp(last, next)) return Result::Invalid;
  for (size_t i = 0; i < count; ++i) {
    if (!projection.storeSnapshot(owner_, changes[i])) return Result::Io;
  }
  pull_ = 0;
  return count ? save(head_, used_, next) : Result::Ok;
}

void Window::onCheckin(uint64_t s, uint64_t stamp, uint64_t now) {
  if (!s) {
    cancel();
    return;
  }
  if (stamp <= stamp_) return;
  if (session_ != s) {
    failures_ = skip_ = 0;
    notBefore_ = 0;
    session_ = s;
    blocked_ = false;
  } else if (stage_ == Pushing || stage_ == Pulling) {
    return;  // existing serialized request must finish or be cancelled first
  }
  stamp_ = stamp;
  cancel();
  if (skip_) {
    --skip_;
    return;
  }
  if (blocked_ || now < notBefore_) return;
  start_ = now;
  stage_ = Ready;
}
Step Window::take(uint64_t s, uint64_t now, bool ready, bool pending, uint32_t& remaining) {
  remaining = 0;
  if (!s || s != session_) {
    cancel();
    return Step::None;
  }
  if (stage_ != Ready && stage_ != AfterPush) return Step::None;
  const uint64_t elapsed = now - start_;
  if (elapsed >= DurationMs || (stage_ == AfterPush && pending)) {
    cancel();
    return Step::None;
  }
  if (!ready) return Step::None;
  remaining = DurationMs - static_cast<uint32_t>(elapsed);
  stage_ = pending ? Pushing : Pulling;
  return pending ? Step::Push : Step::Pull;
}
void Window::finish(uint64_t s, uint64_t stamp, Step step, Outcome outcome, uint64_t now, uint64_t retryAfterMs,
                    bool jitter) {
  if (s != session_ || stamp != stamp_ ||
      !((step == Step::Push && stage_ == Pushing) || (step == Step::Pull && stage_ == Pulling)))
    return;
  cancel();
  if (outcome == Outcome::Success) {
    failures_ = skip_ = 0;
    notBefore_ = 0;
    if (step == Step::Push && now - start_ < DurationMs) stage_ = AfterPush;
  } else if (outcome == Outcome::Transient || outcome == Outcome::RateLimited) {
    skip_ = (1u << failures_) + (jitter ? 1u : 0u);
    if (failures_ < 3) ++failures_;
    notBefore_ = retryAfterMs > UINT64_MAX - now ? UINT64_MAX : now + retryAfterMs;
  } else {
    blocked_ = true;
  }
}
}  // namespace bobosync
