// The portable display/renderer headers compile against a non-ESP bobo-hal backend (no Arduino, FreeRTOS,
// BoardConfig or driver header on the include path): what SiFli (bobo-sifli) needs to build GfxRenderer.
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <bobo/sys.h>
#include <bobo/power.h>

static_assert(HalDisplay::DISPLAY_WIDTH == 480 && HalDisplay::DISPLAY_HEIGHT == 800, "sizes come from the backend");
static_assert(sizeof(HalDisplay::Controller) == 1, "controller enum from the backend");

int main() {
  {
    bobo::power::Constraint render("check", bobo::power::Tier::T0_Active);
    if (bobo::power::host::activeConstraints() != 1) return 1;
  }
  return bobo::power::host::activeConstraints() == 0 ? 0 : 2;
}
