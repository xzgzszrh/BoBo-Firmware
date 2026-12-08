// Host test of bobo::input: the portable classifiers, the event pump, the per-pass EventFrame and the
// host backend end to end (another thread posts, poll() wakes, dispatch() + update() give the frame edges).
// Build: g++ -std=c++17|c++20 -Wall -Wextra -Werror -pedantic -pthread -I lib/bobo-hal/include
//        -I lib/bobo-hal/host test/bobo_input_host/InputHostTest.cpp lib/bobo-hal/host/bobo_hal_host.cpp
//        lib/bobo-hal/host/bobo_input_host.cpp
#include <bobo/input.h>
#include <bobo/input_classify.h>
#include <bobo/input_frame.h>
#include <bobo/os.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <thread>

using namespace bobo::input;

static int failures = 0;
#define CHECK(c)                                                       \
  do {                                                                 \
    if (!(c)) {                                                        \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);         \
      ++failures;                                                      \
    }                                                                  \
  } while (0)

static Event key(Action a, uint8_t code, uint32_t t) {
  Event e;
  e.kind = Kind::Key;
  e.action = a;
  e.code = code;
  e.tMs = t;
  return e;
}
static Event touch(Action a, int x, int y, uint32_t t) {
  Event e;
  e.kind = Kind::Touch;
  e.action = a;
  e.x = static_cast<int16_t>(x);
  e.y = static_cast<int16_t>(y);
  e.tMs = t;
  return e;
}

static void testKeyClassifier() {
  KeyClassifier k;
  Event out[2];
  // Default policy: no long press bound -> Short in the same feed as Press (the press edge).
  CHECK(k.feed(key(Action::Press, BTN_RIGHT, 100), out) == 2);
  CHECK(out[0].action == Action::Press && out[1].action == Action::Short && out[1].tMs == 100);
  CHECK((out[1].flags & kDerived) != 0);
  CHECK(k.nextDueMs(100) == kForever);
  CHECK(k.feed(key(Action::Release, BTN_RIGHT, 180), out) == 1);
  CHECK(out[0].action == Action::Release && out[0].durationMs == 80);

  // A key with a long-press binding: Short only on an early release ...
  k.setPolicy(BTN_BACK, KeyPolicy{1000, 0});
  CHECK(k.feed(key(Action::Press, BTN_BACK, 200), out) == 1);
  CHECK(k.nextDueMs(200) == 1000);
  CHECK(k.feed(key(Action::Release, BTN_BACK, 450), out) == 2);
  CHECK(out[1].action == Action::Short && out[1].durationMs == 250);
  // ... else Long at longMs while held, and the release is only a release.
  CHECK(k.feed(key(Action::Press, BTN_BACK, 2000), out) == 1);
  Event e;
  CHECK(!k.due(2999, e));
  CHECK(k.due(3005, e) && e.action == Action::Long && e.tMs == 3000 && e.durationMs == 1000);
  CHECK(!k.due(3500, e));
  CHECK(k.feed(key(Action::Release, BTN_BACK, 3600), out) == 1);

  // Repeat (e.g. a volume key): Long, then Repeat every repeatMs.
  k.setPolicy(BTN_UP, KeyPolicy{400, 100});
  k.feed(key(Action::Press, BTN_UP, 0), out);
  CHECK(k.due(400, e) && e.action == Action::Long);
  CHECK(k.nextDueMs(400) == 100);
  CHECK(k.due(500, e) && e.action == Action::Repeat && e.tMs == 500);
  CHECK(k.due(650, e) && e.action == Action::Repeat && e.tMs == 600);
  k.feed(key(Action::Release, BTN_UP, 660), out);
  CHECK(k.nextDueMs(660) == kForever);
}

static void testTouchClassifier() {
  TouchClassifier t;  // InputManager's 3.97" thresholds
  Event out[2];
  t.feed(touch(Action::Down, 100, 100, 0), out);
  t.feed(touch(Action::Move, 110, 104, 30), out);
  CHECK(t.feed(touch(Action::Up, 112, 104, 80), out) == 2);
  CHECK(out[1].action == Action::Tap && out[1].x == 100 && out[1].durationMs == 80);

  t.feed(touch(Action::Down, 100, 100, 1000), out);
  CHECK(t.feed(touch(Action::Up, 300, 110, 1200), out) == 2);
  CHECK(out[1].action == Action::Swipe && out[1].x2 == 300);

  // A slow drag past the swipe window: neither tap nor swipe.
  t.feed(touch(Action::Down, 100, 100, 2000), out);
  CHECK(t.feed(touch(Action::Up, 300, 100, 3000), out) == 1);

  // Stationary hold: LongPress while down, no Tap on lift.
  t.feed(touch(Action::Down, 50, 50, 4000), out);
  Event e;
  CHECK(t.nextDueMs(4000) == 500);
  CHECK(!t.due(4499, e));
  CHECK(t.due(4500, e) && e.action == Action::LongPress && e.x == 50);
  CHECK(t.feed(touch(Action::Up, 52, 50, 4800), out) == 1);
}

