// Host test for src/activities/reader/AaCatchUp.h: sh test/aa_catchup/run.sh
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

#include "activities/reader/AaCatchUp.h"

namespace {
int failures = 0;

void check(bool ok, const char* what, int line) {
  if (ok) return;
  std::printf("FAIL line %d: %s\n", line, what);
  ++failures;
}
#define CHECK(x) check((x), #x, __LINE__)

// One turn whose page reaches the screen renderMs later, reported straight away.
void turn(AaCatchUp& aa, uint32_t at, bool owed, uint32_t renderMs = 0) {
  aa.input(at);
  aa.pageShown(at + renderMs, owed);
}

void slowAaPageNeverDue() {
  AaCatchUp aa;
  turn(aa, 0, false, 200);
  CHECK(!aa.poll(1000, true));
  CHECK(!aa.poll(60000, true));
}

void burstDueOnceAfterSettle() {
  AaCatchUp aa;
  for (uint32_t at : {0u, 300u, 600u, 900u}) {
    turn(aa, at, true);
    CHECK(!aa.poll(at + 1, true));
  }
  CHECK(!aa.poll(1599, true));
  CHECK(aa.poll(1600, true));
  CHECK(!aa.poll(1601, true));
  CHECK(!aa.poll(5000, true));
}

void inputCancelsAndRearms() {
  AaCatchUp aa;
  for (uint32_t at : {0u, 300u, 600u, 900u}) turn(aa, at, true);
  CHECK(!aa.poll(1400, true));
  aa.input(1500);
  CHECK(!aa.poll(1600, true));
  CHECK(!aa.poll(2199, true));
  CHECK(aa.poll(2200, true));
  CHECK(!aa.poll(2300, true));
}

void oncePerOwedPage() {
  AaCatchUp aa;
  turn(aa, 0, true);
  CHECK(aa.poll(700, true));
  CHECK(!aa.poll(800, true));
  aa.input(5000);  // a turn with no page yet: nothing owed
  CHECK(!aa.poll(6000, true));
  aa.pageShown(5100, true);  // its page went up B/W
  CHECK(!aa.poll(5799, true));
  CHECK(aa.poll(5800, true));
  CHECK(!aa.poll(9000, true));
  turn(aa, 10000, false);  // the next page had its grays
  CHECK(!aa.poll(20000, true));
}

void quietGate() {
  AaCatchUp aa;
  turn(aa, 0, true);
  CHECK(!aa.poll(1000, false));
  CHECK(!aa.poll(3000, false));
  CHECK(aa.poll(3001, true));
  CHECK(!aa.poll(3002, true));
}

void lateRenderFromShownAt() {
  AaCatchUp aa;
  turn(aa, 0, true, 1500);  // a chapter build kept the page off the screen
  CHECK(!aa.poll(1600, true));
  CHECK(!aa.poll(2199, true));
  CHECK(aa.poll(2200, true));
}

void inputBeforeReportCounts() {
  AaCatchUp aa;
  aa.input(0);
  aa.input(1010);              // after the render ended at 1000, before loop() picked it up
  aa.pageShown(1000, true);
  CHECK(!aa.poll(1700, true));
  CHECK(aa.poll(1710, true));
}

void clearDrops() {
  AaCatchUp aa;
  turn(aa, 0, true);
  aa.clear();
  CHECK(!aa.poll(5000, true));
}

void wraparound() {
  AaCatchUp aa;
  const uint32_t t0 = 0xFFFFFE00u;
  for (uint32_t step = 0; step < 4; ++step) turn(aa, t0 + step * 300u, true);  // last turn at 0x00000184
  const uint32_t last = t0 + 900u;
  CHECK(last < t0);  // crossed zero
  CHECK(!aa.poll(last + 699u, true));
  CHECK(aa.poll(last + 700u, true));
  CHECK(!aa.poll(last + 701u, true));

  AaCatchUp late;
  late.input(0xFFFFFF00u);
  late.pageShown(0x00000100u, true);  // render finished after the wrap
  CHECK(!late.poll(0x00000100u + 699u, true));
  CHECK(late.poll(0x00000100u + 700u, true));
}

void owedPolicy() {
  static_assert(AaCatchUp::owed(true, true, false, false, false, true));
  static_assert(AaCatchUp::owed(true, false, true, false, false, true));
  static_assert(AaCatchUp::owed(true, false, false, true, false, true));
  static_assert(!AaCatchUp::owed(true, false, false, false, false, true));  // had its grays
  static_assert(!AaCatchUp::owed(false, true, true, true, false, true));    // AA off
  static_assert(!AaCatchUp::owed(true, true, false, false, true, true));    // images
  static_assert(!AaCatchUp::owed(true, true, false, false, false, false));  // no grayscale panel
  for (int bits = 0; bits < 64; ++bits) {
    const bool textAa = bits & 1, fast = bits & 2, hint = bits & 4, memory = bits & 8, images = bits & 16,
               gray = bits & 32;
    const bool want = textAa && !images && gray && (fast || hint || memory);
    CHECK(AaCatchUp::owed(textAa, fast, hint, memory, images, gray) == want);
  }
}
}  // namespace

int main() {
  slowAaPageNeverDue();
  burstDueOnceAfterSettle();
  inputCancelsAndRearms();
  oncePerOwedPage();
  quietGate();
  lateRenderFromShownAt();
  inputBeforeReportCounts();
  clearDrops();
  wraparound();
  owedPolicy();
  if (failures) {
    std::printf("aa_catchup: %d failure(s)\n", failures);
    return EXIT_FAILURE;
  }
  std::printf("aa_catchup: all passed\n");
  return EXIT_SUCCESS;
}
