#pragma once

#include "ButtonService.h"

namespace bobo::svc {

// Firmware board declarations. Entries are in ButtonService::LendSlots order (mapped roles,
// not GPIO numbers). A zero gesture mask means no physical source. Never enter a synthesized
// Power/Home/Back/AI gesture here. The three destinations use the public up/down/confirm bits.
enum class ButtonBoard { Metalio397, Metalio47, JianShuY1, E39P1, E39P1_42, Gyd7n6, Unknown };
struct BoardButtonMap {
  struct Binding { ButtonMask logical; GestureMask gestures; };
  Binding roles[ButtonService::LendSlots];

  constexpr ButtonMask sources(ButtonMask logical, GestureMask gestures) const {
    ButtonMask result = 0;
    for (unsigned i = 0; i < ButtonService::LendSlots; ++i)
      if ((roles[i].logical & logical) && (roles[i].gestures & gestures)) result |= 1u << i;
    return result;
  }
  constexpr ButtonMask logicalKeys(ButtonMask sources) const {
    ButtonMask result = 0;
    for (unsigned i = 0; i < ButtonService::LendSlots; ++i)
      if ((sources & (1u << i)) && roles[i].gestures) result |= roles[i].logical;
    return result;
  }
  constexpr GestureMask gesturesFor(ButtonMask logical) const {
    GestureMask result = 0;
    for (const Binding& b : roles) if (b.logical == logical) result |= b.gestures;
    return result;
  }
};

constexpr BoardButtonMap boardButtonMap(ButtonBoard board, ButtonMask detected = ButtonService::LendableRoles) {
  constexpr ButtonMask up = mask(ButtonKey::Up), down = mask(ButtonKey::Down), ok = mask(ButtonKey::Confirm);
  constexpr GestureMask tap = gestureBit(ButtonGesture::Short);
  switch (board) {
    case ButtonBoard::Metalio397:  // TCA9555 vol+/-, CST816S cover HOME/NEXT/PREV, BOOT GPIO0
    case ButtonBoard::Metalio47:   // TCA9555 vol+/-, FT6336U cover HOME/PREV/NEXT, BOOT GPIO61
      return {{{up, AllGestures}, {down, AllGestures}, {}, {}, {ok, tap}}};
    case ButtonBoard::JianShuY1:  // side up/down GPIO42/41; front Back/Left/Right/OK GPIO18/43/44/17
    case ButtonBoard::E39P1:     // both E39 profiles: GPIO9 ADC ladder. PU1/K2 previous, PD1/K3 next,
    case ButtonBoard::E39P1_42:  // K4 confirm; K1 back and GPIO15 power never lent. One ladder key at a time.
      return {{{up, AllGestures}, {down, AllGestures}, {up, AllGestures}, {down, AllGestures}, {ok, AllGestures}}};
    case ButtonBoard::Gyd7n6: {  // PA34 + ADC6: KEY2/KEY3. KEY2 hold -> AI; KEY1 power is never confirm here.
      BoardButtonMap m{{{up, tap | gestureBit(ButtonGesture::Double)}, {down, AllGestures}, {}, {}, {}}};
      for (unsigned i = 0; i < ButtonService::LendSlots; ++i) if (!(detected & (1u << i))) m.roles[i] = {};
      return m;
    }
    default: return {};  // new boards opt in explicitly
  }
}

}  // namespace bobo::svc
