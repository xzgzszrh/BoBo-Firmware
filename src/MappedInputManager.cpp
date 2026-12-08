#include "MappedInputManager.h"

#include <BoardConfig.h>
#include <FreeInkUICore.h>
#include <GfxRenderer.h>
#include <HalFrontlight.h>
#include <HalHaptics.h>

#include <algorithm>
#include <cstdlib>

#include "CrossPointSettings.h"
#include "components/HeaderBackTapTarget.h"
#include "components/UITheme.h"
#include "util/EdgeBack.h"
#include <bobo/time.h>
namespace fui = freeink::ui;

static void expireInjectedTap();

MappedInputManager::MappedInputManager(bobo::input::Device& gpio, const GfxRenderer& renderer) : gpio(gpio), renderer(renderer) {
  using namespace bobo::svc;
  buttons.setMapping(ButtonScene::Player, ButtonKey::Up, ButtonGesture::Short, ButtonAction::VolumeUp);
  buttons.setMapping(ButtonScene::Player, ButtonKey::Down, ButtonGesture::Short, ButtonAction::VolumeDown);
}

void MappedInputManager::update(const bool deferHomeButtonAction) const {
  // Synchronous transfer/capture loops own their input and never adjust volume.
  updateScan(0, true, deferHomeButtonAction);
}

int8_t MappedInputManager::updateWithPlaybackButtons(uint32_t session, bool priority) const {
  return updateScan(session, priority, false);
}

int8_t MappedInputManager::updateScan(uint32_t session, bool priority, const bool deferHomeButtonAction) const {
  gpio.update();
  headerBackFeedbackFired = false;
  expireInjectedTap();
  const bool buttonPressed = gpio.wasAnyPressed() || gpio.wasCapacitivePagePressed();
  // Touch feedback belongs to accepted actions, not raw contact edges.
  if (buttonPressed) {
    HalHaptics::feedback(SETTINGS.vibration != CrossPointSettings::VIBRATION_OFF, true, SETTINGS.hapticIntensity);
  }
  homeAction = HomeButtonAction::Ignore;
  if (gpio.hasHomeKey()) {
    homeAction = homeButtonInput.update(bobo::time::millis(), gpio.wasHomeKeyTapped(), gpio.wasHomeKeyLongPressed(),
                                        wasSwipe() != SwipeDir::None, gpio.wasHomeKeyPressed(),
                                        static_cast<HomeButtonAction>(SETTINGS.homeButtonTapAction),
                                        static_cast<HomeButtonAction>(SETTINGS.homeButtonDoubleTapAction),
                                        static_cast<HomeButtonAction>(SETTINGS.homeButtonLongPressAction));
    if (gpio.wasHomeKeyLongPressed() && homeAction != HomeButtonAction::Ignore) {
      HalHaptics::longPress(SETTINGS.vibration != CrossPointSettings::VIBRATION_OFF, SETTINGS.hapticIntensity);
    } else if (homeAction != HomeButtonAction::Ignore) {
      HalHaptics::feedback(SETTINGS.vibration != CrossPointSettings::VIBRATION_OFF, true, SETTINGS.hapticIntensity);
    }
  }
  if (deferHomeButtonAction) {
    // Keep the first action observed during a synchronous transfer. Home must
    // still be visible now so the transfer can cancel and unwind promptly.
    if (homeAction != HomeButtonAction::Ignore && deferredHomeAction == HomeButtonAction::Ignore) {
      deferredHomeAction = homeAction;
    }
  } else if (deferredHomeAction != HomeButtonAction::Ignore) {
    homeAction = deferredHomeAction;
    deferredHomeAction = HomeButtonAction::Ignore;
  }
  const auto volumeStep = routePlaybackButtons(session, priority);
  for (uint8_t value = 0; value <= static_cast<uint8_t>(Button::ScreenDown); ++value) {
    const auto button = static_cast<Button>(value);
    if (isPressed(button)) continue;
    const uint16_t bit = 1u << value;
    longPressFiredButtons &= ~bit;
    // A change of owner can hide the outstanding release. Don't let its
    // latch swallow the next independent cover tap; keep actual release
    // edges for ActivityManager::consumeSuppressedRelease() this frame.
    if ((suppressedReleaseButtons & bit) && !mapButton(button, &bobo::input::Device::wasReleased)) suppressedReleaseButtons &= ~bit;
  }
  return volumeStep;
}

