#include "BoardButtonMap.h"

#include <cassert>
#include <cstdio>
#include <initializer_list>

using namespace bobo::svc;
using B = ButtonBoard;
constexpr ButtonMask U = mask(ButtonKey::Up), D = mask(ButtonKey::Down), L = mask(ButtonKey::Left),
                     R = mask(ButtonKey::Right), C = mask(ButtonKey::Confirm);
constexpr GestureMask S = gestureBit(ButtonGesture::Short), H = gestureBit(ButtonGesture::Long),
                      T = gestureBit(ButtonGesture::Double);

int main() {
  for (auto board : {B::Metalio397, B::Metalio47, B::JianShuY1, B::E39P1, B::E39P1_42, B::Gyd7n6, B::Unknown}) {
    const auto m = boardButtonMap(board);
    const bool metalio = board == B::Metalio397 || board == B::Metalio47;
    const bool buttons = board == B::JianShuY1 || board == B::E39P1 || board == B::E39P1_42;
    const bool si = board == B::Gyd7n6;
    assert(m.gesturesFor(U) == (buttons || metalio ? AllGestures : si ? S | T : 0));
    assert(m.gesturesFor(D) == (board == B::Unknown ? 0 : AllGestures));
    assert(m.gesturesFor(C) == (buttons ? AllGestures : metalio ? S : 0));
    assert(!m.gesturesFor(L) && !m.gesturesFor(R));
    assert(m.logicalKeys(0xffff) == (buttons || metalio ? U | D | C : si ? U | D : 0));
    assert(m.sources(U, S) == (buttons ? U | L : board != B::Unknown ? U : 0));
    assert(m.sources(D, S) == (buttons ? D | R : board != B::Unknown ? D : 0));
    assert(m.logicalKeys(L) == (buttons ? U : 0));
    assert(m.logicalKeys(R) == (buttons ? D : 0));
    assert(!m.sources(L | R | 0xffe0, AllGestures));  // no Lua raw left/right, aliases, or reserved roles
    for (unsigned g = 1; g <= AllGestures; ++g) {
      for (unsigned wanted = 0; wanted < 32; ++wanted) {
        const auto src = m.sources(wanted, g);
        const auto lent = m.logicalKeys(src);
        assert(!(lent & ~wanted));
        for (const auto key : {U, D, C}) assert(bool(lent & key) == bool((wanted & key) && (m.gesturesFor(key) & g)));
      }
    }
  }
  // A failed key ladder must not advertise keys; the one available key does not imply its peer.
  assert(!boardButtonMap(B::Gyd7n6, 0).logicalKeys(0xffff));
  assert(boardButtonMap(B::Gyd7n6, U).logicalKeys(0xffff) == U);
  assert(!boardButtonMap(B::Gyd7n6).sources(U, H));
  // Missing an intermediate scan must not convert a reserved hold into a short AI-key click.
  KeyGestureTracker tracker;
  ButtonGesture out[2];
  assert(!tracker.step(100, true, false, true, S, out));
  assert(!tracker.step(650, false, true, false, S, out));
  std::puts("All board declarations: discovery, claim expansion, reverse delivery and reserved gestures OK");
}
