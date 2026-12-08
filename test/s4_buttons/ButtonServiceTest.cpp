#include "ButtonService.h"

#include <cassert>
#include <cstdio>
#include <initializer_list>

using namespace bobo::svc;
using K = ButtonKey;
using G = ButtonGesture;
using A = ButtonAction;
using S = ButtonScene;
using R = Result;
constexpr ButtonMask U = mask(K::Up), D = mask(K::Down);
static_assert(sizeof(ButtonService) <= 256, "input service instance budget");

namespace {
void systemEvent(ButtonService& b, K k, G g, A a) {
  ButtonEvent e{};
  assert(b.takeSystem(e) == R::Ok && e.source == k && e.gesture == g && e.action == a);
}
void appEvent(ButtonService& b, OwnerId owner, K k, G g, A a) {
  ButtonEvent e{};
  assert(b.takeApp(owner, e) == R::Ok && e.source == k && e.gesture == g && e.action == a);
}
void noSystem(ButtonService& b) {
  ButtonEvent e{};
  assert(b.takeSystem(e) == R::NotFound);
}
void noApp(ButtonService& b, OwnerId owner) {
  ButtonEvent e{};
  assert(b.takeApp(owner, e) == R::NotFound);
}
void frame(ButtonService& b, uint32_t t, ButtonMask down, ButtonMask consumed, bool priority = false) {
  const auto f = b.sample(t, down, priority);
  assert(f.consumed == consumed && f.status == R::Ok);
}
void click(ButtonService& b, uint32_t t, ButtonMask key, ButtonMask consumed) {
  frame(b, t, key, consumed);
  frame(b, t + 1, 0, consumed);
}
void gestures(ButtonService& b) {
  assert(b.setMapping(S::Any, K::Up, G::Short, A::Up) == R::Ok);
  assert(b.setMapping(S::Any, K::Up, G::Long, A::Refresh) == R::Ok);
  assert(b.setMapping(S::Any, K::Up, G::Double, A::PreviousPage) == R::Ok);
}

void precedence() {
  ButtonService b;
  click(b, 0, U, 0);  // empty settings preserve the old path, no latency
  noSystem(b);
  assert(b.setMapping(S::Any, K::Up, G::Short, A::Up) == R::Ok);
  assert(b.setMapping(S::Reader, K::Up, G::Short, A::PreviousPage) == R::Ok);
  assert(b.enter(S::Reader) == R::Ok);
  click(b, 10, U, U);
  systemEvent(b, K::Up, G::Short, A::PreviousPage);
  assert(b.enter(S::Player) == R::Ok);
  click(b, 20, U, U);
  systemEvent(b, K::Up, G::Short, A::Up);
  assert(b.enter(S::App, 12, true) == R::Ok);
  assert(b.bind(12, K::Up, G::Short, A::Left) == R::Ok);
  assert(b.setMapping(S::App, K::Up, G::Short, A::Refresh) == R::Ok);
  click(b, 30, U, U);
  systemEvent(b, K::Up, G::Short, A::Refresh);
  noApp(b, 12);
  assert(b.setMapping(S::App, K::Up, G::Short, A::None) == R::Ok);
  click(b, 40, U, U);
  systemEvent(b, K::Up, G::Short, A::Up);
  assert(b.setMapping(S::Any, K::Up, G::Short, A::None) == R::Ok);
  click(b, 50, U, U);
  appEvent(b, 12, K::Up, G::Short, A::Left);
  assert(b.bind(12, K::Up, G::Short, A::None) == R::Ok);
  click(b, 60, U, 0);
  noSystem(b);
  noApp(b, 12);
}

void timing(uint32_t t) {
  ButtonService b;
  gestures(b);
  click(b, t, U, U);
  frame(b, t + 351, 0, 0);  // exactly 350 since first release
  noSystem(b);
  frame(b, t + 352, 0, 0);
  systemEvent(b, K::Up, G::Short, A::Up);
  t += 1000;
  click(b, t, U, U);
  frame(b, t + 351, U, U);  // second down at the inclusive boundary
  frame(b, t + 600, U, U);
  frame(b, t + 601, 0, U);
  systemEvent(b, K::Up, G::Double, A::PreviousPage);
  t += 1000;
  click(b, t, U, U);
  frame(b, t + 352, U, U);  // late second down, no idle tick in between
  systemEvent(b, K::Up, G::Short, A::Up);
  frame(b, t + 851, U, U);
  noSystem(b);
  frame(b, t + 852, U, U);
  systemEvent(b, K::Up, G::Long, A::Refresh);
  frame(b, t + 903, U, U);
  frame(b, t + 904, 0, U);
  noSystem(b);
  t += 1000;
  click(b, t, U, U);
  frame(b, t + 3, U, U);
  frame(b, t + 503, 0, U);  // slow loop; second hold cancels first tap
  systemEvent(b, K::Up, G::Long, A::Refresh);
  frame(b, t + 1000, 0, 0);
  noSystem(b);
}

void captureBoundaries() {
  ButtonService b;
  ButtonEvent e{};
  assert(b.enter(S::App, 11, true) == R::Ok);
  assert(b.bind(11, K::Up, G::Long, A::Confirm) == R::Ok);
  click(b, 1, U, U);  // no implicit generic short release from a captured key
  noApp(b, 11);
  frame(b, 10, U, U);
  assert(b.bind(11, K::Up, G::Long, A::None) == R::Busy);
  frame(b, 510, U, U);
  // Covering a VM drops queued long; remove capture itself only AFTER lift.
  assert(b.enter(S::Reader) == R::Ok);
  assert(b.takeApp(11, e) == R::Denied);
  assert(b.enter(S::App, 12, true) == R::Ok);
  frame(b, 512, U, U);
  frame(b, 513, 0, U);
  noApp(b, 12);
  click(b, 520, U, 0);
  assert(b.bind(12, K::Up, G::Short, A::Up) == R::Ok);
  assert(b.bind(12, K::Up, G::Double, A::Down) == R::Ok);
  click(b, 530, U, U);
  assert(b.setMapping(S::Any, K::Up, G::Double, A::Refresh) == R::Busy);
  assert(b.enter(S::App, 12, false) == R::Ok);  // same owner, grant revoked while waiting
  frame(b, 1200, 0, 0);
  assert(b.takeApp(12, e) == R::Denied);
  assert(b.bind(12, K::Up, G::Long, A::Up) == R::Denied);
  assert(b.enter(S::App, 12, true) == R::Ok);
  noApp(b, 12);
  click(b, 1300, U, 0);
  frame(b, 1400, U, 0);  // previously unclaimed key, already held across focus
  assert(b.enter(S::Shell) == R::Ok);
  frame(b, 1500, 0, U);
  noSystem(b);
}

void reservedPaths() {
  ButtonService b(0xffff);  // even a malformed platform profile cannot make reserved keys bindable
  assert(b.enter(S::App, 7, true) == R::Ok);
  gestures(b);
  uint32_t t = 0;
  for (auto k : {K::Confirm, K::Back, K::Home, K::Ai, K::Power, K::Emergency, K::Exit}) {
    for (auto g : {G::Short, G::Long, G::Double}) {
      assert(b.bind(7, k, g, A::Confirm) == R::Denied);
      assert(b.setMapping(S::Any, k, g, A::Up) == R::Denied);
    }
    const ButtonMask r = mask(k);
    click(b, t, r, 0);  // never masked even as a release
    click(b, t + 3, U, U);
    frame(b, t + 355, r, 0);  // priority beats a due short timeout
    frame(b, t + 356, 0, 0);
    for (const auto tail : {r, U}) {
      frame(b, t + 400, U, U);
      frame(b, t + 900, U | r, U);  // combo beats simultaneous long threshold
      frame(b, t + 901, tail, U);
      frame(b, t + 902, 0, tail == U ? U : 0);
      t += 1000;
    }
    noSystem(b);
    noApp(b, 7);
    t += 1000;
  }
  // Raw system observers run first; a screenshot/recovery/standby guard can
  // veto a lone side edge too (e.g. wake/release already consumed upstream).
  frame(b, t, U, U, true);
  frame(b, t + 501, U, U);
  frame(b, t + 502, 0, U);
  frame(b, t + 503, D | U, D | U);
  frame(b, t + 504, 0, D | U);
  frame(b, t + 505, 0x8000 | U, U);
  frame(b, t + 506, 0, U);
  noSystem(b);
  click(b, t + 510, U, U);
  frame(b, t + 1000, 0, 0);
  systemEvent(b, K::Up, G::Short, A::Up);  // re-armed only after lift
}

void independentKeys() {
  ButtonService b;
  gestures(b);
  assert(b.enter(S::App, 9, true) == R::Ok);
  assert(b.bind(9, K::Down, G::Double, A::Confirm) == R::Ok);
  click(b, 0, U, U);
  click(b, 9, D, D);
  click(b, 100, D, D);  // not a second Up press, and no chord
  appEvent(b, 9, K::Down, G::Double, A::Confirm);
  frame(b, 352, 0, 0);
  systemEvent(b, K::Up, G::Short, A::Up);
  click(b, 400, D, D);
  click(b, 410, D, D);
  assert(b.enter(S::App, 10, true) == R::Ok);  // ready but unread event must not cross owners
  noApp(b, 10);
  click(b, 420, D, 0);
  noSystem(b);
}

void validation() {
  ButtonService b;
  ButtonEvent e{};
  assert(b.enter(S::App, 0, true) == R::Invalid);
  assert(b.enter(S::Any) == R::Invalid && b.enter(S::Shell, 42) == R::Invalid);
  assert(b.enter(S::Shell, 0, true) == R::Invalid);
  assert(b.bind(0, K::Up, G::Short, A::Up) == R::Invalid);
  assert(b.bind(1, K::Up, G::Short, A::Up) == R::Denied);
  assert(b.enter(S::App, 1, true) == R::Ok);
  assert(b.takeApp(0, e) == R::Invalid && b.takeApp(2, e) == R::Denied);
  assert(b.bind(2, K::Up, G::Short, A::Up) == R::Denied);
  assert(b.bind(1, K::Up, G::Short, A::Refresh) == R::Denied);
  assert(b.bind(1, K::Up, G::Short, A::VolumeUp) == R::Denied);
  assert(b.bind(1, K::Down, G::Short, A::VolumeDown) == R::Denied);
  assert(b.bind(1, K::Left, G::Short, A::Up) == R::Unsupported);
  assert(b.setMapping(S::Reader, K::Right, G::Long, A::Right) == R::Unsupported);
  for (uint16_t bad : {0, 3, 2048, 65535})
    assert(b.bind(1, static_cast<K>(bad), G::Short, A::Up) == R::Invalid);
  assert(b.bind(1, K::Up, static_cast<G>(255), A::Left) == R::Invalid);
  assert(b.bind(1, K::Up, G::Short, static_cast<A>(255)) == R::Invalid);
  assert(b.setMapping(static_cast<S>(255), K::Up, G::Short, A::Up) == R::Invalid);
  ButtonService front(mask(K::Left));
  assert(front.setMapping(S::Shell, K::Left, G::Short, A::Right) == R::Ok);
  click(front, 5, mask(K::Left), mask(K::Left));
  systemEvent(front, K::Left, G::Short, A::Right);
}

void backpressure() {
  ButtonService b;
  assert(b.enter(S::App, 1, true) == R::Ok);
  assert(b.bind(1, K::Down, G::Short, A::Left) == R::Ok);
  assert(b.bind(1, K::Up, G::Short, A::Right) == R::Ok);
  const unsigned n = ButtonService::QueueDepth;
  for (unsigned i = 0; i < n; ++i) click(b, 2 * i, i % 2 ? D : U, i % 2 ? D : U);
  frame(b, 2 * n, D, D);
  const auto full = b.sample(2 * n + 1, 0, false);
  assert(full.status == R::NoSpace && full.consumed == D);
  // App backlog neither blocks nor leaks into system actions.
  assert(b.setMapping(S::Any, K::Up, G::Short, A::NextPage) == R::Ok);
  click(b, 2 * n + 2, U, U);
  systemEvent(b, K::Up, G::Short, A::NextPage);
  ButtonEvent e{};
  assert(b.takeApp(2, e) == R::Denied);
  for (unsigned i = 0; i < n; ++i) appEvent(b, 1, i % 2 ? K::Down : K::Up, G::Short, i % 2 ? A::Left : A::Right);
  noApp(b, 1);
  click(b, 2 * n + 4, D, D);
  appEvent(b, 1, K::Down, G::Short, A::Left);
}
}  // namespace

int main() {
  precedence();
  timing(0);
  timing(UINT32_MAX - 100);
  captureBoundaries();
  reservedPaths();
  independentKeys();
  validation();
  backpressure();
  std::printf("s4_buttons OK; sizeof(ButtonService)=%zu, sizeof(ButtonEvent)=%zu\n", sizeof(ButtonService),
              sizeof(ButtonEvent));
}