// API 8: what this board lends a foreground app (APPS-API8 §B.2). Up/Down: the side keys (volume
// rocker, the Plus cover's page keys, the button boards' edge keys). Left/Right: the button boards'
// front keys. Confirm: on a board whose Confirm is the AI key only its short press (its hold is the
// capsule, and waiting for a double would slow every AI-key tap).
void MappedInputManager::configureAppLending(const bobo::input::Caps& caps) const {
  using namespace bobo::svc;
  const auto has = [&](const uint8_t role) { return (caps.keys & (1u << role)) != 0; };
  GestureMask gestures[ButtonService::LendSlots] = {};
  ButtonMask keys = 0;
  if (has(bobo::input::BTN_UP)) keys |= mask(ButtonKey::Up), gestures[0] = AllGestures;
  if (has(bobo::input::BTN_DOWN)) keys |= mask(ButtonKey::Down), gestures[1] = AllGestures;
  if (has(bobo::input::BTN_LEFT)) keys |= mask(ButtonKey::Left), gestures[2] = AllGestures;
  if (has(bobo::input::BTN_RIGHT)) keys |= mask(ButtonKey::Right), gestures[3] = AllGestures;
  if (has(bobo::input::BTN_CONFIRM)) {
    keys |= mask(ButtonKey::Confirm);
    gestures[4] = (caps.aiKey || reservedAiKey() >= 0) ? gestureBit(ButtonGesture::Short) : AllGestures;
  }
  // GPIO presence is not a board declaration: E39P1 decodes six *roles* on one ADC pin.
  ButtonBoard board = ButtonBoard::Unknown;
#if defined(BOBO_PLATFORM_SIFLI) && BOBO_PLATFORM_SIFLI
  board = ButtonBoard::Gyd7n6;
#elif defined(FREEINK_DEVICE_JIANSHU_Y1) && FREEINK_DEVICE_JIANSHU_Y1
  board = ButtonBoard::JianShuY1;
#elif defined(FREEINK_DEVICE_E39P1) && FREEINK_DEVICE_E39P1
  board = ButtonBoard::E39P1;
#elif defined(FREEINK_DEVICE_E39P1_42) && FREEINK_DEVICE_E39P1_42
  board = ButtonBoard::E39P1_42;
#else
  if (BoardConfig::isMetalioEInk4()) board = ButtonBoard::Metalio397;
  if (BoardConfig::isMetalioEInk4Plus()) board = ButtonBoard::Metalio47;
#endif
  logicalMap = boardButtonMap(board, keys);
  if (board != ButtonBoard::Unknown) {
    keys = ButtonService::LendableRoles;
    for (unsigned i = 0; i < ButtonService::LendSlots; ++i) gestures[i] = logicalMap.roles[i].gestures;
  }
  buttons.setLendable(keys, gestures);  // independent ELF roles, never merged into Lua names here
}

void MappedInputManager::setAppClaim(const uint32_t owner, const bobo::svc::ButtonMask keys,
                                     const bobo::svc::GestureMask gestures) const {
  if (owner == appOwner && keys == appKeys && gestures == appGestures) return;
  appOwner = owner;
  appKeys = owner ? keys : 0;
  appGestures = owner ? gestures : 0;
  appClaimPending = true;
}

bool MappedInputManager::takeAppButton(const uint32_t owner, bobo::svc::ButtonEvent& out) const {
  return owner && owner == sceneOwner && buttons.takeApp(owner, out) == bobo::svc::Result::Ok;
}

int MappedInputManager::sidePageRole(const bool upKey) const {
  const bool swapped = isNavDirectionSwapped();
  switch (SETTINGS.sideButtonLayout) {
    case CrossPointSettings::NEXT_PREV:
      return (upKey != swapped) ? 1 : -1;
    case CrossPointSettings::PREV_PREV:
      return -1;
    case CrossPointSettings::NEXT_NEXT:
      return 1;
    case CrossPointSettings::PREV_NEXT:
    default:  // SIDE_BUTTONS_DISABLED is the reader's choice; an app still gets the usual layout
      return (upKey != swapped) ? -1 : 1;
  }
}

int8_t MappedInputManager::routePlaybackButtons(uint32_t session, bool priority) const {
  using namespace bobo::svc;
  hiddenPhysical = 0;
  const auto scan = gpio.buttonSources();
  sideKeysSampled = scan.supported;
  // Boards without a split rocker/cover scan (Y1, ADC ladder) still enter and leave the App
  // scene. Their keys are classified from mapped driver edges; never run volume sampling on them.
  if (!scan.supported) session = 0;
  constexpr uint8_t up = 1u << bobo::input::BTN_UP, down = 1u << bobo::input::BTN_DOWN;
  const uint8_t hw = scan.physical;
  ButtonMask keys = (hw & up ? mask(ButtonKey::Up) : 0) | (hw & down ? mask(ButtonKey::Down) : 0);
  // Anything else on the board is a veto, never another bindable key. In
  // particular BOOT = Confirm/AI and Power must win even on the release scan.
  if ((hw | scan.other) & ~(up | down)) keys |= mask(ButtonKey::Emergency);
  const bool systemTouch = scan.systemTouch || homeAction != HomeButtonAction::Ignore;
  if (priority || SETTINGS.backgroundPlaybackKeys != CrossPointSettings::PLAYBACK_KEYS_VOLUME) session = 0;
  // API 8: an app in front with a claim owns the App scene; a reserved path takes everything back.
  const uint32_t owner = !priority && appOwner && appKeys ? appOwner : 0;
  // A down first sampled under the old policy may only debounce *after*
  // the handover. It is not a new press for the incoming session.
  const bool reliable = !scan.supported || scan.reliable;  // split-source health is undefined on key-only boards
  if (!reliable || ((session != playbackSession || owner != sceneOwner) && previousScanPending))
    physicalArmed = false;
  uint8_t levels = hw | scan.other;
  if (owner && !scan.supported) {
    for (uint8_t k = 0; k <= bobo::input::BTN_POWER; ++k) {
      if (gpio.isPressed(k)) levels |= 1u << k;
    }
  }
  if (reliable && !levels && !systemTouch && !scan.pending) physicalArmed = true;
  previousScanPending = scan.pending;
  if (playbackSession != session || sceneOwner != owner) {
    ++appEpoch;  // pending hosted gestures cannot cross a focus change (even away and back)
    // Pause/replace/reconfigure while held: never give the old up to a new owner.
    const ButtonScene system = session ? ButtonScene::Player : ButtonScene::Shell;
    if (owner)
      buttons.enter(ButtonScene::App, owner, true, system);
    else
      buttons.enter(system);
    playbackSession = session;
    sceneOwner = owner;
    appClaimPending = owner != 0;
  }
  if (owner && appClaimPending) {
    ButtonMask granted = 0;
    // Busy while a key whose lending changes is held: retried on the next scan.
    if (buttons.claim(owner, appKeys, appGestures, granted) != Result::Busy) {
      appClaimPending = false;
      ++appEpoch;
    }
  }
  bool chord = false;
  if (owner) {
    chord = (levels & (levels - 1)) || (hw & scan.other);
    const bool blocked = systemTouch || replaying() || chord || !physicalArmed ||
                         gpio.isPressed(bobo::input::BTN_POWER) || gpio.wasReleased(bobo::input::BTN_POWER) ||
                         mapButton(Button::Back, &bobo::input::Device::isPressed) ||
                         mapButton(Button::Back, &bobo::input::Device::wasReleased);
    if (blocked && !appBlocked) ++appEpoch;
    appBlocked = blocked;
  } else {
    appBlocked = true;
  }
  if (!scan.supported) return 0;
  const uint32_t now = bobo::time::millis();
  auto frame = buttons.sample(now, keys, !physicalArmed || priority || systemTouch || replaying() || (owner && chord));
  // Outside volume mode keep ALL legacy inputs, including chords and keys
  // used by the control center. Only finish draining a contact we already hid.
  // An app's claimed keys are consumed like volume keys: the app gets them as its events.
  if (!session && !owner) frame.consumed &= capturedDown;
  capturedDown = frame.consumed & keys;
  if (frame.consumed & mask(ButtonKey::Up)) hiddenPhysical |= up;
  if (frame.consumed & mask(ButtonKey::Down)) hiddenPhysical |= down;
  // The SDK clock spans the first raw down to the last raw up. A hidden
  // rocker can predate a visible cover press or outlive its release. Track
  // the same interval for visible keys; defer to the SDK for untouched holds.
  const bool visible = (scan.other | (hw & ~hiddenPhysical)) != 0;
  if (visible && !visibleHeld) {
    visibleStart = now;
    filteredHold = false;
    touchHeldOverrideValid = false;
  }
  if (hiddenPhysical) filteredHold = true;
  if (!visible && visibleHeld) visibleDuration = now - visibleStart;
  visibleHeld = visible;

  ButtonEvent event{};
  if (buttons.takeSystem(event) != Result::Ok) return 0;
  return event.action == ButtonAction::VolumeUp ? 1 : event.action == ButtonAction::VolumeDown ? -1 : 0;
}

