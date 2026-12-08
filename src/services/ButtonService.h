#pragma once

#include "ServiceTypes.h"

namespace bobo::svc {

// Stable source roles, not HAL indices. Confirm is NOT a bindable source:
// the BOOT/AI key and synthesized power/Home confirms may all look like it.
using ButtonMask = uint16_t;
enum class ButtonKey : ButtonMask {
  Up = 1, Down = 2, Left = 4, Right = 8,
  Confirm = 16, Back = 32, Home = 64, Ai = 128, Power = 256, Emergency = 512, Exit = 1024
};
constexpr ButtonMask mask(ButtonKey key) { return static_cast<ButtonMask>(key); }

enum class ButtonScene : uint8_t { Shell, Reader, Player, App, Any };  // Any = settings fallback only
enum class ButtonGesture : uint8_t { Short, Long, Double };
// API 8: gestures as bits (1 << ButtonGesture).
using GestureMask = uint8_t;
constexpr GestureMask gestureBit(ButtonGesture g) { return static_cast<GestureMask>(1u << static_cast<uint8_t>(g)); }
constexpr GestureMask AllGestures = 7;
// Semantic destinations. In particular Confirm here is an app/UI action,
// never a synthetic hardware press fed into the global AI key handler.
enum class ButtonAction : uint8_t { None, Up, Down, Left, Right, Confirm, PreviousPage, NextPage, Refresh,
                                    VolumeUp, VolumeDown };
struct ButtonEvent {
  ButtonKey source;
  ButtonGesture gesture;
  ButtonAction action;
};
struct ButtonFrame {
  ButtonMask consumed;  // for lower-priority legacy delivery only; includes the release frame
  Result status;        // NoSpace: newest event dropped, still consumed, never replay raw
};

// Single input-loop owner. Host serializes all methods, including requests from apps.
//
// API 8: the one arbiter of which keys a foreground
// app may borrow. setLendable() fixes the board's offer once at start; lendable() is a pure
// read of it (any task may ask what a claim would get). claim() lends keys to the App-scene
// owner; every enter() takes them back. Up/Down are sampled and classified here; the
// lendable roles this service does not sample (Confirm: maybe the AI key; front Left/Right)
// are delivered by the host from its own edges, classified with KeyGestureTracker.
class ButtonService {
 public:
  static constexpr uint32_t LongMs = 500, DoubleMs = 350;
  static constexpr uint8_t QueueDepth = 8;  // separate bounded system and foreground mailboxes
  static constexpr ButtonMask SideKeys = mask(ButtonKey::Up) | mask(ButtonKey::Down);
  // Roles an app can ever borrow; the rest (Back, Home, Ai, Power, Emergency, Exit) never.
  static constexpr ButtonMask LendableRoles = SideKeys | mask(ButtonKey::Left) | mask(ButtonKey::Right) |
                                              mask(ButtonKey::Confirm);
  static constexpr uint8_t LendSlots = 5;  // Up, Down, Left, Right, Confirm
  // Both Metalio profiles use SideKeys. Left/Right opt-in only for a platform
  // with proven independent, non-reserved physical sources after front remap.
  explicit ButtonService(ButtonMask available = SideKeys);

  // Host-only focus boundary, even for two activities of the same scene/owner.
  // App needs a fresh nonzero session id; all other scenes have no owner/grant.
  // Call on cover/exit/error, and again on grant changes; all declarations expire.
  // fallback (App scene only): the system scene whose mappings serve the keys
  // the app has not claimed (Player while a background session owns volume).
  Result enter(ButtonScene scene, OwnerId owner = 0, bool grant = false, ButtonScene fallback = ButtonScene::Shell);
  Result setMapping(ButtonScene scene, ButtonKey key, ButtonGesture gesture, ButtonAction action);
  // Owner injected by the trusted host. None removes this slot. Edits to an
  // in-flight key are Busy; an application cannot cancel an armed system gesture.
  Result bind(OwnerId owner, ButtonKey key, ButtonGesture gesture, ButtonAction action);

