#include <GfxRenderer.h>
#include <Wire.h>
#include <algorithm>
#include <cassert>
#include <cstdio>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"

// bobo::time: MappedInputManager.cpp's clock is the InputManager host stubs' fake one.
namespace bobo::time { unsigned long millis() { return ::millis(); } }
namespace statusled { void update(bool) {} }  // no charging LED hardware in this input fixture

// InputManager reads the actual S3 register helper; for Plus fake the board
// driver boundary and drive the real plusKeys cache / FT6336 parser instead.
#if FREEINK_DEVICE_METALIO_EINK4PLUS
uint8_t portKeys = 0;
bool mplus_board_begin() { return true; }
void mplus_touch_reset() {}
bool mplus_try_read_keys(uint8_t* out) {
  *out = Wire.failExpander ? 0 : portKeys;
  return !Wire.failExpander;
}
#endif

namespace {
using B = MappedInputManager::Button;
GfxRenderer renderer;
MappedInputManager input(gpio, renderer);
uint32_t session = 71;
bool priority = false;
uint8_t hook = 0;
int tick() {
  fakeNow += 25;
  if (touchIsr) touchIsr();
  return input.updateWithPlaybackButtons(session, priority);
}
int settle() { assert(!tick()); return tick(); }
void rocker(bool up, bool down, bool power = false) {
#if FREEINK_DEVICE_METALIO_EINK4
  Wire.expander[1] = up ? 0xfe : 0xff;
  Wire.expander[0] = down ? 0x7f : 0xff;
  gpioLevels[3] = power ? LOW : HIGH;
#else
  portKeys = (up ? MPLUS_KEY_VOL_UP : 0) | (down ? MPLUS_KEY_VOL_DOWN : 0) | (power ? MPLUS_KEY_POWER : 0);
#endif
}
void cover(unsigned x, bool down) {
  const unsigned y = FREEINK_DEVICE_METALIO_EINK4 ? 900 : 1600;
  Wire.touch = {uint8_t(down), uint8_t(x >> 8), uint8_t(x), uint8_t(y >> 8), uint8_t(y)};
}
void noSide(bool up) {
  for (auto b : {up ? B::Up : B::Down, up ? B::NavPrevious : B::NavNext, up ? B::ScreenUp : B::ScreenDown,
                 up ? B::PageBack : B::PageForward}) {
    assert(!input.isPressed(b) && !input.wasPressed(b) && !input.wasReleased(b));
  }
}
}