bool MappedInputManager::isNavDirectionSwapped() const {
  // Touch boards always follow the rendered orientation; button-only boards keep the user toggle.
  // Home and settings render in portrait, so neither path swaps them.
  const auto orientation = renderer.getOrientation();
  return (gpio.hasTouch() || SETTINGS.frontButtonFollowOrientation) &&
         (orientation == GfxRenderer::PortraitInverted || orientation == GfxRenderer::LandscapeCounterClockwise);
}

MappedInputManager::Button MappedInputManager::mapScreenDirection(const Button button) const {
  // Rows follow GfxRenderer::Orientation's declared order.
  static constexpr Button directions[][4] = {
      {Button::Left, Button::Right, Button::Up, Button::Down},
      {Button::Down, Button::Up, Button::Left, Button::Right},
      {Button::Right, Button::Left, Button::Down, Button::Up},
      {Button::Up, Button::Down, Button::Right, Button::Left},
  };

  uint8_t direction = 0;
  switch (button) {
    case Button::ScreenLeft:
      direction = 0;
      break;
    case Button::ScreenRight:
      direction = 1;
      break;
    case Button::ScreenUp:
      direction = 2;
      break;
    case Button::ScreenDown:
      direction = 3;
      break;
    default:
      return button;
  }

  const uint8_t orientation =
      SETTINGS.frontButtonFollowOrientation ? static_cast<uint8_t>(renderer.getOrientation()) : 0;
  return directions[orientation][direction];
}

int MappedInputManager::reservedAiKey() {
  // The dedicated AI key (Metalio BOOT: S3 GPIO0 / Plus GPIO61) is a
  // system-reserved key. A front-button remap (settings.json frontButton*) can
  // neither give its role to another key nor lose it: it always reads as Confirm
  // here, and ActivityManager's AI-key router (tap = pet, hold = capsule) sees it
  // whatever the remap says.
  return (BoardConfig::isMetalioEInk4() || BoardConfig::isMetalioEInk4Plus()) ? bobo::input::BTN_CONFIRM : -1;
}

