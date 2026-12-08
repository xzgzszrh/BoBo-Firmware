#include "ReaderService.h"

#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <type_traits>

using namespace bobo::svc;

namespace {
int checks;
#define CHECK(expr) do { ++checks; if (!(expr)) { \
  std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); std::exit(1); \
} } while (false)

constexpr ReaderCaller alice{1, 10}, relaunched{1, 11}, bob{2, 10};
constexpr ReaderRef picked{41}, owned{42}, unsupported{43};
static_assert(!std::is_convertible<const char*, ReaderRef>::value, "No path-shaped API");
static_assert(!std::is_copy_constructible<ReaderService>::value, "Do not duplicate a live slot");
static_assert(sizeof(ReaderService) <= 32, "Single-slot RAM budget");

// Local host fixture. Token 41 is a picker grant to Alice's first session;
// token 42 is owned by Bob. Resolving the integer alone confers no authority.
struct Host final : ReaderHost {
  int calls = 0;
  bool granted = true;
  bool queueFull = false;
  ReaderCaller queuedCaller{};
  ReaderRef queuedRef{};
  ReaderHandle queuedHandle = 0;
  Result queueOpen(ReaderCaller who, ReaderRef ref, ReaderHandle handle) override {
    ++calls;
    if (!granted) return Result::Denied;
    if (ref.token == unsupported.token) return Result::Unsupported;
    if (ref.token == picked.token) {
      if (who.owner != alice.owner || who.session != alice.session) return Result::Denied;
    } else if (ref.token == owned.token) {
      if (who.owner != bob.owner || who.session != bob.session) return Result::Denied;
    } else {
      return Result::NotFound;
    }
    if (queueFull) return Result::NoSpace;
    queuedCaller = who;
    queuedRef = ref;
    queuedHandle = handle;
    return Result::Ok;
  }
};

void admission() {
  Host host;
  ReaderService svc(host);
  auto reject = [&](ReaderCaller who, ReaderRef ref, Result want) {
    ReaderHandle out = 123;
    CHECK(svc.request(who, ref, out) == want);
    CHECK(out == 0 && host.queuedHandle == 0);
  };
  reject({0, 10}, picked, Result::Invalid);
  reject({1, 0}, picked, Result::Invalid);
  reject(alice, {0}, Result::Invalid);
  CHECK(host.calls == 0);
  reject(alice, owned, Result::Denied);
  reject(relaunched, picked, Result::Denied);
  reject(bob, picked, Result::Denied);
  reject(alice, {99}, Result::NotFound);
  reject(alice, unsupported, Result::Unsupported);
  host.queueFull = true;
  reject(alice, picked, Result::NoSpace);
  host.queueFull = false;
  host.granted = false;
  reject(alice, picked, Result::Denied);
  host.granted = true;
  ReaderHandle h = 0;
  CHECK(svc.request(bob, owned, h) == Result::Ok);
  CHECK(h > 0 && h <= INT32_MAX && host.queuedHandle == h && host.queuedRef.token == owned.token);
  CHECK(host.queuedCaller.owner == bob.owner && host.queuedCaller.session == bob.session);
}