  // API 8. gestures[i]: what the board lends for slot i (Up, Down, Left, Right, Confirm); keys
  // outside LendableRoles are dropped. Call once before any app runs.
  void setLendable(ButtonMask keys, const GestureMask (&gestures)[LendSlots]);
  // What a claim of keys/gestures would be lent here (pure; any task).
  ButtonMask lendable(ButtonMask keys, GestureMask gestures) const;
  GestureMask lendableGestures(ButtonKey key) const;
  // Lends the App-scene owner its claim (replacing the previous one; keys 0 = give all back).
  // granted = the keys actually lent. Denied: not the granted App owner. Invalid: unknown bits.
  // Busy: a key whose lending changes is held or mid-gesture (try again next pass).
  Result claim(OwnerId owner, ButtonMask keys, GestureMask gestures, ButtonMask& granted);
  // The gestures the current owner holds on a key (0: not lent).
  GestureMask claimed(ButtonKey key) const;

  // Once per debounced physical scan, including idle ticks and system-owned
  // early-return frames. No virtual contacts, injected/replayed edges or Nav*
  // aliases. `priority` is mandatory: true for a reserved path, lock screen,
  // remap capture, etc. Reserved handlers always see unfiltered physical input.
  ButtonFrame sample(uint32_t nowMs, ButtonMask down, bool priority);
  Result takeSystem(ButtonEvent& out);
  Result takeApp(OwnerId owner, ButtonEvent& out);

 private:
  static constexpr uint8_t Keys = 4, Gestures = 3;
  static constexpr uint8_t Scenes = static_cast<uint8_t>(ButtonScene::Any) + 1;
  using Map = ButtonAction[Keys][Gestures];
  enum class Phase : uint8_t { Idle, FirstDown, WaitSecond, SecondDown, LongDone };
  struct Mailbox {
    ButtonEvent items[QueueDepth]{};
    uint8_t head = 0, count = 0;
    Result push(ButtonEvent ev);
    Result pop(ButtonEvent& out);
    void clear() { head = count = 0; }
  };
  struct Destination { ButtonAction action; bool app; };
  Destination resolve(uint8_t key, ButtonGesture gesture) const;
  Result slot(ButtonKey key, ButtonGesture gesture, uint8_t& index) const;
  Result authorize(OwnerId owner) const;
  void fence();
  void emit(uint8_t key, ButtonGesture gesture, ButtonFrame& frame);
  void step(uint8_t key, uint32_t now, bool pressed, bool held, ButtonFrame& frame);

  const ButtonMask available_;
  ButtonMask previous_ = 0, drain_ = 0;
  ButtonScene scene_ = ButtonScene::Shell;
  ButtonScene fallback_ = ButtonScene::Shell;
  OwnerId owner_ = 0;
  bool grant_ = false;
  Map system_[Scenes]{};
  Map app_{};
  GestureMask lend_[LendSlots]{};     // the board's offer (setLendable)
  GestureMask claimed_[LendSlots]{};  // what the App owner holds now
  Phase phase_[Keys]{};
  uint32_t since_[Keys]{};
  Mailbox systemEvents_, appEvents_;
};

// API 8: Short / Long / Double of one key the host delivers itself (a lent Confirm, front
// Left/Right), with ButtonService's timings and only the gestures the claim holds (no Double
// claimed: Short on release at once). Feed it every main-loop pass with that pass's edges;
// a press and release in the same pass (an injected tap) count as a quick tap.
class KeyGestureTracker {
 public:
  // Up to two gestures completed this pass (a timed-out Short, then a new one); returns the count.
  int step(uint32_t nowMs, bool pressed, bool released, bool held, GestureMask claimed, ButtonGesture (&out)[2]);
  void reset() { phase_ = Phase::Idle; }

 private:
  enum class Phase : uint8_t { Idle, FirstDown, WaitSecond, SecondDown, LongDone };
  Phase phase_ = Phase::Idle;
  uint32_t since_ = 0;
};

}  // namespace bobo::svc
