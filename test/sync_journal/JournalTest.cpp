#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <vector>

#include "HostStore.h"

using namespace sync_test;
#define CHECK(expr)                                                \
  do {                                                             \
    if (!(expr)) {                                                 \
      std::cerr << __FILE__ << ':' << __LINE__ << ": " #expr "\n"; \
      std::exit(1);                                                \
    }                                                              \
  } while (0)
constexpr char A[] = "fda6528f-b0ca-4000-a000-00000000000a";
constexpr char B[] = "fda6528f-b0ca-4000-a000-00000000000b";
std::string id(unsigned n) {
  char s[37];
  snprintf(s, sizeof(s), "c2c8c768-40b5-471d-8ab2-%012x", n);
  return s;
}
struct PetPolicy : Policy {  // deliberately narrow test schemas; no production/default allow policy
  bool consent = true;
  bool allow(const char*, const char* ns, const char* key, const char* kind, const char* json, bool incoming) override {
    if (!consent) return false;
    if (!strcmp(ns, "pet.count")) {
      if (!json || strcmp(kind, incoming ? "put" : "inc")) return false;
      return strspn(json, "0123456789") == strlen(json);
    }
    if (!strcmp(ns, "app.sync-test")) return !strcmp(key, "slot") && !strcmp(kind, "del") && !json;
    if (strcmp(ns, "pet.profile") || strcmp(key, "name") || strcmp(kind, "put") || !json) return false;
    const size_t n = strlen(json);
    return n >= 2 && json[0] == '"' && strspn(json + 1, "abcdefghijklmnopqrstuvwxyz") == n - 2 && json[n - 1] == '"';
  }
};
struct Text : Sink {
  std::string s;
  bool append(const char* p, size_t n) override {
    s.append(p, n);
    return true;
  }
};
struct Snap : Projection {
  fs::path root;
  unsigned calls = 0, failAt = 0;
  explicit Snap(const fs::path& p) : root(p) {}
  bool storeSnapshot(const char* owner, const Change& c) override {
    if (++calls == failAt) return false;
    const fs::path d = root / owner / c.ns;
    fs::create_directories(d);
    const std::string val = c.json ? c.json : "TOMBSTONE";
    return replace(d / c.key, val.data(), val.size());
  }
};
struct Fixture {
  HostStore store;
  PetPolicy policy;
  Journal j;
  Snap snap;
  explicit Fixture(const fs::path& p) : store(p / "v1"), j(store, policy), snap(p / "base") { bind(A); }
  void bind(const char* owner) { CHECK(j.bind(owner) == Result::Ok); }
  uint64_t session() { return j.session(); }
  Result add(unsigned n, const char* value = "\"a\"") {
    std::string u = id(n);
    return j.enqueue(session(), {u.c_str(), "pet.profile", "name", "put", value});
  }
  std::string push(uint64_t& t) {
    Text b;
    CHECK(j.preparePush(session(), b, t) == Result::Ok && t);
    return b.s;
  }
  std::string pull(uint64_t& t) {
    Text b;
    CHECK(j.preparePull(session(), b, t) == Result::Ok && t);
    return b.s;
  }
  Result ack(uint64_t t, std::initializer_list<unsigned> ids) {
    std::vector<std::string> strings;
    for (auto n : ids) strings.push_back(id(n));
    std::vector<const char*> ptrs;
    for (auto& s : strings) ptrs.push_back(s.c_str());
    return j.acceptAck(t, ptrs.data(), ptrs.size());
  }
};
void wire(const fs::path& root) {
  Fixture f(root);
  uint64_t t, p;
  CHECK(!f.j.hasPending() && !strcmp(f.j.cursor(), "0"));
  CHECK(f.pull(p) == std::string("/api/sync/v1/pull?account=") + A + "&since=0&limit=16");
  const std::string uid = id(1);
  Op inc = {uid.c_str(), "pet.count", "water", "inc", "3"};
  CHECK(f.j.enqueue(f.session(), inc) == Result::Ok);
  CHECK(f.j.applyPull(p, nullptr, 0, "0", false, f.snap) == Result::Stale);
  const std::string delId = id(2);
  CHECK(f.j.enqueue(f.session(), {delId.c_str(), "app.sync-test", "slot", "del", nullptr}) == Result::Ok);
  const auto writes = f.store.writes;
  CHECK(f.j.enqueue(f.session(), inc) == Result::Ok && f.store.writes == writes);
  inc.json = "2";
  CHECK(f.j.enqueue(f.session(), inc) == Result::Conflict);
  const std::string expected = std::string("{\"account\":\"") + A + "\",\"ops\":[{\"id\":\"" + uid +
                               "\",\"ns\":\"pet.count\",\"key\":\"water\",\"kind\":\"inc\",\"value\":3},{\"id\":\"" +
                               delId + "\",\"ns\":\"app.sync-test\",\"key\":\"slot\",\"kind\":\"del\"}]}";
  CHECK(!strcmp(Journal::pushPath(), "/api/sync/v1/push"));
  CHECK(f.push(t) == expected);  // lose server response; restart using the real files
  f.bind(A);
  CHECK(f.ack(t, {1, 2}) == Result::Stale && f.push(t) == expected);
  Text out;
  CHECK(f.j.preparePull(f.session(), out, p) == Result::Conflict && !p);
  CHECK(f.ack(t, {1}) == Result::Invalid && f.ack(t, {1, 1}) == Result::Invalid && f.ack(t, {1, 3}) == Result::Invalid);
  CHECK(f.add(3) == Result::Ok);  // enqueue while ack is in flight; only the sent prefix can retire
  CHECK(f.ack(t, {2, 1}) == Result::Ok && f.ack(t, {2, 1}) == Result::Stale);
  CHECK(f.push(t).find(id(3)) != std::string::npos && f.ack(t, {3}) == Result::Ok);
  f.bind(A);
  CHECK(!strcmp(f.j.cursor(), "0") && !f.j.hasPending());
}
void restart(const fs::path& root) {
  std::string body;
  uint64_t ticket;
  {
    Fixture f(root);
    CHECK(f.add(55) == Result::Ok);
    body = f.push(ticket);
  }
  {
    Fixture f(root);
    CHECK(f.push(ticket) == body && f.ack(ticket, {55}) == Result::Ok);
    f.pull(ticket);
    Change c = {"1", "pet.count", "water", "put", "9"};
    CHECK(f.j.applyPull(ticket, &c, 1, "1", false, f.snap) == Result::Ok);
  }
  {
    Fixture f(root);
    CHECK(!f.j.hasPending() && !strcmp(f.j.cursor(), "1"));
  }
}
void recovery(const fs::path& root) {
  Fixture f(root);
  CHECK(f.add(1) == Result::Ok);
  for (auto fault : {HostStore::ShortPayload, HostStore::Flush, HostStore::OldMeta, HostStore::NewMeta}) {
    uint64_t t;
    f.store.fault = fault;
    CHECK(f.add(2) == Result::Io && !f.session());
    CHECK(f.j.cursor() == nullptr && f.add(2) == Result::Stale);
    f.bind(A);
    const auto first = f.push(t);
    CHECK(first.find(id(1)) != std::string::npos);
    CHECK((first.find(id(2)) != std::string::npos) == (fault == HostStore::NewMeta));
    CHECK(f.add(2) == Result::Ok);
    f.push(t);
    CHECK(f.ack(t, {1, 2}) == Result::Ok);
    CHECK(f.add(1) == Result::Ok);  // delayed durable business handoff, immutable original id
  }
  uint64_t t;
  f.push(t);
  f.store.fault = HostStore::OldMeta;
  CHECK(f.ack(t, {1}) == Result::Io);
  f.bind(A);
  f.push(t);
  f.store.fault = HostStore::NewMeta;
  CHECK(f.ack(t, {1}) == Result::Io);
  f.bind(A);
  CHECK(!f.j.hasPending() && !strcmp(f.j.cursor(), "0"));
  // A bit flip in the final *committed* record must not be silently trimmed as an unpublished tail.
  CHECK(f.add(3) == Result::Ok);
  const auto len = fs::file_size(f.store.dir / "ring");
  char b = 33;
  CHECK(f.store.writeAt(len - 1, &b, 1) && f.store.flush());
  CHECK(f.j.bind(A) == Result::Corrupt && !f.session());
  CHECK(fs::file_size(f.store.dir / "ring") == len);
  f.bind(B);
  CHECK(!f.j.hasPending());
  fs::remove(f.store.dir / "meta");
  CHECK(f.j.bind(B) != Result::Ok && !f.session());
}
void isolationAndSnapshots(const fs::path& root) {
  Fixture f(root);
  uint64_t pa, pb, push;
  CHECK(f.add(9) == Result::Ok);
  f.push(push);
  const auto sa = f.session();
  f.bind(B);
  CHECK(f.j.session() != sa && !f.j.hasPending() && f.ack(push, {9}) == Result::Stale);
  f.pull(pb);
  f.bind(A);
  f.push(push);
  CHECK(f.ack(push, {9}) == Result::Ok);
  f.pull(pa);
  Change page[] = {{"1", "pet.count", "water", "put", "10"}, {"2", "app.sync-test", "slot", "del", nullptr}};
  CHECK(f.j.applyPull(pb, page, 2, "2", false, f.snap) == Result::Stale && !f.snap.calls);
  page[1].kind = "inc";
  CHECK(f.j.applyPull(pa, page, 2, "2", true, f.snap) == Result::Invalid && !f.snap.calls);
  page[1].kind = "del";
  for (auto cursor : {"0", "1", "03", "3", "100001", "2.0", "-1"}) {
    page[1].cursor = cursor;
    CHECK(f.j.applyPull(pa, page, 2, cursor, true, f.snap) == Result::Invalid && !f.snap.calls);
  }
  page[1].cursor = "2";
  CHECK(f.j.applyPull(pa, page, 17, "2", false, f.snap) == Result::Invalid && !f.snap.calls);
  CHECK(f.j.applyPull(pa, page, 2, "3", false, f.snap) == Result::Invalid && !f.snap.calls);
  CHECK(f.j.applyPull(pa, nullptr, 0, "0", true, f.snap) == Result::Invalid);
  f.snap.failAt = 2;
  CHECK(f.j.applyPull(pa, page, 2, "2", true, f.snap) == Result::Io && !strcmp(f.j.cursor(), "0"));
  f.bind(A);
  f.pull(pa);
  f.store.fault = HostStore::OldMeta;
  CHECK(f.j.applyPull(pa, page, 2, "2", true, f.snap) == Result::Io);
  f.bind(A);
  CHECK(!strcmp(f.j.cursor(), "0"));
  f.pull(pa);
  CHECK(f.j.applyPull(pa, page, 2, "2", true, f.snap) == Result::Ok && !f.j.hasPending());
  std::string value;
  std::ifstream(f.snap.root / A / "pet.count" / "water") >> value;
  CHECK(value == "10");
  std::ifstream(f.snap.root / A / "app.sync-test" / "slot") >> value;
  CHECK(value == "TOMBSTONE");
  f.bind(B);
  CHECK(!strcmp(f.j.cursor(), "0") && !fs::exists(f.snap.root / B));
  f.bind(A);
  CHECK(f.pull(pa).find("&since=2&limit=16") != std::string::npos);
  CHECK(f.j.applyPull(pa, nullptr, 0, "2", false, f.snap) == Result::Ok);
  CHECK(f.j.bind(nullptr) == Result::Invalid && !f.session());
  CHECK(f.j.bind("../fake") == Result::Invalid && !f.session());
}
void limits(const fs::path& root) {
  Fixture f(root);
  const std::string uid = id(1);
  auto valid = [&](const char* ns, const char* key, const char* k, const char* json) {
    return f.j.enqueue(f.session(), {uid.c_str(), ns, key, k, json});
  };
  for (auto k : {"", "_bad", "bad/key", "Name", "two words", "a\""})
    CHECK(valid("pet.count", k, "inc", "1") == Result::Invalid);
  for (auto v : {"-1", "0", "01", "2.1", "1e1", "true"})
    CHECK(valid("pet.count", "water", "inc", v) == Result::Invalid);
  CHECK(valid("pet.profile", "name", "del", nullptr) == Result::Invalid);
  CHECK(valid("pet.profile", "other", "put", "\"a\"") == Result::Invalid);
  CHECK(valid("app.sync-test", "other", "del", nullptr) == Result::Invalid);
  CHECK(valid("app.sync-test", "slot", "del", "null") == Result::Invalid);
  CHECK(valid("pet.profile", "name", "put", "bad json") == Result::Invalid);
  CHECK(valid("planner.note", "n", "put", "\"a\"") == Result::Invalid);
  CHECK(f.j.enqueue(f.session(), {"new-id", "app.sync-test", "slot", "del", nullptr}) == Result::Invalid);
  std::string large = "\"" + std::string(ValueLimit - 2, 'x') + "\"";
  CHECK(f.add(10, (large + " ").c_str()) == Result::Invalid);
  unsigned n = 0;
  for (;; ++n) {
    const auto r = f.add(n, large.c_str());
    if (r == Result::Full) break;
    CHECK(r == Result::Ok && n < 1024);
  }
  CHECK(n > 400 && fs::file_size(f.store.dir / "ring") <= QueueLimit);
  const size_t frameBytes = 8 + 36 + strlen("pet.profile") + 4 + 3 + ValueLimit + 5;
  CHECK(n == QueueLimit / frameBytes);
  f.bind(A);
  uint64_t t;
  auto first = f.push(t);
  CHECK(first.find(id(0)) != std::string::npos && first.find(id(15)) != std::string::npos &&
        first.find(id(16)) == std::string::npos);
  CHECK(first.size() <= RequestLimit);
  f.policy.consent = false;
  Text sink;
  CHECK(f.j.preparePush(f.session(), sink, t) == Result::Invalid && !t);
  f.policy.consent = true;
  CHECK(f.push(t) == first);
  auto ackPage = [&](unsigned from, unsigned count) {
    std::string ids[PageLimit];
    const char* ptrs[PageLimit];
    for (unsigned i = 0; i < count; ++i) {
      ids[i] = id(from + i);
      ptrs[i] = ids[i].c_str();
    }
    CHECK(f.j.acceptAck(t, ptrs, count) == Result::Ok);
  };
  ackPage(0, 16);
  for (unsigned i = 0; i < 16; ++i) CHECK(f.add(n + i, large.c_str()) == Result::Ok);
  CHECK(fs::file_size(f.store.dir / "ring") == QueueLimit);  // append really wrapped, no extra MiB copy
  f.bind(A);
  for (unsigned at = 16; at < n + 16; at += 16) {
    f.push(t);
    ackPage(at, std::min(16u, n + 16 - at));
  }
  CHECK(!f.j.hasPending() && !strcmp(f.j.cursor(), "0"));
  std::cout << "quota: " << n << " x " << frameBytes << " bytes, page " << first.size() << " bytes\n";
}
void windows() {
  Window w;
  uint64_t stamp = 0, now = UINT64_C(1) << 32;
  uint32_t ms;
  auto checkin = [&] { w.onCheckin(1, ++stamp, ++now); };
  auto take = [&](bool pending) { return w.take(1, now, true, pending, ms); };
  auto fail = [&] { w.finish(1, stamp, Step::Push, Outcome::Transient, now); };
  CHECK(take(true) == Step::None);
  checkin();
  CHECK(w.take(1, now, false, true, ms) == Step::None && !ms);
  now += Window::DurationMs;
  CHECK(take(true) == Step::None);
  for (unsigned n : {1, 2, 4, 8, 8}) {
    checkin();
    CHECK(take(true) == Step::Push && ms == Window::DurationMs);
    CHECK(take(false) == Step::None);
    fail();
    CHECK(take(false) == Step::None);
    for (unsigned i = 0; i < n; ++i) {
      checkin();
      CHECK(take(true) == Step::None);
    }
  }
  checkin();
  CHECK(take(true) == Step::Push);
  w.finish(1, stamp, Step::Push, Outcome::Success, ++now);
  CHECK(take(false) == Step::Pull && ms == Window::DurationMs - 1);
  CHECK(take(false) == Step::None);
  w.finish(1, stamp, Step::Pull, Outcome::RateLimited, now, 1000, true);
  checkin();
  CHECK(take(true) == Step::None);
  checkin();
  CHECK(take(true) == Step::None);
  now += 995;
  checkin();
  CHECK(take(true) == Step::None);
  now += 2;
  checkin();
  CHECK(take(true) == Step::Push);
  w.finish(1, stamp, Step::Push, Outcome::Success, now);
  CHECK(take(true) == Step::None);  // another page still pending
  w.onCheckin(1, stamp, now);
  CHECK(take(false) == Step::None);
  checkin();
  CHECK(take(true) == Step::Push);
  w.onCheckin(2, ++stamp, now);
  w.finish(1, stamp - 1, Step::Push, Outcome::Transient, now, UINT64_MAX);
  CHECK(w.take(2, now, true, false, ms) == Step::Pull);
  w.finish(2, stamp, Step::Pull, Outcome::Abort, now);  // permanent conflict: not a retry timer
  w.resumeAfterRepair(1);
  for (int i = 0; i < 12; ++i) {
    w.onCheckin(2, ++stamp, ++now);
    CHECK(w.take(2, now, true, true, ms) == Step::None);
  }
  w.resumeAfterRepair(2);
  w.onCheckin(2, ++stamp, ++now);
  CHECK(w.take(2, now, true, true, ms) == Step::Push);
  w.finish(2, stamp, Step::Push, Outcome::Transient, now, 0, true);
  for (int i = 0; i < 2; ++i) {
    w.onCheckin(2, ++stamp, ++now);
    CHECK(w.take(2, now, true, false, ms) == Step::None);
  }
  w.onCheckin(2, ++stamp, ++now);
  CHECK(w.take(2, now, true, false, ms) == Step::Pull);
  w.cancel();
  CHECK(w.take(2, now, true, false, ms) == Step::None);
}
int main(int argc, char** argv) {
  CHECK(argc == 2 && fs::is_empty(argv[1]));
  const fs::path root(argv[1]);
  restart(root / "restart");
  wire(root / "wire");
  recovery(root / "faults");
  isolationAndSnapshots(root / "accounts");
  limits(root / "quota");
  windows();
  std::cout << "PASS: wire, recovery, isolation/snapshots, quota/wrap, windows\n";
}
