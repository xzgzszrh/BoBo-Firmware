// bobo-hal: input - keys, touch, power key, USB plug, lid.
//
//
// Two layers, both chosen at compile time like the rest of bobo-hal (no virtual functions, no run-time
// platform switch, values from the backend):
//
//   Event layer   what the drivers saw, in order, with the time they saw it: poll(Event&, waitMs) blocks on
//                 the backend's queue. Keys come as Press / Release (debounced contact edges) plus the
//                 classified Short / Long / Repeat of the per-key policy (KeyPolicy); touch as Down / Move /
//                 Up plus Tap / LongPress / Swipe; the USB plug and a lid (hall sensor) as On / Off.
//                 The firmware's event-driven loop (BOBO_EVENT_LOOP, src/main.cpp) sleeps in poll() until an
//                 event or its nearest deadline.
//   Frame layer   what one pass of the firmware loop reads: update() latches everything since the previous
//                 pass, then wasPressed / wasReleased / isPressed / getHeldTime / wasTouchTap / wasSwipe ...
//                 answer for that pass (one-shot edges, current levels). This is the surface the business
//                 code consumes today (MappedInputManager, main.cpp, the themes); `Device` is the object
//                 behind it and device() the board's one instance.
//
// Low latency (the user's ~1 s key-to-UI complaint on the SiFli prototype): a key without a long-press
// binding must act on its PRESS edge. Both layers allow it:
//   - frame layer: wasPressed(k) is the debounced press edge, reported in the pass that samples it - never
//     held back for a long-press window. Screens choose the edge per call (the reader turns pages on
//     wasPressed when long-press actions are off, ReaderUtils::detectPageTurn).
//   - event layer: KeyPolicy per key. longMs == 0 (the default): Short follows Press at once, in the same
//     poll() wake-up. longMs > 0: Short on a Release before longMs, else Long at longMs while still held
//     (then Repeat every repeatMs if set). Only keys a screen binds a long press to wait.
//
// Key codes: the board-neutral roles below, the same numbers as InputManager::BTN_* / HalGPIO::BTN_* (bit
// positions in every key mask). A board maps its physical keys onto them (tables below).
//
// ---- Event layer types -------------------------------------------------------------------------------------
//   Kind    Key | Touch | Usb | Lid | Wake
//   Action  Key:   Press, Release, Short, Long, Repeat
//           Touch: Down, Move, Up, Tap, LongPress, Swipe   (Tap/LongPress/Swipe: x,y = touch-down point;
//                                                           Swipe: x2,y2 = lift point)
//           Usb:   On = plugged, Off = unplugged;  Lid: On = closed, Off = opened
//           Wake:  None - "an input line moved, sample now" (backends whose drivers are sampled, ESP32)
//   Event   { tMs, kind, action, code, flags, x, y, x2, y2, durationMs }
//           tMs: bobo::os::now_ms() when the driver saw it (interrupt / sample time), not when it was read.
//           code: Key = BTN_*; Touch = contact (0 = primary); Wake = the backend's line number.
//           x, y: touch in panel-native pixels (the frame's own orientation; caps().touchWidth/Height).
//           durationMs: Release/Short/Long/Repeat = time held so far; Up/Tap/LongPress/Swipe = contact time.
//
// ---- Functions (namespace bobo::input) -----------------------------------------------------------------------
//   events      poll(Event&, waitMs) -> bool   oldest event, waiting up to waitMs (kForever: no limit; 0: none)
//               post(const Event&) -> bool     queue an event from another task / a test (flags |= kInjected)
//               dispatch(const Event&)         hand an event poll() returned to the frame layer (next update())
//               setKeyPolicy(key, KeyPolicy) -> bool, keyPolicy(key)
//               nextSampleMs() -> uint32_t      how soon the frame layer must be sampled again although no
//                                               event arrives (debounce settling, held-key thresholds);
//                                               kForever: only an event needs a new pass
//   board       caps() -> Caps; wakeSources(WakeSource*, n) -> count
//               boardHasTouch(), boardHasHomeKey()  what the board profile declares (valid before begin())
//               armLightSleep()  only with BOBO_PM_LIGHT_SLEEP=1 (off by default; see the switch below)
//   frame       begin(); update(); device() -> Device&
//               isPressed(k), wasPressed(k), wasReleased(k), wasAnyPressed(), wasAnyReleased()
//               getHeldTime() (first press .. last release of the current/last chord), getPowerButtonHeldTime()
//               rawInputActive()   a contact closed / touch interrupt pending right now (no debounce)
//               hasTouch(), hasHomeKey(), hasEdgeSideButtons()   (the touch controller answered at begin())
//               wasTouchActivity(), lastTouchHeldMs()
//               isUsbConnected(), wasUsbStateChanged()
//               setSharedConfirmPowerShortPressEmitsPower(bool)  (boards wiring Confirm and Power together)
//               verifyPowerButtonWakeup(), getWakeupReason() -> WakeupReason
//               devPress(k, holdMs)   development builds only (BOBO_DEV_TOOLS): a synthetic contact
//   Device members (the per-pass touch queries MappedInputManager uses; every backend's Device has them):
//               update, isPressed/wasPressed/wasReleased(uint8_t) const, wasAnyPressed/Released,
//               buttonSources() -> SourceFrame {physical, other, previousOther, supported, reliable,
//               pending, systemTouch}, getHeldTime, getPowerButtonHeldTime, hasTouch, hasHomeKey,
//               wasHomeKeyPressed/Tapped/LongPressed, wasCapacitivePagePressed, isCapacitivePagePressed(k),
//               wasTouchTap(nx, ny), wasTouchDown(nx, ny), wasTouchReleased, isTouchTapCandidate(nx, ny, ms),
//               isTouchHeldAt(nx, ny), wasTouchLongPress(nx, ny), suppressTouchContact, lastTouchHeldMs,
//               wasSwipe(nxs, nys, nxe, nye), wasTouchActivity   (nx, ny: 0..1 of the panel-native frame)
//
// ---- Backends ---------------------------------------------------------------------------------------------------
//   ESP32 (lib/bobo-hal/esp32/bobo_backend/input*.h): Device IS HalGPIO (lib/hal) and every frame function the
//     HalGPIO call it stands for, always inlined - converted call sites compile to the calls they replaced.
//     Sampling, debounce, touch classification stay in freeink-sdk InputManager (hot paths stay as they were). The event
//     layer is a Wake-only wait: poll() returns when one of the board's input lines changes level (expander
//     INT, BOOT, power key, touch INT) or the timeout passes; the loop's next update() reads the keys.
//   SiFli (bobo-sifli hal backend): a real queue (touch thread + button service callbacks), Device =
//     the portable EventFrame (<bobo/input_frame.h>) fed by it; KeyClassifier/TouchClassifier
//     (<bobo/input_classify.h>) turn Press/Release/Down/Move/Up into Short/Long/Repeat/Tap/LongPress/Swipe.
//   Host (lib/bobo-hal/host): with a test's <HalGPIO.h> stub on the include path, Device = that stub (the
//     MappedInputManager suites); otherwise EventFrame over an in-memory queue (host/bobo_input_host.cpp).
//
// ---- Board map ----------------------------------------------------------------------------------------------------
//   role          3.97" Metalio E-Ink 4 (S3)       4.7" Metalio E-Ink 4 Plus (S31)   SiFli SF32LB57 EPD (gyd7n6)
//   BTN_CONFIRM   BOOT GPIO0 (also the AI key)     BOOT GPIO61 (also the AI key)     -
//   BTN_UP/DOWN   volume +/- on TCA9555 0x20       volume +/- on TCA9555             KEY2 / KEY3: ADC buttons, channel 6
//                 (INT -> GPIO2)                   (INT -> GPIO2, shared w/ SC7A20H)   ("bat1"), one ladder for 3 keys
//   BTN_POWER     GPIO3 (active low)               power key on TCA9555              KEY1 = PA34 (+ ADC ladder),
//                                                                                       interrupt; platform buttons.c
//   BTN_BACK      - (touch: left-edge swipe,       - (same)                          - (KEY1 short press = Back in
//     LEFT/RIGHT    header back tap)                                                     the SiFli shell today)
//   touch         CST816S I2C 0x15, SDA41/SCL42,   FT6336U (FT5x06 driver),          FT5446 on I2C2, TOUCH_IRQ_PIN=2,
//                 INT GPIO1 (ISR flag)             INT GPIO5, 1216x684 native        rt_device "touch" (drv_touch)
//   home key      none (GT911 boards only)         none                              none
//   cover keys    -                                three cover-glass keys (FT6336U)  -
//   USB plug      PMIC/battery sampler (no pin)    BQ27220 charging state (no pin)   VBUS detect PA6 (charger)
//   lid / hall    none                             none                              none (reference board)
//   wake (T2)     power key GPIO3 (ext1)           power key via TCA9555 INT GPIO2   KEY1 PA34 only - the
//                 deep sleep = reset               deep sleep = reset                 only wake pin; touch is NOT
//                                                                                     a wake source (board_pm.c)
//   wake (T1)     none armed (no esp_pm light      none armed                        LIGHT sleep after 2 ms idle:
//                 sleep; BOBO_PM_LIGHT_SLEEP=0)                                       KEY1, touch IRQ, LPTIM
#pragma once