bool MappedInputManager::mapButton(const Button button, bool (bobo::input::Device::*fn)(uint8_t) const) const {
  const auto sideLayout = SETTINGS.sideButtonLayout;
  const int aiKey = reservedAiKey();
  // Apply capture at the source, before Page/Nav/orientation aliases. With a
  // hidden rocker, the visible level/edge is exactly the nonphysical stream,
  // even for a cover PREV held on the very same bit. Never filter raw GPIO.
  const auto read = [&](uint8_t index) -> bool {
    const uint8_t bit = 1u << index;
    if (!(hiddenPhysical & bit)) return (gpio.*fn)(index);
    const auto scan = gpio.buttonSources();
    const uint8_t other = scan.other, before = scan.previousOther;
    if (fn == &bobo::input::Device::wasPressed) return (other & ~before & bit) != 0;
    if (fn == &bobo::input::Device::wasReleased) return (before & ~other & bit) != 0;
    return (other & bit) != 0;
  };
  // A remapped role pointing at the reserved AI key does not take it over.
  const auto front = [&](const uint8_t hw) { return static_cast<int>(hw) != aiKey && read(hw); };

  switch (button) {
    case Button::Back:
      // Logical Back maps to user-configured front button.
      return front(SETTINGS.frontButtonBack);
    case Button::Confirm:
      // Logical Confirm maps to user-configured front button, plus the reserved AI key.
      return (aiKey >= 0 && read(static_cast<uint8_t>(aiKey))) || front(SETTINGS.frontButtonConfirm);
    case Button::Left:
      // Logical Left maps to user-configured front button.
      return front(SETTINGS.frontButtonLeft);
    case Button::Right:
      // Logical Right maps to user-configured front button.
      return front(SETTINGS.frontButtonRight);
    case Button::Up:
      // Side buttons remain fixed for Up/Down.
      return read(bobo::input::BTN_UP);
    case Button::Down:
      // Side buttons remain fixed for Up/Down.
      return read(bobo::input::BTN_DOWN);
    case Button::Power:
      // Power button bypasses remapping.
      return read(bobo::input::BTN_POWER);
    case Button::PageBack:
      // Reader page navigation uses side buttons and can be swapped via settings.
      switch (sideLayout) {
        case CrossPointSettings::PREV_NEXT:
          return read(isNavDirectionSwapped() ? bobo::input::BTN_DOWN : bobo::input::BTN_UP);
        case CrossPointSettings::NEXT_PREV:
          return read(isNavDirectionSwapped() ? bobo::input::BTN_UP : bobo::input::BTN_DOWN);
        case CrossPointSettings::PREV_PREV:
          return read(bobo::input::BTN_UP) || read(bobo::input::BTN_DOWN);
        case CrossPointSettings::NEXT_NEXT:
        case CrossPointSettings::SIDE_BUTTONS_DISABLED:
        default:
          return false;
      }
    case Button::PageForward:
      // Reader page navigation uses side buttons and can be swapped via settings.
      switch (sideLayout) {
        case CrossPointSettings::PREV_NEXT:
          return read(isNavDirectionSwapped() ? bobo::input::BTN_UP : bobo::input::BTN_DOWN);
        case CrossPointSettings::NEXT_PREV:
          return read(isNavDirectionSwapped() ? bobo::input::BTN_DOWN : bobo::input::BTN_UP);
        case CrossPointSettings::NEXT_NEXT:
          return read(bobo::input::BTN_UP) || read(bobo::input::BTN_DOWN);
        case CrossPointSettings::PREV_PREV:
        case CrossPointSettings::SIDE_BUTTONS_DISABLED:
        default:
          return false;
      }
    case Button::NavNext:
      // Logical "next item" navigation: side Down + front Right, with the control axis flipped in
      // INVERTED / LANDSCAPE_CCW under the live orientation policy, matching the rotated hint labels.
      return isNavDirectionSwapped() ? (mapButton(Button::Up, fn) || mapButton(Button::Left, fn))
                                     : (mapButton(Button::Down, fn) || mapButton(Button::Right, fn));
    case Button::NavPrevious:
      // Logical "previous item" navigation: side Up + front Left, axis-flipped in the same orientations.
      return isNavDirectionSwapped() ? (mapButton(Button::Down, fn) || mapButton(Button::Right, fn))
                                     : (mapButton(Button::Up, fn) || mapButton(Button::Left, fn));
    case Button::ScreenLeft:
    case Button::ScreenRight:
    case Button::ScreenUp:
    case Button::ScreenDown:
      return mapButton(mapScreenDirection(button), fn);
  }

  return false;
}

namespace {
constexpr unsigned long TOUCH_DOWN_SELECT_DELAY_MS = 90;
constexpr unsigned long TOUCH_HELD_OVERRIDE_WINDOW_MS = 250;
static bool s_replaying = false;
static bool s_replayLong = false;
static uint32_t s_replayHeldMs = 0;
static bool s_injectedTapValid = false;
// An injected (serial TAP:) tap lasts for the frame it is first read in, like a
// real tap that every reader of that frame sees; update() drops it afterwards.
static bool s_injectedTapSeen = false;
static bool s_injectedTapLong = false;
static int s_injectedTapX = 0;
static int s_injectedTapY = 0;
static bool s_injectedTouchEndValid = false;
// An injected swipe (serial SWIPE:, a buffered one replayed): start and end in
// logical coords. Like an injected tap it lasts for the frame it is first read in.
static bool s_injectedSwipeValid = false;
static bool s_injectedSwipeSeen = false;
static int s_injectedSwipe[4] = {};
static bool s_injectedPressValid = false;
static MappedInputManager::Button s_injectedPressButton;
static bool s_injectedReleaseValid = false;
static MappedInputManager::Button s_injectedReleaseButton;
}  // namespace

MappedInputManager::AppEdges MappedInputManager::hostedAppEdges(Button b) const {
  if (appBlocked || replaying()) return {};
  if (sideKeysSampled && (b == Button::Up || b == Button::Down)) {
    const uint8_t index = b == Button::Up ? bobo::input::BTN_UP : bobo::input::BTN_DOWN;
    const auto scan = gpio.buttonSources();
    const uint8_t bit = 1u << index;
    // Cover PREV/NEXT share role bits with the rocker, not the source stream. The rocker
    // already went through ButtonService. A virtual click can never produce system volume.
    const bool held = scan.other & bit, before = scan.previousOther & bit;
    // gyd7n6 KEY2 is a same-frame click on release if it didn't become the system AI hold.
    const bool click = gpio.wasPressed(index) && gpio.wasReleased(index) && !(scan.physical & bit);
    return {(held && !before) || click, (!held && before) || click, held};
  }
  if (b == Button::Confirm && reservedAiKey() >= 0 && s_injectedPressValid && s_injectedReleaseValid &&
      s_injectedPressButton == b && s_injectedReleaseButton == b) {
    // The system AI router has decided this was a tap and explicitly forwarded it to the page.
    s_injectedPressValid = s_injectedReleaseValid = false;
    return {true, true, false};
  }
  // Deliberately not wasPressed(Confirm): that query includes Power-as-OK and Home-as-OK.
  return {mapButton(b, &bobo::input::Device::wasPressed), mapButton(b, &bobo::input::Device::wasReleased),
          mapButton(b, &bobo::input::Device::isPressed)};
}