static void testPump() {
  std::deque<Event> q;
  uint32_t clock = 0;
  EventPump pump;
  pump.keys.setPolicy(BTN_POWER, KeyPolicy{1000, 0});
  const auto recv = [&](Event& e, uint32_t waitMs) {
    if (q.empty() || q.front().tMs > clock + (waitMs == kForever ? 1000000u : waitMs)) {
      clock += waitMs == kForever ? 0 : waitMs;
      return false;
    }
    e = q.front();
    q.pop_front();
    if (e.tMs > clock) clock = e.tMs;
    return true;
  };
  const auto now = [&] { return clock; };
  q.push_back(key(Action::Press, BTN_RIGHT, 5));
  Event e;
  CHECK(pump.poll(e, 50, recv, now) && e.action == Action::Press && e.code == BTN_RIGHT);
  CHECK(pump.poll(e, 0, recv, now) && e.action == Action::Short);  // same wake-up, already queued
  CHECK(!pump.poll(e, 0, recv, now));
  q.push_back(key(Action::Press, BTN_POWER, 100));
  CHECK(pump.poll(e, 200, recv, now) && e.action == Action::Press);
  CHECK(pump.nextDueMs(clock) == 1000 - (clock - 100));
  // No event arrives: the pump wakes by itself when the power key's Long falls due.
  CHECK(pump.poll(e, kForever, recv, now) && e.action == Action::Long && e.tMs == 1100);
  CHECK(clock >= 1100);
}

static EventFrame::Config board() {
  EventFrame::Config c;
  c.caps.touch = true;
  c.caps.homeKey = true;
  c.caps.touchWidth = 1216;
  c.caps.touchHeight = 684;
  c.touch.tapSlopPx = 35;
  c.touch.swipeMinPx = 76;
  return c;
}

// The SiFli board's default key map (boardKeyMapSifliGyd7n6).
static void testSifliKeyMap() {
  EventFrame f;
  f.configure(boardKeyMapSifliGyd7n6(board()));
  // KEY1 short with shortPwrBtn != Sleep: a Confirm click on release, no power edge.
  f.push(key(Action::Press, BTN_POWER, 10));
  f.latch(20);
  CHECK(!f.wasAnyPressed() && !f.isPressed(BTN_POWER) && f.nextSampleMs() == 10);
  f.push(key(Action::Release, BTN_POWER, 150));
  f.latch(160);
  CHECK(f.wasPressed(BTN_CONFIRM) && f.wasReleased(BTN_CONFIRM) && !f.wasPressed(BTN_POWER));
  CHECK(!f.isPressed(BTN_CONFIRM) && f.getHeldTime() == 140);
  f.latch(170);
  CHECK(!f.wasAnyPressed() && !f.wasAnyReleased());
  // KEY1 long: the power key from 400 ms on, held time from the press.
  f.push(key(Action::Press, BTN_POWER, 1000));
  f.latch(1300);
  CHECK(!f.isPressed(BTN_POWER));
  f.latch(1400);
  CHECK(f.wasPressed(BTN_POWER) && f.isPressed(BTN_POWER) && f.getPowerButtonHeldTime() == 400);
  f.push(key(Action::Release, BTN_POWER, 2500));
  f.latch(2501);
  CHECK(f.wasReleased(BTN_POWER) && !f.wasPressed(BTN_CONFIRM) && f.getPowerButtonHeldTime() == 1500);
  // KEY1 with shortPwrBtn == Sleep: the power key from the press (lock/wake).
  f.setSharedConfirmPowerShortPressEmitsPower(true);
  f.push(key(Action::Press, BTN_POWER, 3000));
  f.latch(3001);
  CHECK(f.wasPressed(BTN_POWER) && f.isPressed(BTN_POWER));
  f.push(key(Action::Release, BTN_POWER, 3100));
  f.latch(3101);
  CHECK(f.wasReleased(BTN_POWER) && !f.wasPressed(BTN_CONFIRM));
  f.setSharedConfirmPowerShortPressEmitsPower(false);
  // KEY2 short: Up click on release; KEY3: Down on its press edge as before.
  f.push(key(Action::Press, BTN_UP, 4000));
  f.latch(4010);
  CHECK(!f.wasAnyPressed());
  f.push(key(Action::Release, BTN_UP, 4120));
  f.latch(4121);
  CHECK(f.wasPressed(BTN_UP) && f.wasReleased(BTN_UP) && !f.wasPressed(BTN_CONFIRM));
  f.push(key(Action::Press, BTN_DOWN, 4200));
  f.latch(4201);
  CHECK(f.wasPressed(BTN_DOWN) && f.isPressed(BTN_DOWN));
  f.push(key(Action::Release, BTN_DOWN, 4300));
  f.latch(4301);
  CHECK(f.wasReleased(BTN_DOWN));
  // KEY2 long: the AI key (BTN_CONFIRM) held from 500 ms until release, no Up.
  f.push(key(Action::Press, BTN_UP, 5000));
  f.latch(5400);
  CHECK(!f.wasAnyPressed());
  f.latch(5500);
  CHECK(f.wasPressed(BTN_CONFIRM) && f.isPressed(BTN_CONFIRM) && !f.isPressed(BTN_UP));
  f.latch(7000);
  CHECK(f.isPressed(BTN_CONFIRM) && !f.wasPressed(BTN_CONFIRM));
  f.push(key(Action::Release, BTN_UP, 7200));
  f.latch(7201);
  CHECK(f.wasReleased(BTN_CONFIRM) && !f.isPressed(BTN_CONFIRM) && !f.wasPressed(BTN_UP) && !f.wasReleased(BTN_UP));
  CHECK(f.nextSampleMs() == kForever);
}