void lifecycle() {
  Host host;
  ReaderService svc(host);
  ReaderHandle h = 0;
  ReaderReturn event;
  CHECK(svc.request(alice, picked, h) == Result::Ok);
  auto busy = [&] {
    ReaderHandle other = 99;
    CHECK(svc.request(alice, picked, other) == Result::Busy && other == 0);
    CHECK(svc.request(bob, owned, other) == Result::Busy && other == 0);
    CHECK(host.calls == 1);  // No second navigation, no eviction of first result.
  };
  busy();
  CHECK(svc.takeReturn(alice, h, event) == Result::NotReady && event.handle == 0);
  CHECK(svc.progress(alice, h, 10) == Result::NotReady);
  CHECK(svc.finish(alice, h, ReaderOutcome::Completed) == Result::NotReady);
  CHECK(svc.begin(alice, h) == Result::Ok);
  CHECK(svc.begin(alice, h) == Result::NotReady);
  busy();
  CHECK(svc.progress(alice, h, 0) == Result::Ok);
  CHECK(svc.progress(alice, h, 100) == Result::Ok);
  CHECK(svc.progress(alice, h, 67) == Result::Ok);  // Going back is allowed.
  CHECK(svc.progress(alice, h, -1) == Result::Invalid);
  CHECK(svc.progress(alice, h, 101) == Result::Invalid);
  CHECK(svc.finish(alice, h, static_cast<ReaderOutcome>(255)) == Result::Invalid);
  CHECK(svc.finish(alice, h, ReaderOutcome::Completed) == Result::Ok);
  CHECK(svc.progress(alice, h, 42) == Result::NotReady);
  CHECK(svc.finish(alice, h, ReaderOutcome::Cancelled) == Result::NotReady);
  busy();
  CHECK(svc.takeReturn(alice, h, event) == Result::Ok);
  CHECK(event.handle == h && event.percent == 67 && event.outcome == ReaderOutcome::Completed);
  CHECK(svc.takeReturn(alice, h, event) == Result::NotFound && event.handle == 0 && event.percent == -1);

  for (auto outcome : {ReaderOutcome::Cancelled, ReaderOutcome::Failed}) {
    const ReaderHandle stale = h;
    CHECK(svc.request(alice, picked, h) == Result::Ok && h != stale);
    CHECK(svc.begin(alice, stale) == Result::NotFound);
    CHECK(svc.finish(alice, h, outcome) == Result::Ok);  // E.g. open failed before navigation.
    CHECK(svc.begin(alice, h) == Result::NotReady);
    CHECK(svc.takeReturn(alice, h, event) == Result::Ok);
    CHECK(event.handle == h && event.outcome == outcome && event.percent == -1);
  }
}

void isolation() {
  Host host;
  ReaderService svc(host);
  ReaderHandle h = 0;
  ReaderReturn event;
  CHECK(svc.request(alice, picked, h) == Result::Ok);
  CHECK(svc.begin(alice, 0) == Result::Invalid);
  CHECK(svc.begin({0, 10}, h) == Result::Invalid);
  CHECK(svc.begin({1, 0}, h) == Result::Invalid);
  for (auto other : {bob, relaunched}) CHECK(svc.begin(other, h) == Result::NotFound);
  CHECK(svc.begin(alice, h) == Result::Ok);
  CHECK(svc.progress(alice, h, 0) == Result::Ok);
  for (auto other : {bob, relaunched}) {
    CHECK(svc.progress(other, h, 88) == Result::NotFound);
    CHECK(svc.finish(other, h, ReaderOutcome::Failed) == Result::NotFound);
    CHECK(svc.discardSession(other) == Result::NotFound);
  }
  CHECK(svc.finish(alice, h, ReaderOutcome::Cancelled) == Result::Ok);
  for (auto other : {bob, relaunched}) {
    event = {99, ReaderOutcome::Completed, 83};
    CHECK(svc.takeReturn(other, h, event) == Result::NotFound);
    CHECK(event.handle == 0 && event.percent == -1);
  }
  CHECK(svc.takeReturn(alice, h, event) == Result::Ok && event.percent == 0);
}

void teardown() {
  Host host;
  ReaderService svc(host);
  ReaderReturn event;
  for (int phase = 0; phase < 3; ++phase) {
    ReaderHandle old = 0, fresh = 0;
    CHECK(svc.request(alice, picked, old) == Result::Ok);
    if (phase >= 1) CHECK(svc.begin(alice, old) == Result::Ok);
    if (phase == 2) CHECK(svc.finish(alice, old, ReaderOutcome::Completed) == Result::Ok);
    CHECK(svc.discardSession(alice) == Result::Ok);
    CHECK(svc.discardSession(alice) == Result::NotFound);
    CHECK(svc.request(bob, owned, fresh) == Result::Ok && old != fresh);
    CHECK(svc.begin(alice, old) == Result::NotFound);
    CHECK(svc.takeReturn(alice, old, event) == Result::NotFound);
    CHECK(svc.discardSession(alice) == Result::NotFound);
    CHECK(svc.finish(bob, old, ReaderOutcome::Failed) == Result::NotFound);
    CHECK(svc.begin(bob, fresh) == Result::Ok);
    CHECK(svc.finish(bob, fresh, ReaderOutcome::Failed) == Result::Ok);
    CHECK(svc.takeReturn(bob, fresh, event) == Result::Ok && event.percent == -1);
  }
}
}  // namespace

int main() {
  admission();
  lifecycle();
  isolation();
  teardown();
  std::printf("s4_reader: %d checks passed; sizeof(ReaderService)=%zu, sizeof(ReaderReturn)=%zu\n",
              checks, sizeof(ReaderService), sizeof(ReaderReturn));
}