static void expireInjectedTap() {
  if (s_injectedSwipeSeen && !s_replaying) s_injectedSwipeValid = s_injectedSwipeSeen = false;
  if (!s_injectedTapSeen) return;
  s_injectedTapSeen = false;
  if (!s_replaying) s_injectedTapValid = false;
}

bool MappedInputManager::replaying() { return s_replaying; }
void MappedInputManager::beginReplay(uint32_t heldMs, bool longPress) {
  s_replayLong = longPress;
  s_replaying = true;
  s_replayHeldMs = heldMs;
  HalHaptics::setReplay(true);
}
void MappedInputManager::endReplay() {
  s_replaying = false;
  s_injectedTapValid = s_injectedPressValid = s_injectedReleaseValid = false;
  s_injectedTapLong = false;
  s_injectedTouchEndValid = false;
  s_injectedSwipeValid = s_injectedSwipeSeen = false;
  HalHaptics::setReplay(false);
}
void MappedInputManager::injectTap(int x, int y) {
  s_injectedTapLong = false;
  s_injectedTapSeen = false;
  s_injectedTapValid = true;
  s_injectedTapX = x;
  s_injectedTapY = y;
}

void MappedInputManager::injectLongTap(int x, int y) {
  injectTap(x, y);
  s_injectedTapLong = true;
}

void MappedInputManager::injectTouchEnd() { s_injectedTouchEndValid = true; }
void MappedInputManager::injectSwipe(const int sx, const int sy, const int ex, const int ey) {
  s_injectedSwipe[0] = sx;
  s_injectedSwipe[1] = sy;
  s_injectedSwipe[2] = ex;
  s_injectedSwipe[3] = ey;
  s_injectedSwipeSeen = false;
  s_injectedSwipeValid = true;
}
void MappedInputManager::injectButtonPress(Button button, const bool feedback) {
  s_injectedPressValid = true;
  s_injectedPressButton = button;
  if (feedback) {
    HalHaptics::feedback(SETTINGS.vibration != CrossPointSettings::VIBRATION_OFF, true, SETTINGS.hapticIntensity);
  }
}

void MappedInputManager::injectButtonRelease(Button button) {
  s_injectedReleaseValid = true;
  s_injectedReleaseButton = button;
}

bool MappedInputManager::hasTouch() const { return gpio.hasTouch(); }

void MappedInputManager::rememberTouchHeldTime() const {
  touchHeldOverrideValid = true;
  touchHeldOverrideMs = gpio.lastTouchHeldMs();
  touchHeldOverrideAt = bobo::time::millis();
}

bool MappedInputManager::wasScreenTapped(int& x, int& y) const {
  if (s_injectedTapValid) {
    if (s_injectedTapLong || (s_replaying && s_replayLong)) return false;
    s_injectedTapSeen = true;
    x = s_injectedTapX;
    y = s_injectedTapY;
    return true;
  }
  if (s_replaying) return false;
  float nx = 0.0f;
  float ny = 0.0f;
  if (!gpio.wasTouchTap(nx, ny)) return false;
  int tapX = 0;
  int tapY = 0;
  renderer.tapToLogical(nx, ny, tapX, tapY);
  // A tap on the header back button is Button::Back (wasBackGesture), not a
  // screen tap: screens that route every tap (the keyboard's key router)
  // would otherwise swallow it before their Back check.
  if (HeaderBackTapTarget::contains(tapX, tapY)) return false;
  x = tapX;
  y = tapY;
  rememberTouchHeldTime();
  return true;
}

bool MappedInputManager::wasScreenTouchDown(int& x, int& y) const {
  if (s_replaying) return false;
  float nx = 0.0f;
  float ny = 0.0f;
  unsigned long heldMs = 0;
  if (!gpio.isTouchTapCandidate(nx, ny, heldMs)) return false;
  if (heldMs < TOUCH_DOWN_SELECT_DELAY_MS) return false;
  renderer.tapToLogical(nx, ny, x, y);
  return true;
}

bool MappedInputManager::wasHeaderBackLongPress() const {
  int x = 0, y = 0;
  if (s_injectedTapValid && (s_injectedTapLong || (s_replaying && s_replayLong))) {
    x = s_injectedTapX;
    y = s_injectedTapY;
  } else {
    float nx = 0, ny = 0;
    // Peek first: long presses elsewhere belong to book menus and highlights.
    if (!gpio.wasTouchLongPress(nx, ny)) return false;
    renderer.tapToLogical(nx, ny, x, y);
  }
  if (!HeaderBackTapTarget::contains(x, y) || !wasScreenLongPress(x, y)) return false;
  HalHaptics::longPress(SETTINGS.vibration != CrossPointSettings::VIBRATION_OFF, SETTINGS.hapticIntensity);
  return true;
}
bool MappedInputManager::wasScreenLongPress(int& x, int& y) const {
  if (s_injectedTapValid && s_injectedTapLong) {
    x = s_injectedTapX;
    y = s_injectedTapY;
    s_injectedTapValid = s_injectedTapLong = false;
    return true;
  }
  if (s_replaying) {
    if (!s_replayLong || !s_injectedTapValid) return false;
    x = s_injectedTapX;
    y = s_injectedTapY;
    return true;
  }
  float nx = 0.0f;
  float ny = 0.0f;
  if (!gpio.wasTouchLongPress(nx, ny)) return false;
  // Consuming the long-press implies acting on it: suppress the rest of the
  // contact so the finger lift can't also tap whatever the action opened.
  gpio.suppressTouchContact();
  renderer.tapToLogical(nx, ny, x, y);
  return true;
}

