// The owner epoch moves on a real owner change only (src/network/OwnerEpoch.h).
// g++ -std=c++17 -I src test/owner_epoch/OwnerEpochTest.cpp && ./a.out
#include <cassert>
#include <cstdio>

#include "network/OwnerEpoch.h"

using bobocloud::advanceOwnerEpoch;
using bobocloud::OwnerIdentity;

int main() {
  const OwnerIdentity guest{};
  const OwnerIdentity a{true, "11111111-1111-4111-8111-111111111111", "alice"};
  const OwnerIdentity aNoId{true, "", "alice"};
  const OwnerIdentity b{true, "22222222-2222-4222-8222-222222222222", "bob"};
  uint32_t epoch = 1;

  // Heartbeat check-ins re-sending the same owner (nickname/avatar/update may differ): no change.
  for (int i = 0; i < 1000; ++i) assert(!advanceOwnerEpoch(epoch, a, a));
  assert(!advanceOwnerEpoch(epoch, guest, guest));
  // Stale owner fields while unbound are still "no owner".
  assert(!advanceOwnerEpoch(epoch, guest, OwnerIdentity{false, "x", "y"}));
  assert(epoch == 1);

  // Bind, switch, unbind, rebind: every real change moves the epoch; A -> B -> A is three epochs.
  assert(advanceOwnerEpoch(epoch, guest, a) && epoch == 2);
  assert(advanceOwnerEpoch(epoch, a, b) && epoch == 3);
  assert(advanceOwnerEpoch(epoch, b, a) && epoch == 4);
  assert(advanceOwnerEpoch(epoch, a, guest) && epoch == 5);
  // The account id first learned from a newer cloud: the pet scope changes, so it is an owner change.
  assert(advanceOwnerEpoch(epoch, aNoId, a) && epoch == 6);

  // Never wraps to 0 (0 is used as "never captured").
  epoch = 0xffffffffu;
  assert(advanceOwnerEpoch(epoch, a, b) && epoch == 1);
  std::puts("owner_epoch: PASS");
  return 0;
}