#include <bobo/hal.h>

#include <cstddef>
#include <cstdint>

// The event-driven firmware loop (src/main.cpp loop(): poll() until the nearest deadline instead of fixed
// 10 / 50 ms sleeps). Off by default: with 0 the firmware is the same binary as with the fixed-delay loop.
#ifndef BOBO_EVENT_LOOP
#define BOBO_EVENT_LOOP 0
#endif

// Automatic light sleep while the event-driven loop waits (ESP32: esp_pm auto light sleep, the T1 power tier;
// SiFli: rt_pm idle sleep is the platform's own behaviour). OFF, and no build of
// the firmware turns it on: it is the switch for the power work, which first has to settle the open points
// (sdkconfig PM + tickless idle, GPIO wake on every input line,
// HalPowerManager's setCpuFrequencyMhz() vs PM locks, the USB-CDC console, Wi-Fi modem sleep, the EPD rails,
// and idle current / key latency measured on both boards). Needs BOBO_EVENT_LOOP=1.
#ifndef BOBO_PM_LIGHT_SLEEP
#define BOBO_PM_LIGHT_SLEEP 0
#endif
#if BOBO_PM_LIGHT_SLEEP && !BOBO_EVENT_LOOP
#error "BOBO_PM_LIGHT_SLEEP=1 needs BOBO_EVENT_LOOP=1"
#endif