bool MappedInputManager::isScreenTouchHeld(int& x, int& y) const {
  if (s_replaying) return false;
  // Live contact position while the finger is down (no tap-slop gate) — drag tracking.
  float nx = 0.0f;
  float ny = 0.0f;
  if (!gpio.isTouchHeldAt(nx, ny)) return false;
  renderer.tapToLogical(nx, ny, x, y);
  return true;
}

bool MappedInputManager::wasScreenTouchReleased() const {
  // A replay pass reports the contact it replays, never the live frame's edge
  // (that one is captured into the queue and replayed in its own turn).
  if (s_replaying) return s_injectedTouchEndValid || s_injectedTapValid;
  return gpio.wasTouchReleased();
}

bool MappedInputManager::wasTapInRect(const int x, const int y, const int width, const int height) const {
  int tx = 0;
  int ty = 0;
  return wasScreenTapped(tx, ty) && tx >= x && tx < x + width && ty >= y && ty < y + height;
}

MappedInputManager::RowTouch MappedInputManager::rowTouch(int& row, const int top, const int rowStep,
                                                          const int rowCount, const int xStart, const int xEnd,
                                                          const int rowHeight) const {
  if (rowStep <= 0 || rowCount <= 0) return RowTouch::None;
  const auto hit = [&](const int x, const int y) {
    if (x < xStart || x >= xEnd || y < top) return false;
    const int r = (y - top) / rowStep;
    if (r >= rowCount) return false;
    if (rowHeight > 0 && (y - top) % rowStep >= rowHeight) return false;
    row = r;
    return true;
  };
  int x = 0;
  int y = 0;
  if (wasScreenTouchDown(x, y) && hit(x, y)) return RowTouch::Down;
  if (wasScreenTapped(x, y) && hit(x, y)) return RowTouch::Tap;
  return RowTouch::None;
}

MappedInputManager::RowTouch MappedInputManager::colTouch(int& col, const int left, const int colStep,
                                                          const int colCount, const int yStart, const int yEnd,
                                                          const int colWidth) const {
  if (colStep <= 0 || colCount <= 0) return RowTouch::None;
  const auto hit = [&](const int x, const int y) {
    if (y < yStart || y >= yEnd || x < left) return false;
    const int c = (x - left) / colStep;
    if (c >= colCount) return false;
    if (colWidth > 0 && (x - left) % colStep >= colWidth) return false;
    col = c;
    return true;
  };
  int x = 0;
  int y = 0;
  if (wasScreenTouchDown(x, y) && hit(x, y)) return RowTouch::Down;
  if (wasScreenTapped(x, y) && hit(x, y)) return RowTouch::Tap;
  return RowTouch::None;
}

bool MappedInputManager::decodeSwipe(int& sx, int& sy, int& ex, int& ey) const {
  float nxs = 0.0f;
  float nys = 0.0f;
  float nxe = 0.0f;
  float nye = 0.0f;
  if (s_injectedSwipeValid) {
    s_injectedSwipeSeen = true;
    sx = s_injectedSwipe[0];
    sy = s_injectedSwipe[1];
    ex = s_injectedSwipe[2];
    ey = s_injectedSwipe[3];
    return true;
  }
  // A replay pass reports the contact it replays; the live frame's swipe is
  // queued (ActivityManager::captureDeferredInput) and replayed in its own turn.
  if (s_replaying) return false;
  if (!gpio.wasSwipe(nxs, nys, nxe, nye)) return false;
  renderer.tapToLogical(nxs, nys, sx, sy);
  renderer.tapToLogical(nxe, nye, ex, ey);
  return true;
}

MappedInputManager::SwipeDir MappedInputManager::wasSwipe() const {
  int sx = 0;
  int sy = 0;
  return wasSwipe(sx, sy);
}

MappedInputManager::SwipeDir MappedInputManager::wasSwipe(int& startX, int& startY) const {
  int ex = 0;
  int ey = 0;
  return wasSwipe(startX, startY, ex, ey);
}

MappedInputManager::SwipeDir MappedInputManager::wasSwipe(int& startX, int& startY, int& endX, int& endY) const {
  int sx = 0;
  int sy = 0;
  int ex = 0;
  int ey = 0;
  if (!decodeSwipe(sx, sy, ex, ey)) return SwipeDir::None;
  startX = sx;
  startY = sy;
  endX = ex;
  endY = ey;
  switch (fui::swipeDirection(sx, sy, ex, ey)) {
    case fui::SwipeDir::Left:
      return SwipeDir::Left;
    case fui::SwipeDir::Right:
      return SwipeDir::Right;
    case fui::SwipeDir::Up:
      return SwipeDir::Up;
    case fui::SwipeDir::Down:
      return SwipeDir::Down;
    default:
      return SwipeDir::None;
  }
}