static void testFrame() {
  EventFrame f;
  f.configure(board());
  // A press and its release in the same pass: a press frame, then a release frame.
  f.push(key(Action::Press, BTN_CONFIRM, 10));
  f.push(key(Action::Release, BTN_CONFIRM, 60));
  f.latch(70);
  CHECK(f.wasPressed(BTN_CONFIRM) && !f.wasReleased(BTN_CONFIRM) && f.isPressed(BTN_CONFIRM));
  CHECK(f.nextSampleMs() == 0);
  f.latch(71);
  CHECK(!f.wasPressed(BTN_CONFIRM) && f.wasReleased(BTN_CONFIRM) && !f.isPressed(BTN_CONFIRM));
  CHECK(f.getHeldTime() == 50);
  CHECK(f.nextSampleMs() == kForever);
  f.latch(80);
  CHECK(!f.wasAnyPressed() && !f.wasAnyReleased());

  // Power key held: level, held time from its own press, 10 ms passes while held.
  f.push(key(Action::Press, BTN_POWER, 100));
  f.latch(101);
  CHECK(f.isPressed(BTN_POWER) && f.nextSampleMs() == 10);
  f.latch(1101);
  CHECK(f.getPowerButtonHeldTime() == 1001 && !f.wasPressed(BTN_POWER));
  f.push(key(Action::Release, BTN_POWER, 3200));
  f.latch(3201);
  CHECK(f.wasReleased(BTN_POWER) && f.getPowerButtonHeldTime() == 3100);
  const auto src = f.buttonSources();
  CHECK(src.supported && src.physical == 0);

  // Touch tap at the touch-down point, normalized to the panel-native frame.
  float x = 0, y = 0, x2 = 0, y2 = 0;
  unsigned long held = 0;
  f.push(touch(Action::Down, 608, 342, 4000));
  f.latch(4001);
  CHECK(f.wasTouchDown(x, y) && f.wasTouchActivity());
  CHECK(f.wasTouchPressed() && f.isTouchPressed() && f.wasTouchPressedAt(x, y));  // FreeInkUIInputManager's reads
  CHECK(f.getTouchPoint().valid && f.getTouchPoint().x == 608 && f.getTouchPoint().y == 342);
  CHECK(f.isTouchTapCandidate(x, y, held) && held == 1);
  f.push(touch(Action::Move, 620, 350, 4030));
  f.push(touch(Action::Up, 640, 350, 4080));
  f.latch(4081);
  CHECK(f.wasTouchTap(x, y) && f.wasTouchReleased() && f.lastTouchHeldMs() == 80);
  CHECK(!f.isTouchPressed() && !f.wasTouchPressed() && !f.getTouchPoint().valid && f.getTouchPoint().x == 640);
  CHECK(x > 0.49f && x < 0.51f && y > 0.49f && y < 0.51f);
  CHECK(!f.wasSwipe(x, y, x2, y2));

  // Swipe.
  f.push(touch(Action::Down, 100, 300, 5000));
  f.push(touch(Action::Move, 300, 300, 5100));
  f.latch(5101);
  CHECK(!f.isTouchTapCandidate(x, y, held));
  f.push(touch(Action::Up, 600, 310, 5200));
  f.latch(5201);
  CHECK(f.wasSwipe(x, y, x2, y2) && !f.wasTouchTap(x, y) && x2 > x);

  // Long press fires while down; suppressTouchContact() hides the rest of the contact, then clears.
  f.push(touch(Action::Down, 50, 50, 6000));
  f.latch(6001);
  f.latch(6400);
  CHECK(!f.wasTouchLongPress(x, y));
  f.latch(6501);
  CHECK(f.wasTouchLongPress(x, y));
  f.suppressTouchContact();
  f.latch(6600);
  CHECK(!f.wasTouchLongPress(x, y) && !f.isTouchHeldAt(x, y));
  f.push(touch(Action::Up, 50, 50, 6700));
  f.latch(6701);
  CHECK(!f.wasTouchTap(x, y) && !f.wasTouchReleased());
  f.push(touch(Action::Down, 70, 70, 6800));
  f.push(touch(Action::Up, 70, 70, 6850));
  f.latch(6900);
  CHECK(f.wasTouchDown(x, y));
  f.latch(6901);
  CHECK(f.wasTouchTap(x, y));

  // Home key: press edge, tap on a short release, long at 700 ms (then no tap).
  f.push(key(Action::Press, BTN_HOME, 7000));
  f.latch(7001);
  CHECK(f.wasHomeKeyPressed());
  f.push(key(Action::Release, BTN_HOME, 7100));
  f.latch(7101);
  CHECK(f.wasHomeKeyTapped() && !f.wasHomeKeyLongPressed());
  f.push(key(Action::Press, BTN_HOME, 8000));
  f.latch(8001);
  f.latch(8701);
  CHECK(f.wasHomeKeyLongPressed());
  f.push(key(Action::Release, BTN_HOME, 9000));
  f.latch(9001);
  CHECK(!f.wasHomeKeyTapped());

  // USB plug.
  Event u;
  u.kind = Kind::Usb;
  u.action = Action::On;
  u.tMs = 9500;
  f.push(u);
  f.latch(9501);
  CHECK(f.isUsbConnected() && f.wasUsbStateChanged());
  f.latch(9502);
  CHECK(f.isUsbConnected() && !f.wasUsbStateChanged());

  // Derived and Wake events are not frame input.
  Event d = key(Action::Short, BTN_LEFT, 9600);
  d.flags = kDerived;
  f.push(d);
  f.latch(9601);
  CHECK(!f.wasAnyPressed());
}

