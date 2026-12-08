// bobo-hal host backend for <bobo/input.h> (PC unit tests). Two modes, chosen by what the test puts on the
// include path (override with -DBOBO_INPUT_HOST_HALGPIO=0/1):
//
//   1. The test has its own <HalGPIO.h> stub (the MappedInputManager suites: test/haptics/stubs, s4_buttons,
//      or lib/hal's real HalGPIO over the InputManager metalio stubs): Device = that HalGPIO, and every frame
//      function forwards to device() - a template, so a stub needs only the members its code under test calls,
//      and device() only exists if the test defines it (it is declared here, never defined).
//   2. Otherwise: the portable EventFrame (<bobo/input_frame.h>) over an in-memory queue with the portable
//      classifiers - the same code an event-queue backend (SiFli) runs. Defaults in
//      lib/bobo-hal/host/bobo_input_host.cpp (weak, like bobo_hal_host.cpp): post() from any thread,
//      poll() with real waits, device() = one EventFrame. Build: add lib/bobo-hal/host/bobo_input_host.cpp.
#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>

#if !defined(BOBO_INPUT_HOST_HALGPIO)
#if __has_include(<HalGPIO.h>)
#define BOBO_INPUT_HOST_HALGPIO 1
#else
#define BOBO_INPUT_HOST_HALGPIO 0
#endif
#endif

#if BOBO_INPUT_HOST_HALGPIO

#include <HalGPIO.h>

namespace bobo::input {

using Device = ::HalGPIO;
Device& device();  // the test defines it when its code calls the functions below

namespace detail {
template <class D>
inline D& dev() {
  return static_cast<D&>(device());
}
}  // namespace detail

#define BOBO_INPUT_HOST_FORWARD(name)                          \
  template <class D = Device, class... A>                      \
  inline decltype(auto) name(A&&... a) {                       \
    return detail::dev<D>().name(std::forward<A>(a)...);       \
  }
BOBO_INPUT_HOST_FORWARD(begin)
BOBO_INPUT_HOST_FORWARD(update)
BOBO_INPUT_HOST_FORWARD(isPressed)
BOBO_INPUT_HOST_FORWARD(wasPressed)
BOBO_INPUT_HOST_FORWARD(wasReleased)
BOBO_INPUT_HOST_FORWARD(wasAnyPressed)
BOBO_INPUT_HOST_FORWARD(wasAnyReleased)
BOBO_INPUT_HOST_FORWARD(getHeldTime)
BOBO_INPUT_HOST_FORWARD(getPowerButtonHeldTime)
BOBO_INPUT_HOST_FORWARD(rawInputActive)
BOBO_INPUT_HOST_FORWARD(hasTouch)
BOBO_INPUT_HOST_FORWARD(hasHomeKey)
BOBO_INPUT_HOST_FORWARD(hasEdgeSideButtons)
BOBO_INPUT_HOST_FORWARD(wasTouchActivity)
BOBO_INPUT_HOST_FORWARD(lastTouchHeldMs)
BOBO_INPUT_HOST_FORWARD(isUsbConnected)
BOBO_INPUT_HOST_FORWARD(wasUsbStateChanged)
BOBO_INPUT_HOST_FORWARD(setSharedConfirmPowerShortPressEmitsPower)
BOBO_INPUT_HOST_FORWARD(verifyPowerButtonWakeup)
BOBO_INPUT_HOST_FORWARD(getWakeupReason)
BOBO_INPUT_HOST_FORWARD(devPress)
#undef BOBO_INPUT_HOST_FORWARD

}  // namespace bobo::input

#else  // EventFrame over an in-memory queue

#include <bobo/input_classify.h>
#include <bobo/input_frame.h>

namespace bobo::input {

using Device = EventFrame;
Device& device();  // bobo_input_host.cpp: one EventFrame (weak)

inline void begin() { device().begin(); }
inline void update() { device().update(); }
inline bool isPressed(uint8_t key) { return device().isPressed(key); }
inline bool wasPressed(uint8_t key) { return device().wasPressed(key); }
inline bool wasReleased(uint8_t key) { return device().wasReleased(key); }
inline bool wasAnyPressed() { return device().wasAnyPressed(); }
inline bool wasAnyReleased() { return device().wasAnyReleased(); }
inline unsigned long getHeldTime() { return device().getHeldTime(); }
inline unsigned long getPowerButtonHeldTime() { return device().getPowerButtonHeldTime(); }
inline bool rawInputActive() { return device().rawInputActive(); }
inline bool hasTouch() { return device().hasTouch(); }
inline bool hasHomeKey() { return device().hasHomeKey(); }
inline bool hasEdgeSideButtons() { return device().hasEdgeSideButtons(); }
inline bool wasTouchActivity() { return device().wasTouchActivity(); }
inline unsigned long lastTouchHeldMs() { return device().lastTouchHeldMs(); }
inline bool isUsbConnected() { return device().isUsbConnected(); }
inline bool wasUsbStateChanged() { return device().wasUsbStateChanged(); }
inline void setSharedConfirmPowerShortPressEmitsPower(bool on) { device().setSharedConfirmPowerShortPressEmitsPower(on); }
inline bool verifyPowerButtonWakeup() { return device().verifyPowerButtonWakeup(); }
inline WakeupReason getWakeupReason() { return device().getWakeupReason(); }
inline void devPress(uint8_t key, uint32_t holdMs) { device().devPress(key, holdMs); }

// Host only: the board the tests pretend to be (EventFrame config + caps()), and an empty queue.
void configureHost(const EventFrame::Config& config);
void resetHost();

}  // namespace bobo::input

#endif
