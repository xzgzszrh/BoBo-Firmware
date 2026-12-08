#include "ReaderNavigation.h"
#include <HalStorage.h>

#include <cassert>
#include <fstream>
#include <vector>

using namespace bobo::svc;
using R = Result;
namespace fs = std::filesystem;
namespace {
constexpr ReaderCaller original{43, 17}, newLaunch{43, 18}, newAccount{44, 17};
constexpr auto sleepWake = ReaderWake::DeepSleep, silentWake = ReaderWake::SilentReader;
constexpr auto card = ".bobo/reader-return.v1";
bool same(ReaderCaller a, ReaderCaller b) { return a.owner == b.owner && a.session == b.session; }

// Test-only registry OUTSIDE the simulated card: key and exact authorized record survive MCU resets.
// No production identity or crypto is inferred from this fixture.
struct Authority final : ReaderAuthority {
  ReaderCaller front = original;
  ReaderBook book{ReaderSource::PublicPicker, "/Books/book.epub"};
  ReaderKey held{};
  ReaderTicket authorized{};
  bool granted = true, installUnchanged = true, accountUnchanged = true, issued = false;
  int resumeCalls = 0, redeems = 0, releases = 0, sequence = 0;
  R foreground(ReaderCaller& c) override { c = front; return granted ? R::Ok : R::Denied; }
  R suspend(ReaderKey k, ReaderBook& out) override {
    if (!granted || !same(k.caller, original) || k.ref.token != 9) return R::Denied;
    held = k;
    out = book;
    return R::Ok;
  }
  R revalidate(ReaderKey k, ReaderBook& out) override {
    if (!granted || !same(k.caller, held.caller) || k.handle != held.handle || k.ref.token != held.ref.token)
      return R::Denied;
    out = book;
    return R::Ok;
  }
  void release(ReaderKey k) override {
    assert(same(k.caller, held.caller) && k.handle == held.handle);
    held = {}; issued = false; ++releases;
  }
  void requestResume(ReaderKey k) override { assert(same(k.caller, original)); ++resumeCalls; }
  R issue(ReaderKey k, const std::array<uint8_t, 8>& record, std::array<uint8_t, 32>& proof) override {
    if (!same(k.caller, held.caller) || !granted) return R::Denied;
    authorized.record = record;
    authorized.proof.fill(static_cast<uint8_t>(++sequence));
    proof = authorized.proof;
    issued = true;
    return R::Ok;
  }
  R redeem(const ReaderTicket& t, ReaderWake wake, ReaderKey& k) override {
    ++redeems;
    if (!issued || !accountUnchanged || !installUnchanged || !granted ||
        t.record != authorized.record || t.proof != authorized.proof || t.record[1] != static_cast<uint8_t>(wake))
      return R::Denied;
    issued = false;
    k = held;
    return R::Ok;
  }
  void invalidateTicket(ReaderKey) override { issued = false; }
};
std::vector<uint8_t> contents() {
  std::ifstream stream(card, std::ios::binary);
  return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}
void put(const std::vector<uint8_t>& bytes) {
  std::ofstream stream(card, std::ios::binary);
  stream.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  assert(stream.good());
}
ReaderKey enter(ReaderNavigation& nav, Authority& host) {
  ReaderHandle h = 0;
  assert(nav.attach(host) && !nav.attach(host));
  assert(nav.open({9}, h) == R::Ok && h && nav.queued());
  ReaderKey k;
  ReaderBook b;
  assert(nav.claim(k, b) == R::Ok && k.handle == h && !nav.queued());
  assert(nav.beforeLoad(k, b.path, b.source) == R::Ok);
  assert(nav.beforeLoad(k, b.path + "x", b.source) == R::Denied);
  return k;
}
void resetCycle() {
  Authority host;
  host.book = {ReaderSource::AppPrivate, "/.bobo/apps/example/private/comic.cbz"};
  ReaderNavigation first;
  auto k = enter(first, host);
  assert(first.park(silentWake) == R::Ok);
  auto stale = contents();
  assert(stale.size() == 40 && !fs::exists(".bobo/reader-return.tmp"));
  ReaderNavigation afterReboot;
  assert(afterReboot.attach(host) && afterReboot.restore(silentWake) == R::Ok);
  assert(!fs::exists(card));
  ReaderBook b;
  ReaderKey recovered;
  assert(afterReboot.claim(recovered, b) == R::Ok && same(recovered.caller, original) && recovered.handle == k.handle);
  afterReboot.notePosition(recovered, 46);
  assert(afterReboot.park(sleepWake) == R::Ok);
  ReaderNavigation woke;
  assert(woke.attach(host) && woke.restore(sleepWake) == R::Ok && woke.checkpointPercent() == 46);
  assert(woke.claim(recovered, b) == R::Ok && woke.beforeLoad(recovered, b.path, b.source) == R::Ok);
  assert(woke.finish(k, ReaderOutcome::Cancelled, 23, true) == R::Ok);
  assert(woke.finish(k, ReaderOutcome::Completed, 100, true) == R::NotReady);
  assert(woke.park(sleepWake) == R::Ok);  // Asleep while the app has not yet polled the terminal event.
  const auto resultFile = contents();
  ReaderNavigation returned;
  assert(returned.attach(host) && returned.restore(sleepWake) == R::Ok && !returned.queued());
  returned.dispatchResume(); returned.dispatchResume();
  assert(host.resumeCalls == 1);
  ReaderReturn event;
  for (auto replacement : {newLaunch, newAccount}) {
    host.front = replacement;
    assert(returned.takeReturn(k.handle, event) == R::NotFound && event.handle == 0);
    assert(returned.discard(replacement) == R::NotFound);
  }
  host.front = original;
  assert(returned.takeReturn(k.handle, event) == R::Ok && event.percent == 23 && event.outcome == ReaderOutcome::Cancelled);
  assert(returned.takeReturn(k.handle, event) == R::NotFound && event.handle == 0);
  for (auto pair : {std::make_pair(stale, silentWake), std::make_pair(resultFile, sleepWake)}) {
    put(pair.first);  // Entire old SD image came back on a new boot.
    ReaderNavigation replay;
    assert(replay.attach(host) && replay.restore(pair.second) == R::Denied && !replay.queued());
  }
}
void terminalEvents() {
  for (auto outcome : {ReaderOutcome::Completed, ReaderOutcome::Failed}) {
    Authority a;
    ReaderNavigation running, restored;
    const auto key = enter(running, a);
    const int expectedPercent = outcome == ReaderOutcome::Completed ? 100 : -1;
    assert(running.finish(key, outcome, expectedPercent, true) == R::Ok);
    assert(running.park(sleepWake) == R::Ok && restored.attach(a));
    assert(restored.restore(sleepWake) == R::Ok && !restored.queued());
    ReaderReturn event;
    assert(restored.takeReturn(key.handle, event) == R::Ok && event.outcome == outcome && event.percent == expectedPercent);
  }
}
void powerOffBeforeReset() {
  Authority host;
  ReaderNavigation first, boot;
  const auto k = enter(first, host);
  assert(first.park(silentWake) == R::Ok && first.active() && !first.queued());
  assert(first.finish(k, ReaderOutcome::Failed, -1, true) != R::Ok);
  assert(first.discard(first.suspendedCaller()) == R::Ok && !first.active());
  assert(boot.attach(host) && boot.restore(silentWake) == R::Denied);  // Old file physically present, proof revoked.
}
void rejectRecovery() {
  for (int n = 0; n < 10; ++n) {
    Authority a; ReaderNavigation nav, next; enter(nav, a);
    assert(nav.park(sleepWake) == R::Ok && next.attach(a));
    auto bytes = contents();
    R expected = R::Denied;
    if (n == 0) a.accountUnchanged = false;
    if (n == 1) a.installUnchanged = false;
    if (n == 2) a.granted = false;
    if (n == 3) bytes[2] = 1;  // Forge Completed with a syntactically valid record.
    if (n == 4) bytes[10] ^= 1;
    if (n == 5) { bytes.pop_back(); expected = R::Io; }
    if (n == 6) { bytes.push_back(0); expected = R::Io; }
    if (n == 7) { Storage.failRemove = true; expected = R::Io; }
    if (n == 8) bytes[3] = 102;
    put(bytes);
    assert(next.restore(n == 9 ? silentWake : sleepWake) == expected && !next.queued());
    if (n >= 5) assert(a.redeems == 0);
    Storage.failRemove = false;
  }
}
void admissionAndFailures() {
  ReaderNavigation nav;
  ReaderHandle h = 123;
  assert(nav.open({9}, h) == R::Unsupported && !h && nav.restore(sleepWake) == R::Unsupported);
  Authority a; assert(nav.attach(a));
  assert(nav.open({8}, h) == R::Denied && !h);
  for (auto bad : {ReaderBook{ReaderSource::PublicPicker, "/Books/../WeRead/book.epub"},
                   ReaderBook{ReaderSource::PublicPicker, "/.bobo/other/book.epub"},
                   ReaderBook{ReaderSource::PublicPicker, "https://a/b.txt"},
                   ReaderBook{ReaderSource::AppPrivate, "/.bobo/private/book.epub"}}) {
    a.book = bad;
    assert(nav.open({9}, h) != R::Ok && !h && !nav.queued() && !a.held.handle);
  }
  a.book = {ReaderSource::PublicPicker, "/my book.TXT"};
  assert(nav.open({9}, h) == R::Ok);
  ReaderKey k; ReaderBook b; ReaderReturn event;
  a.granted = false;
  assert(nav.claim(k,b) == R::Denied && b.path.empty() && !nav.queued());
  assert(nav.takeReturn(h,event) == R::Denied && !event.handle);
  a.granted = true;
  assert(nav.takeReturn(h,event) == R::Ok && event.outcome == ReaderOutcome::Failed && event.percent == -1);
  assert(nav.open({9}, h) == R::Ok && nav.claim(k,b) == R::Ok);
  Storage.failReplace = true;
  assert(nav.park(silentWake) == R::Io && !a.issued);  // Do not reboot on an uncertain checkpoint.
  assert(nav.beforeLoad(k, b.path, b.source) == R::Ok);
  assert(nav.park(sleepWake) == R::Io && !a.issued && !a.held.handle);
  assert(nav.finish(k, ReaderOutcome::Completed, 100, true) == R::NotFound);
  Storage.failReplace = false;
}
}  // namespace
int main() {
  fs::create_directory(".bobo");
  admissionAndFailures(); resetCycle(); terminalEvents(); rejectRecovery(); powerOffBeforeReset();
  std::puts("s4_reader navigation: admission, repinning, MCU resets, SD rollback/tamper, IO faults, session-only return passed");
}