// The host backend end to end: another thread posts a press, poll() wakes, the loop dispatches + updates.
static void testHostBackend() {
  configureHost(board());
  resetHost();
  CHECK(caps().events && caps().touch);
  WakeSource ws[2];
  CHECK(wakeSources(ws, 2) == 1 && ws[0].code == BTN_POWER && ws[0].deep);
  CHECK(setKeyPolicy(BTN_RIGHT, KeyPolicy{}) && keyPolicy(BTN_RIGHT).longMs == 0);
  Event e;
  CHECK(!poll(e, 0));
  const auto t0 = std::chrono::steady_clock::now();
  std::thread driver([] {
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    post(key(Action::Press, BTN_RIGHT, 0));
  });
  CHECK(poll(e, 2000) && e.kind == Kind::Key && e.action == Action::Press && (e.flags & kInjected));
  const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0);
  driver.join();
  std::printf("host poll woke %lld ms after the wait began (post at 30 ms)\n", static_cast<long long>(waited.count()));
  CHECK(waited.count() >= 25 && waited.count() < 200);
  dispatch(e);
  update();  // drains the Short the pump queued, then latches
  CHECK(wasPressed(BTN_RIGHT) && isPressed(BTN_RIGHT) && wasAnyPressed());
  CHECK(nextSampleMs() == 10);
  post(key(Action::Release, BTN_RIGHT, 0));
  update();
  CHECK(wasReleased(BTN_RIGHT) && !isPressed(BTN_RIGHT));
  CHECK(nextSampleMs() == kForever);
}

int main() {
  testKeyClassifier();
  testTouchClassifier();
  testPump();
  testFrame();
  testSifliKeyMap();
  testHostBackend();
  if (failures) {
    std::printf("%d failure(s)\n", failures);
    return 1;
  }
  std::printf("bobo::input host test: all passed\n");
  return 0;
}