// Edge classification (which swipe counts as an edge gesture) lives in the
// SDK; only the MEANING of each edge — back, menu, home, light panel, and the
// home-key remap — is decided here.
bool MappedInputManager::wasEdgeSwipe(const freeink::ui::ScreenEdge edge, const float edgeFrac) const {
  int sx = 0;
  int sy = 0;
  int ex = 0;
  int ey = 0;
  if (!decodeSwipe(sx, sy, ex, ey)) return false;
  const bool hit =
      fui::edgeSwipe(edge, sx, sy, ex, ey, renderer.getScreenWidth(), renderer.getScreenHeight(), edgeFrac);
  if (hit) rememberTouchHeldTime();
  return hit;
}

bool MappedInputManager::wasBackGesture() const {
  // Tap on the header back button (rect recorded by BaseTheme::drawHeader;
  // empty on screens without one). Folded into Button::Back alongside the
  // swipe so every activity's existing Back handling picks it up.
  float nx = 0.0f;
  float ny = 0.0f;
  if (gpio.wasTouchTap(nx, ny)) {
    int tapX = 0;
    int tapY = 0;
    renderer.tapToLogical(nx, ny, tapX, tapY);
    if (HeaderBackTapTarget::contains(tapX, tapY)) {
      rememberTouchHeldTime();
      return true;
    }
  }
  // Back = left-to-right swipe starting near the left edge. Edge-anchored so that
  // mid-screen horizontal swipes stay available to activities that consume
  // SwipeDir::Left/Right (e.g. percent selection, image viewer). The band is
  // the current screen's (setBackEdgeFraction): light apps keep only 5 %.
  return wasBackSwipe();
}

bool MappedInputManager::wasBackSwipe() const {
  if (wasEdgeSwipe(fui::ScreenEdge::Left, backEdgeFrac)) return true;
  if (!rightEdgeBack) return false;
  int sx = 0, sy = 0, ex = 0, ey = 0;
  if (!decodeSwipe(sx, sy, ex, ey) || !edgeback::rightEdgeBack(sx, sy, ex, ey, renderer.getScreenWidth())) return false;
  rememberTouchHeldTime();
  return true;
}

bool MappedInputManager::wasTopEdgeDownSwipe() const { return wasEdgeSwipe(fui::ScreenEdge::Top); }

bool MappedInputManager::wasBottomEdgeUpSwipe() const { return wasEdgeSwipe(fui::ScreenEdge::Bottom); }

bool MappedInputManager::wasMenuGesture() const { return wasTopEdgeDownSwipe(); }

bool MappedInputManager::wasReaderMenuSwipeUp() const { return gpio.hasHomeKey() && wasBottomEdgeUpSwipe(); }

bool MappedInputManager::wasHomeGesture() const {
  return gpio.hasHomeKey() ? homeAction == HomeButtonAction::Home : wasBottomEdgeUpSwipe();
}

bool MappedInputManager::wasLightPanelGesture() const {
  // On lightless boards the same edge remains available to the reader menu.
  return Frontlight.present() && wasTopEdgeDownSwipe();
}

#if FREEINK_CAP_TOUCH
bool MappedInputManager::wasPowerConfirmClick() const {
  if (!gpio.hasTouch() || SETTINGS.shortPwrBtn != CrossPointSettings::SHORT_PWRBTN::PWR_CONFIRM) return false;
  return gpio.wasReleased(bobo::input::BTN_POWER) && gpio.getPowerButtonHeldTime() <= SETTINGS.getPowerButtonDuration();
}
#endif

void MappedInputManager::feedbackHeaderBackTap() const {
  if (s_replaying || headerBackFeedbackFired) return;
  float nx = 0.0f, ny = 0.0f;
  if (!gpio.wasTouchTap(nx, ny)) return;
  int x = 0, y = 0;
  renderer.tapToLogical(nx, ny, x, y);
  if (!HeaderBackTapTarget::contains(x, y)) return;
  // Press/release queries can observe the same frame, even beyond the HAL cooldown.
  headerBackFeedbackFired = true;
  HalHaptics::feedback(SETTINGS.vibration != CrossPointSettings::VIBRATION_OFF, true, SETTINGS.hapticIntensity);
}

bool MappedInputManager::wasPressed(const Button button, const bool feedback) const {
  if (s_replaying) {
    const auto queried = button == Button::NavNext || button == Button::ScreenDown     ? Button::Down
                         : button == Button::NavPrevious || button == Button::ScreenUp ? Button::Up
                         : button == Button::ScreenLeft                                ? Button::Left
                         : button == Button::ScreenRight                               ? Button::Right
                                                                                       : button;
    // A replayed edge swipe is Back, as it was live.
    if (queried == Button::Back && s_injectedSwipeValid && wasBackSwipe()) return true;
    return s_injectedPressValid && s_injectedPressButton == queried;
  }
  if (s_injectedPressValid && s_injectedPressButton == button) {
    s_injectedPressValid = false;
    return true;
  }
  if (button == Button::Confirm && homeAction == HomeButtonAction::Confirm) return true;
  if (button == Button::Back && wasBackGesture()) {
    if (feedback) feedbackHeaderBackTap();
    return true;
  }
#if FREEINK_CAP_TOUCH
  if (button == Button::Confirm && wasPowerConfirmClick()) return true;
#endif
  return mapButton(button, &bobo::input::Device::wasPressed);
}