namespace bobo::input {

// ---- key codes ------------------------------------------------------------------------------------------------
inline constexpr uint8_t BTN_BACK = 0;
inline constexpr uint8_t BTN_CONFIRM = 1;
inline constexpr uint8_t BTN_LEFT = 2;
inline constexpr uint8_t BTN_RIGHT = 3;
inline constexpr uint8_t BTN_UP = 4;
inline constexpr uint8_t BTN_DOWN = 5;
inline constexpr uint8_t BTN_POWER = 6;
inline constexpr uint8_t BTN_HOME = 7;  // capacitive Home key below the panel (event layer; frame: wasHomeKey*)
inline constexpr uint8_t kKeyCount = 8;

inline constexpr uint32_t kForever = 0xffffffffu;

// ---- events ---------------------------------------------------------------------------------------------------
enum class Kind : uint8_t { None = 0, Key, Touch, Usb, Lid, Wake };
enum class Action : uint8_t {
  None = 0,
  Press, Release, Short, Long, Repeat,      // Key
  Down, Move, Up, Tap, LongPress, Swipe,    // Touch
  On, Off,                                  // Usb (plugged / unplugged), Lid (closed / opened)
};

inline constexpr uint8_t kInjected = 1u << 0;   // Event::flags: post()ed, not seen by a driver
inline constexpr uint8_t kDerived = 1u << 1;    // Event::flags: classified from earlier events (Short, Tap ...)

struct Event {
  uint32_t tMs = 0;
  Kind kind = Kind::None;
  Action action = Action::None;
  uint8_t code = 0;
  uint8_t flags = 0;
  int16_t x = 0, y = 0;
  int16_t x2 = 0, y2 = 0;
  uint32_t durationMs = 0;
};

// Per-key press policy of the event layer (see the top of this file).
struct KeyPolicy {
  uint16_t longMs = 0;    // 0: no long press bound - Short on the press edge
  uint16_t repeatMs = 0;  // > 0 with longMs > 0: Repeat every repeatMs once Long fired, while held
};

// ---- board ----------------------------------------------------------------------------------------------------
struct Caps {
  uint8_t keys = 0;              // bit (1 << BTN_*) per key role the board has
  bool touch = false;            // a touch controller answered
  bool multiTouch = false;
  bool homeKey = false;          // capacitive Home key (BTN_HOME)
  bool edgeSideButtons = false;  // page keys on the left/right screen edges (side hints, list steps)
  bool usbDetect = false;        // Usb events / isUsbConnected() mean something
  bool lid = false;              // a lid / hall sensor (Lid events)
  bool events = false;           // poll() delivers Key/Touch events; false: Wake only (sampled drivers)
  // A dedicated AI key: BTN_CONFIRM is a key of its own that ActivityManager's AI-key router owns (Metalio BOOT).
  // false: no AI key, or the AI key is a role of another key (SiFli gyd7n6: KEY2's hold). Boards without one get
  // Up + Down together for the arc quick menu.
  bool aiKey = false;
  uint16_t touchWidth = 0, touchHeight = 0;  // panel-native touch coordinate range (x < width, y < height)
};

// Which inputs bring the device back from a sleep tier:
// light = T1 (RAM kept, instant), deep = T2/T3 (ESP32: a reset; SiFli DEEP keeps RAM).
struct WakeSource {
  Kind kind = Kind::None;
  uint8_t code = 0;   // Key: BTN_*
  bool light = false;
  bool deep = false;
};

// ---- event layer ----------------------------------------------------------------------------------------------
BOBO_INLINE bool poll(Event& event, uint32_t waitMs);
BOBO_INLINE bool post(const Event& event);
BOBO_INLINE void dispatch(const Event& event);
BOBO_INLINE bool setKeyPolicy(uint8_t key, KeyPolicy policy);  // false: the backend has no event-layer keys
BOBO_INLINE KeyPolicy keyPolicy(uint8_t key);
BOBO_INLINE uint32_t nextSampleMs();

// ---- board ----------------------------------------------------------------------------------------------------
BOBO_INLINE Caps caps();
BOBO_INLINE size_t wakeSources(WakeSource* out, size_t max);
BOBO_INLINE bool boardHasTouch();
BOBO_INLINE bool boardHasHomeKey();
#if BOBO_PM_LIGHT_SLEEP
// Arm the light-sleep wake lines (the wakeSources() with `light`) and let the idle task sleep between passes.
// false: not armed (the build lacks the platform's PM support). Only with BOBO_PM_LIGHT_SLEEP=1 (off).
BOBO_INLINE bool armLightSleep();
#endif

}  // namespace bobo::input

// Types from the backend: Device, SourceFrame, WakeupReason {PowerButton, AfterFlash, AfterUSBPower, Other}
// - and the definitions of the functions above plus the frame-layer functions listed at the top.
#include <bobo_backend/input.h>