int main() {
  std::fill(std::begin(gpioLevels), std::end(gpioLevels), HIGH);
#if FREEINK_DEVICE_METALIO_EINK4PLUS
  gpioLevels[MPLUS_IOEXP_INT_GPIO] = gpioLevels[MPLUS_TOUCH_INT_GPIO] = LOW;
#endif
  gpio.begin();
  InputManager::setButtonHook([] { return hook; });
  // Don't arm at boot from the initial idle-looking, not-yet-debounced frame.
  SETTINGS.backgroundPlaybackKeys = CrossPointSettings::PLAYBACK_KEYS_VOLUME;
  rocker(true, false); assert(!settle()); noSide(true);
  rocker(false, false); assert(!settle()); noSide(true);

  SETTINGS.backgroundPlaybackKeys = CrossPointSettings::PLAYBACK_KEYS_PAGE;
  SETTINGS.sideButtonLayout = CrossPointSettings::NEXT_PREV;
  rocker(true, false); assert(!settle()); assert(input.wasPressed(B::PageForward));
  rocker(false, false); assert(!settle()); assert(input.wasReleased(B::PageForward));
  SETTINGS.sideButtonLayout = CrossPointSettings::SIDE_BUTTONS_DISABLED;
  rocker(false, true); assert(!settle()); assert(input.wasPressed(B::NavNext) && !input.wasPressed(B::PageForward));
  rocker(false, false); assert(!settle()); assert(!input.wasReleased(B::PageBack));
  SETTINGS.sideButtonLayout = CrossPointSettings::PREV_NEXT;
  SETTINGS.backgroundPlaybackKeys = CrossPointSettings::PLAYBACK_KEYS_VOLUME;
  assert(!tick());
  rocker(false, true); assert(!settle()); noSide(false); assert(gpio.wasPressed(HalGPIO::BTN_DOWN));
  rocker(false, false); assert(settle() == -1); noSide(false); assert(!tick());

  // A cover PREV under physical + creates both its own edges. The original
  // aggregate GPIO sees no extra edge; only the real rocker can change volume.
  const unsigned prev = FREEINK_DEVICE_METALIO_EINK4 ? 400 : 200;
  rocker(true, false); assert(!settle()); noSide(true);
  cover(prev, true); assert(!settle()); assert(input.wasPressed(B::PageBack));
  assert(!gpio.wasPressed(HalGPIO::BTN_UP));
  cover(prev, false); assert(!settle()); assert(input.wasReleased(B::NavPrevious));
  rocker(false, false); assert(settle() == 1); noSide(true);
  // Inverse order: releasing + cannot release the overlapping cover key.
  cover(prev, true); assert(!settle()); assert(input.wasPressed(B::Up));
  rocker(true, false); assert(!settle()); assert(input.isPressed(B::Up) && !input.wasPressed(B::Up));
  rocker(false, false); assert(settle() == 1); assert(input.isPressed(B::PageBack) && !input.wasReleased(B::PageBack));
  cover(prev, false); assert(!settle()); assert(input.wasReleased(B::Up));
  // A one-second hidden hold is not a one-second cover key. Otherwise a
  // short cover press jumps a chapter via the reader's long-press policy.
  rocker(true, false); assert(!settle()); fakeNow += 1000; assert(!tick());
  cover(prev, true); assert(!settle()); assert(!input.wasLongPressed(B::PageBack, 500));
  cover(prev, false); assert(!settle()); assert(input.wasReleased(B::PageBack) && input.getHeldTime() < 500);
  rocker(false, false); assert(!settle()); noSide(true);
  // A real long cover press still fires once, with its own suppressed release.
  rocker(true, false); assert(!settle()); cover(prev, true); assert(!settle());
  rocker(false, false); assert(settle() == 1); fakeNow += 750; assert(!tick());
  assert(input.wasLongPressed(B::PageBack, 700) && !input.wasLongPressed(B::PageBack, 700));
  cover(prev, false); assert(!settle()); assert(input.consumeSuppressedRelease());
  // If capture hides a previously visible down, its suppressed up must not
  // consume the next independent cover release after the handover.
  session = 0; assert(!tick()); rocker(true, false); assert(!settle());
  input.swallowRelease(B::PageBack); session = 71; assert(!tick()); noSide(true);
  rocker(false, false); assert(!settle()); assert(!input.consumeSuppressedRelease());
  cover(prev, true); assert(!settle()); cover(prev, false); assert(!settle());
  assert(input.wasReleased(B::PageBack) && !input.consumeSuppressedRelease());
  hook = (1 << HalGPIO::BTN_DOWN); assert(!settle()); assert(input.wasPressed(B::Down));
  hook = 0; assert(!settle()); assert(input.wasReleased(B::PageForward));
  MappedInputManager::beginReplay(15); MappedInputManager::injectButtonRelease(B::Down);
  assert(!tick() && input.wasReleased(B::NavNext)); MappedInputManager::endReplay();

  // Both screenshot release orders. Unfiltered power/down survive the capture.
  for (bool powerFirst : {false, true}) {
    rocker(false, true); assert(!settle()); noSide(false);
    rocker(false, true, true); assert(!settle());
    assert(gpio.isPressed(HalGPIO::BTN_DOWN) && gpio.isPressed(HalGPIO::BTN_POWER));
    rocker(false, powerFirst, !powerFirst); assert(!settle()); noSide(false);
    rocker(false, false); assert(!settle()); noSide(false);
  }
  // BOOT and the user's short-power Confirm never become a side-key event.
  rocker(true, false); assert(!settle());
  gpioLevels[BoardConfig::ACTIVE.input.confirm] = LOW; assert(!settle()); assert(input.wasPressed(B::Confirm));
  gpioLevels[BoardConfig::ACTIVE.input.confirm] = HIGH; assert(!settle()); assert(input.wasReleased(B::Confirm));
  rocker(false, false); assert(!settle()); noSide(true);
  SETTINGS.shortPwrBtn = CrossPointSettings::SHORT_PWRBTN::PWR_CONFIRM;
  rocker(false, false, true); assert(!settle());
  rocker(false, false); assert(!settle()); assert(input.wasReleased(B::Confirm));

  // Normal/remap/control-center/deferred scans have one owner; no orphan up
  // or step crosses pause, ticket replacement, opt-out, or a priority boundary.
  for (unsigned boundary = 0; boundary < 5; ++boundary) {
    rocker(true, false); assert(!settle()); noSide(true);
    if (boundary == 0) session = 0;
    if (boundary == 1) ++session;
    if (boundary == 2) SETTINGS.backgroundPlaybackKeys = CrossPointSettings::PLAYBACK_KEYS_PAGE;
    if (boundary == 3) priority = true;
    if (boundary == 4) input.update(true);
    rocker(false, false); assert(!settle()); noSide(true);
    priority = false; session = 71; SETTINGS.backgroundPlaybackKeys = CrossPointSettings::PLAYBACK_KEYS_VOLUME;
    assert(!tick());
  }
  // A down which is still being debounced also belongs to the old owner.
  priority = true; rocker(true, false); assert(!tick() && gpio.buttonSources().pending);
  priority = false; assert(!tick()); noSide(true);
  rocker(false, false); assert(!settle()); noSide(true);
  priority = true;
  rocker(true, false); assert(!settle()); assert(input.wasPressed(B::Up));
  rocker(false, false); assert(!settle()); assert(input.wasReleased(B::Up));
  priority = false;
  rocker(false, true); assert(!settle());
  cover(80, true); assert(!tick());
  rocker(false, false); assert(!settle()); noSide(false);
  cover(80, false); assert(!tick()); assert(input.wasHomeGesture());
  SETTINGS.homeButtonDoubleTapAction = static_cast<uint8_t>(HomeButtonAction::ToggleFrontlight);
  SETTINGS.homeButtonLongPressAction = static_cast<uint8_t>(HomeButtonAction::ReaderMenu);
  cover(80, true); assert(!tick()); cover(80, false); assert(!tick());
  cover(80, true); assert(!tick()); cover(80, false); assert(!tick());
  assert(input.homeButtonAction() == HomeButtonAction::ToggleFrontlight);
  cover(80, true); assert(!tick()); fakeNow += 750; assert(!tick());
  assert(input.homeButtonAction() == HomeButtonAction::ReaderMenu);
  cover(80, false); assert(!tick()); assert(input.homeButtonAction() == HomeButtonAction::Ignore);
  // A read error is not a release, including the stale-key timeout on S3.
  rocker(true, false); assert(!settle()); Wire.failExpander = true;
  fakeNow += 151; assert(!settle()); assert(!gpio.buttonSources().reliable);
  Wire.failExpander = false; assert(!settle()); noSide(true);
  rocker(false, false); assert(!settle()); noSide(true);
  rocker(true, false); assert(!settle());
  rocker(false, false); assert(settle() == 1);
  // API 8: both physical rocker and capacitive cover reach the same Lua role, each exactly once.
  // Home/Power-as-OK stay system actions; only the AI router's explicit short OK may pass.
  using namespace bobo::svc;
  constexpr ButtonMask U = mask(ButtonKey::Up), C = mask(ButtonKey::Confirm);
  input.configureAppLending({});
  assert(input.logicalButtonMap().sources(U | C, AllGestures) == (U | C));
  assert(input.buttonPolicy().lendableGestures(ButtonKey::Confirm) == gestureBit(ButtonGesture::Short));
  input.setAppClaim(17, U | C, gestureBit(ButtonGesture::Short));
  assert(!tick() && input.appInputEpoch(17));
  ButtonEvent e{};
  rocker(true, false); assert(!settle()); assert(!input.hostedAppEdges(B::Up).pressed);
  rocker(false, false); assert(!settle()); assert(input.takeAppButton(17, e) && e.source == ButtonKey::Up);
  assert(!input.takeAppButton(17, e));
  cover(prev, true); assert(!settle()); assert(input.hostedAppEdges(B::Up).pressed);
  fakeNow += 520; assert(!tick()); assert(input.hostedAppEdges(B::Up).held);
  cover(prev, false); assert(!settle()); assert(input.hostedAppEdges(B::Up).released && !input.takeAppButton(17, e));
  rocker(false, false, true); assert(!settle()); rocker(false, false); assert(!settle());
  assert(input.wasReleased(B::Confirm) && !input.hostedAppEdges(B::Confirm).released);
  assert(!tick());
  MappedInputManager::injectButtonPress(B::Confirm, false); MappedInputManager::injectButtonRelease(B::Confirm);
  const auto ok = input.hostedAppEdges(B::Confirm); assert(ok.pressed && ok.released && !ok.held);
  assert(!input.hostedAppEdges(B::Confirm).pressed);
  std::puts(FREEINK_DEVICE_METALIO_EINK4 ? "S3 production input chain OK" : "Plus production input chain OK");
}