bool MappedInputManager::wasReleased(const Button button, const bool feedback) const {
  if (s_replaying) {
    const auto queried = button == Button::NavNext || button == Button::ScreenDown     ? Button::Down
                         : button == Button::NavPrevious || button == Button::ScreenUp ? Button::Up
                         : button == Button::ScreenLeft                                ? Button::Left
                         : button == Button::ScreenRight                               ? Button::Right
                                                                                       : button;
    if (queried == Button::Back && s_injectedSwipeValid && wasBackSwipe()) return true;
    return s_injectedReleaseValid && s_injectedReleaseButton == queried;
  }
  if (s_injectedReleaseValid && s_injectedReleaseButton == button) {
    s_injectedReleaseValid = false;
    return true;
  }
  if (button == Button::Confirm && homeAction == HomeButtonAction::Confirm) return true;
  if (button == Button::Back && wasBackGesture()) {
    if (feedback) feedbackHeaderBackTap();
    return true;
  }
#if FREEINK_CAP_TOUCH
  if (button == Button::Confirm && wasPowerConfirmClick()) return true;
#endif
  return mapButton(button, &bobo::input::Device::wasReleased);
}

bool MappedInputManager::wasLongPressed(const Button button, const unsigned long thresholdMs) const {
  if (!isPressed(button)) return false;
  const uint16_t bit = 1u << static_cast<uint8_t>(button);
  if ((longPressFiredButtons & bit) != 0 || getHeldTime() < thresholdMs) return false;
  longPressFiredButtons |= bit;
  suppressNextRelease(button);
  HalHaptics::longPress(SETTINGS.vibration != CrossPointSettings::VIBRATION_OFF, SETTINGS.hapticIntensity);
  return true;
}

void MappedInputManager::suppressNextRelease(const Button button) const {
  suppressedReleaseButtons |= 1u << static_cast<uint8_t>(button);
}

bool MappedInputManager::consumeSuppressedRelease() const {
  uint16_t released = 0;
  for (uint8_t value = 0; value <= static_cast<uint8_t>(Button::ScreenDown); ++value) {
    const uint16_t bit = 1u << value;
    if ((suppressedReleaseButtons & bit) != 0 && mapButton(static_cast<Button>(value), &bobo::input::Device::wasReleased)) {
      released |= bit;
    }
  }
  suppressedReleaseButtons &= ~released;
  return released != 0;
}

bool MappedInputManager::isPressed(const Button button) const { return mapButton(button, &bobo::input::Device::isPressed); }

unsigned long MappedInputManager::getHeldTime() const {
  if (s_replaying) return s_replayHeldMs;
  // A mapped action has its own meaning, independent of the contact duration.
  if (homeAction != HomeButtonAction::Ignore) return 0;
  if (!gpio.wasAnyPressed() && !gpio.wasAnyReleased() && touchHeldOverrideValid &&
      bobo::time::millis() - touchHeldOverrideAt <= TOUCH_HELD_OVERRIDE_WINDOW_MS) {
    return touchHeldOverrideMs;
  }
  touchHeldOverrideValid = false;
  if (filteredHold) return visibleHeld ? static_cast<uint32_t>(bobo::time::millis()) - visibleStart : visibleDuration;
  return gpio.getHeldTime();
}

MappedInputManager::Labels MappedInputManager::mapLabels(const char* back, const char* confirm, const char* previous,
                                                         const char* next) const {
  // Swap previous/next labels to match the page turn direction swap in INVERTED and LANDSCAPE_CCW.
  const bool swapLabels = isNavDirectionSwapped();
  const char* leftLabel = swapLabels ? next : previous;
  const char* rightLabel = swapLabels ? previous : next;

  return mapFrontLabels(back, confirm, leftLabel, rightLabel);
}

MappedInputManager::Labels MappedInputManager::mapDirectionalLabels(const char* back, const char* confirm,
                                                                    const char* left, const char* right, const char* up,
                                                                    const char* down) const {
  const auto labelForButton = [&](const Button rawButton) {
    if (mapScreenDirection(Button::ScreenLeft) == rawButton) return left;
    if (mapScreenDirection(Button::ScreenRight) == rawButton) return right;
    if (mapScreenDirection(Button::ScreenUp) == rawButton) return up;
    if (mapScreenDirection(Button::ScreenDown) == rawButton) return down;
    return "";
  };
  return mapFrontLabels(back, confirm, labelForButton(Button::Left), labelForButton(Button::Right));
}

MappedInputManager::Labels MappedInputManager::mapFrontLabels(const char* back, const char* confirm, const char* left,
                                                              const char* right) const {
  // Build the label order based on the configured hardware mapping.
  auto labelForHardware = [&](uint8_t hw) -> const char* {
    // Compare against configured logical roles and return the matching label.
    if (hw == SETTINGS.frontButtonBack) {
      return back;
    }
    if (hw == SETTINGS.frontButtonConfirm) {
      return confirm;
    }
    if (hw == SETTINGS.frontButtonLeft) {
      return left;
    }
    if (hw == SETTINGS.frontButtonRight) {
      return right;
    }
    return "";
  };

  return {labelForHardware(bobo::input::BTN_BACK), labelForHardware(bobo::input::BTN_CONFIRM),
          labelForHardware(bobo::input::BTN_LEFT), labelForHardware(bobo::input::BTN_RIGHT)};
}

int MappedInputManager::getPressedFrontButton() const {
  // Scan the raw front buttons in hardware order.
  // This bypasses remapping so the remap activity can capture physical presses.
  if (gpio.wasPressed(bobo::input::BTN_BACK)) {
    return bobo::input::BTN_BACK;
  }
  if (gpio.wasPressed(bobo::input::BTN_CONFIRM)) {
    return bobo::input::BTN_CONFIRM;
  }
  if (gpio.wasPressed(bobo::input::BTN_LEFT)) {
    return bobo::input::BTN_LEFT;
  }
  if (gpio.wasPressed(bobo::input::BTN_RIGHT)) {
    return bobo::input::BTN_RIGHT;
  }
  return -1;
}
