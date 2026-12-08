#include "ButtonService.h"

#include <cstring>

namespace bobo::svc {
namespace {
constexpr ButtonMask safeKeys = ButtonService::SideKeys | mask(ButtonKey::Left) | mask(ButtonKey::Right);
constexpr ButtonMask bit(uint8_t index) { return static_cast<ButtonMask>(1u << index); }
constexpr uint8_t idx(ButtonGesture g) { return static_cast<uint8_t>(g); }
constexpr uint8_t idx(ButtonScene s) { return static_cast<uint8_t>(s); }
}  // namespace

ButtonService::ButtonService(ButtonMask available) : available_(available & safeKeys) {}

Result ButtonService::Mailbox::push(ButtonEvent ev) {
  if (count == QueueDepth) return Result::NoSpace;
  items[(head + count) % QueueDepth] = ev;
  ++count;
  return Result::Ok;
}

Result ButtonService::Mailbox::pop(ButtonEvent& out) {
  if (!count) return Result::NotFound;
  out = items[head];
  head = (head + 1) % QueueDepth;
  --count;
  return Result::Ok;
}

void ButtonService::fence() {
  // Never turn a tail (including a previously unbound hold) into a fresh
  // press or release for the next recipient. Do not mask a reserved source.
  drain_ |= previous_ & available_;
  for (auto& p : phase_) p = Phase::Idle;
  systemEvents_.clear();
  appEvents_.clear();
}

Result ButtonService::enter(ButtonScene scene, OwnerId owner, bool grant, ButtonScene fallback) {
  if (scene >= ButtonScene::Any || (scene == ButtonScene::App) != (owner != 0) || (grant && !owner) ||
      fallback == ButtonScene::App || fallback >= ButtonScene::Any)
    return Result::Invalid;
  fence();
  std::memset(app_, 0, sizeof(app_));  // ButtonAction::None
  std::memset(claimed_, 0, sizeof(claimed_));
  scene_ = scene;
  fallback_ = scene == ButtonScene::App ? fallback : ButtonScene::Shell;
  owner_ = owner;
  grant_ = grant;
  return Result::Ok;
}

void ButtonService::setLendable(ButtonMask keys, const GestureMask (&gestures)[LendSlots]) {
  for (uint8_t i = 0; i < LendSlots; ++i)
    lend_[i] = (keys & LendableRoles & bit(i)) ? static_cast<GestureMask>(gestures[i] & AllGestures) : 0;
}

ButtonMask ButtonService::lendable(ButtonMask keys, GestureMask gestures) const {
  ButtonMask out = 0;
  for (uint8_t i = 0; i < LendSlots; ++i)
    if ((keys & bit(i)) && (lend_[i] & gestures)) out |= bit(i);
  return out;
}

GestureMask ButtonService::lendableGestures(ButtonKey key) const {
  for (uint8_t i = 0; i < LendSlots; ++i)
    if (mask(key) == bit(i)) return lend_[i];
  return 0;
}

GestureMask ButtonService::claimed(ButtonKey key) const {
  for (uint8_t i = 0; i < LendSlots; ++i)
    if (mask(key) == bit(i)) return claimed_[i];
  return 0;
}

Result ButtonService::claim(OwnerId owner, ButtonMask keys, GestureMask gestures, ButtonMask& granted) {
  granted = 0;
  const Result auth = authorize(owner);
  if (auth != Result::Ok) return auth;
  if (keys > mask(ButtonKey::Exit) || gestures > AllGestures) return Result::Invalid;
  GestureMask next[LendSlots]{};
  for (uint8_t i = 0; i < LendSlots; ++i)
    if (keys & bit(i)) next[i] = static_cast<GestureMask>(lend_[i] & gestures);
  // A sampled key whose lending changes must not be mid-contact: its tail would switch owner.
  for (uint8_t i = 0; i < Keys; ++i) {
    if (next[i] == claimed_[i]) continue;
    if ((previous_ & bit(i)) || phase_[i] != Phase::Idle) return Result::Busy;
  }
  bool changed = false;
  for (uint8_t i = 0; i < LendSlots; ++i) {
    if (next[i]) granted |= bit(i);
    if (next[i] == claimed_[i]) continue;
    changed = true;
    claimed_[i] = next[i];
    if (i >= Keys || !(available_ & bit(i))) continue;  // delivered by the host, not sampled here
    static constexpr ButtonAction kSelf[Keys] = {ButtonAction::Up, ButtonAction::Down, ButtonAction::Left,
                                                 ButtonAction::Right};
    for (uint8_t g = 0; g < Gestures; ++g)
      app_[i][g] = (next[i] & (1u << g)) ? kSelf[i] : ButtonAction::None;
  }
  if (changed) appEvents_.clear();  // nothing buffered under the old claim
  return Result::Ok;
}

Result ButtonService::authorize(OwnerId owner) const {
  if (!owner) return Result::Invalid;
  return owner == owner_ && grant_ ? Result::Ok : Result::Denied;
}

Result ButtonService::slot(ButtonKey key, ButtonGesture gesture, uint8_t& index) const {
  const ButtonMask k = mask(key);
  if (gesture > ButtonGesture::Double || !k || (k & (k - 1)) || k > mask(ButtonKey::Exit)) return Result::Invalid;
  if (!(k & safeKeys)) return Result::Denied;
  if (!(k & available_)) return Result::Unsupported;
  for (index = 0; index < Keys; ++index) {
    if (k == bit(index)) return Result::Ok;
  }
  return Result::Invalid;
}

Result ButtonService::setMapping(ButtonScene scene, ButtonKey key, ButtonGesture gesture, ButtonAction action) {
  if (scene > ButtonScene::Any || action > ButtonAction::VolumeDown) return Result::Invalid;
  uint8_t i;
  const Result r = slot(key, gesture, i);
  if (r != Result::Ok) return r;
  if ((previous_ & mask(key)) || phase_[i] != Phase::Idle) return Result::Busy;
  system_[idx(scene)][i][idx(gesture)] = action;
  return Result::Ok;
}

Result ButtonService::bind(OwnerId owner, ButtonKey key, ButtonGesture gesture, ButtonAction action) {
  const Result auth = authorize(owner);
  if (auth != Result::Ok) return auth;
  uint8_t i;
  const Result r = slot(key, gesture, i);
  if (r != Result::Ok) return r;
  if (action > ButtonAction::VolumeDown) return Result::Invalid;
  if (action > ButtonAction::Confirm) return Result::Denied;  // apps can declare only logical input actions
  if ((previous_ & mask(key)) || phase_[i] != Phase::Idle) return Result::Busy;
  auto& old = app_[i][idx(gesture)];
  if (old != action) {
    old = action;
    appEvents_.clear();  // no buffered event from a superseded declaration set
  }
  return Result::Ok;
}

ButtonService::Destination ButtonService::resolve(uint8_t key, ButtonGesture gesture) const {
  const uint8_t g = idx(gesture);
  auto a = system_[idx(scene_)][key][g];
  if (a == ButtonAction::None) a = system_[idx(ButtonScene::Any)][key][g];
  if (a != ButtonAction::None) return {a, false};
  if (app_[key][g] != ButtonAction::None) return {app_[key][g], true};  // cleared on every focus/grant change
  // An app in front: the keys it did not claim keep the system scene underneath (Player: volume).
  if (scene_ == ButtonScene::App && fallback_ != ButtonScene::Shell) return {system_[idx(fallback_)][key][g], false};
  return {ButtonAction::None, true};
}

void ButtonService::emit(uint8_t key, ButtonGesture gesture, ButtonFrame& frame) {
  const Destination d = resolve(key, gesture);
  if (d.action == ButtonAction::None) return;  // no raw fallback after capture
  const ButtonEvent ev{static_cast<ButtonKey>(bit(key)), gesture, d.action};
  if ((d.app ? appEvents_ : systemEvents_).push(ev) != Result::Ok) frame.status = Result::NoSpace;
}

void ButtonService::step(uint8_t key, uint32_t now, bool pressed, bool held, ButtonFrame& frame) {
  Phase& p = phase_[key];
  uint32_t& at = since_[key];
  // A second down at exactly DoubleMs qualifies; a slow poll can expire the
  // first short AND start a new contact on the same scan. Unsigned millis math.
  if (p == Phase::WaitSecond && now - at > DoubleMs) {
    emit(key, ButtonGesture::Short, frame);
    p = Phase::Idle;
  }
  if (pressed) {
    if (p == Phase::WaitSecond) {
      p = Phase::SecondDown;
    } else {
      if (resolve(key, ButtonGesture::Short).action == ButtonAction::None &&
          resolve(key, ButtonGesture::Long).action == ButtonAction::None &&
          resolve(key, ButtonGesture::Double).action == ButtonAction::None) return;
      p = Phase::FirstDown;
    }
    at = now;
  }
  if (p == Phase::Idle || p == Phase::WaitSecond) return;
  frame.consumed |= bit(key);
  // Count a long even if the loop first crosses the threshold on release.
  if (p != Phase::LongDone && now - at >= LongMs) {
    emit(key, ButtonGesture::Long, frame);
    p = Phase::LongDone;  // a held second contact replaces the pending tap
  }
  if (held) return;
  if (p == Phase::SecondDown) {
    emit(key, ButtonGesture::Double, frame);
  } else if (p == Phase::FirstDown) {
    if (resolve(key, ButtonGesture::Double).action != ButtonAction::None) {
      p = Phase::WaitSecond;
      at = now;
      return;
    }
    emit(key, ButtonGesture::Short, frame);
  }
  p = Phase::Idle;
}

ButtonFrame ButtonService::sample(uint32_t now, ButtonMask down, bool priority) {
  ButtonFrame frame{0, Result::Ok};
  // Unknown/reserved source, including its release, or a simultaneous chord:
  // cancel before advancing timers. No partial chord becomes a single tap.
  if (priority || ((down | previous_) & ~available_) || (down & (down - 1))) {
    fence();
    drain_ |= down & available_;
  } else {
    for (uint8_t i = 0; i < Keys; ++i) {
      const ButtonMask k = bit(i);
      if (!(drain_ & k)) step(i, now, (down & ~previous_ & k) != 0, (down & k) != 0, frame);
    }
  }
  frame.consumed |= drain_;
  drain_ &= down;  // report also on the final up, then re-arm
  previous_ = down;
  return frame;
}

Result ButtonService::takeSystem(ButtonEvent& out) { return systemEvents_.pop(out); }

Result ButtonService::takeApp(OwnerId owner, ButtonEvent& out) {
  const Result r = authorize(owner);
  return r == Result::Ok ? appEvents_.pop(out) : r;
}

int KeyGestureTracker::step(uint32_t now, bool pressed, bool released, bool held, GestureMask claimed,
                            ButtonGesture (&out)[2]) {
  int n = 0;
  const bool longOk = claimed & gestureBit(ButtonGesture::Long);
  const bool doubleOk = claimed & gestureBit(ButtonGesture::Double);
  const bool shortOk = claimed & gestureBit(ButtonGesture::Short);
  if (phase_ == Phase::WaitSecond && now - since_ > ButtonService::DoubleMs) {
    if (shortOk) out[n++] = ButtonGesture::Short;
    phase_ = Phase::Idle;
  }
  if (pressed) {
    phase_ = phase_ == Phase::WaitSecond ? Phase::SecondDown : Phase::FirstDown;
    since_ = now;
  }
  if (phase_ == Phase::Idle || phase_ == Phase::WaitSecond) return n;
  const bool down = held && !released;
  // As for sampled keys, a slow poll may first cross the threshold on release. Never
  // reinterpret a reserved long (e.g. BOOT/AI with only Short lent) as an application tap.
  if (phase_ != Phase::LongDone && now - since_ >= ButtonService::LongMs) {
    if (longOk && n < 2) out[n++] = ButtonGesture::Long;
    phase_ = Phase::LongDone;
  }
  if (down) return n;
  // Released (or the level is gone without a release edge this pass).
  if (phase_ == Phase::SecondDown) {
    if (n < 2) out[n++] = ButtonGesture::Double;
  } else if (phase_ == Phase::FirstDown) {
    if (doubleOk) {
      phase_ = Phase::WaitSecond;
      since_ = now;
      return n;
    }
    if (shortOk && n < 2) out[n++] = ButtonGesture::Short;
  }
  phase_ = Phase::Idle;
  return n;
}

}  // namespace bobo::svc
