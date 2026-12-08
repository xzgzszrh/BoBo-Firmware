#include <GfxRenderer.h>
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <iterator>
#include "MappedInputManager.h"

namespace bobo::time { unsigned long millis() { return ::millis(); } }
namespace statusled { void update(bool) {} }

using namespace bobo::svc;
using B = MappedInputManager::Button;
namespace {
int ladder = 4095;
void contact(unsigned code, bool down) {
#if FREEINK_DEVICE_JIANSHU_Y1
  constexpr int pin[] = {18, 17, 43, 44, 42, 41};  // same enum order as the decoded HAL roles
  gpioLevels[pin[code]] = down ? LOW : HIGH;
#else
  constexpr int value[] = {1500, 3100, 2000, 2440, 350, 940};  // K1/K4/K2/K3/PU1/PD1
  ladder = down ? value[code] : 4095;
#endif
}
}
int main() {
  std::fill(std::begin(gpioLevels), std::end(gpioLevels), HIGH);
  gpioLevels[BoardConfig::ACTIVE.input.power] = BoardConfig::ACTIVE.input.powerActiveHigh ? LOW : HIGH;
  gpio.begin();
  InputManager::setAdcShareHook([](int) { return ladder; });
  GfxRenderer renderer;
  MappedInputManager input(gpio, renderer);
  input.configureAppLending({});  // no individual GPIO names for any of E39's ladder keys
  constexpr ButtonMask U = mask(ButtonKey::Up), D = mask(ButtonKey::Down), C = mask(ButtonKey::Confirm);
  const auto& m = input.logicalButtonMap();
  auto scan = [&] { fakeNow += 25; assert(input.updateWithPlaybackButtons(0, false) == 0); };
  auto settle = [&] { scan(); scan(); };
  settle();
  const ButtonMask sources = m.sources(U | D | C, AllGestures);
  input.setAppClaim(13, sources, AllGestures); scan();
  assert(input.appInputEpoch(13) && !input.sideKeysSampledForApps());
  struct Row { uint8_t code; B b; ButtonKey source; ButtonMask logical; };
  for (Row r : {Row{1,B::Confirm,ButtonKey::Confirm,C}, Row{2,B::Left,ButtonKey::Left,U},
                Row{3,B::Right,ButtonKey::Right,D}, Row{4,B::Up,ButtonKey::Up,U}, Row{5,B::Down,ButtonKey::Down,D}}) {
    assert(input.buttonPolicy().claimed(r.source) == AllGestures);
    assert(m.logicalKeys(mask(r.source)) == r.logical);
    contact(r.code, true); settle(); const auto down = input.hostedAppEdges(r.b);
    assert(down.pressed && down.held && !down.released);
    contact(r.code, false); settle(); const auto up = input.hostedAppEdges(r.b);
    assert(!up.pressed && !up.held && up.released);
  }
  contact(0,true); settle(); assert(input.isPressed(B::Back) && !input.appInputEpoch(13));
  contact(0,false); settle(); assert(input.wasReleased(B::Back) && !input.appInputEpoch(13));
  std::printf("%s key-only production input chain OK\n", BoardConfig::ACTIVE.name);
}
