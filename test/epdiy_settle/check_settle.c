// Host check of the EINK-4-Plus page-turn DU table (my_waveform_set_du_settle)
// and the trimmed pulse-probe length, compiled against the real my_waveform.c.
#include <stdio.h>
#include <stdlib.h>

#include "waveforms/my_waveform.h"

enum { kWhiten = 2, kDarken = 1, kDu = 0, kGl16 = 2 };

static int failures = 0;
#define CHECK(cond, ...)                 \
  do {                                   \
    if (!(cond)) {                       \
      printf("FAIL %s:%d: ", __FILE__, __LINE__); \
      printf(__VA_ARGS__);               \
      printf("\n");                      \
      ++failures;                        \
    }                                    \
  } while (0)

static const EpdWaveformPhases* phases(int mode) { return MY_WAVEFORM.mode_data[mode]->range_data[0]; }

static int action(const EpdWaveformPhases* p, int f, int to, int from) {
  return (p->luts[(f * 16 + to) * 4 + from / 4] >> (6 - 2 * (from % 4))) & 3;
}

// Frames that drive from -> to with `act`, and the last such frame (-1 none).
static int frames(const EpdWaveformPhases* p, int to, int from, int act, int* last) {
  int n = 0;
  *last = -1;
  for (int f = 0; f < p->phases; ++f) {
    if (action(p, f, to, from) == act) {
      ++n;
      *last = f;
    }
  }
  return n;
}

int main(void) {
  my_waveform_init();
  const EpdWaveformPhases* du = phases(kDu);
  int last;

  // Plain DU: the factory table, 20 frames, 18 frames of drive across the range.
  CHECK(du->phases == 20, "plain DU phases %d", du->phases);
  CHECK(frames(du, 15, 0, kWhiten, &last) == 18 && last == 17, "plain 0->15");
  CHECK(frames(du, 0, 15, kDarken, &last) == 18 && last == 17, "plain 15->0");
  CHECK(frames(du, 15, 14, kWhiten, &last) == 7, "plain 14->15 top-up");
  CHECK(frames(du, 0, 2, kDarken, &last) == 3, "plain 2->0 top-up");

  // Page table: the factory top-up counts appended after the drive.
  my_waveform_set_du_settle(7, 3);
  my_waveform_select_du_page(1);
  du = phases(kDu);
  CHECK(du->phases == 25, "page DU phases %d", du->phases);
  CHECK(frames(du, 15, 0, kWhiten, &last) == 25 && last == 24, "page 0->15 %d", frames(du, 15, 0, kWhiten, &last));
  CHECK(frames(du, 15, 7, kWhiten, &last) > 7 && last == 24, "page 7->15 settles");
  CHECK(frames(du, 0, 15, kDarken, &last) == 21 && last == 20, "page 15->0 %d", frames(du, 0, 15, kDarken, &last));
  CHECK(frames(du, 0, 8, kDarken, &last) >= 3 && last == 20, "page 8->0 settles");
  // Transitions that do not cross the range keep the factory drive.
  int lastPlain;
  my_waveform_select_du_page(0);
  const int plain1415 = frames(phases(kDu), 15, 14, kWhiten, &lastPlain);
  const int plain20 = frames(phases(kDu), 0, 2, kDarken, &lastPlain);
  my_waveform_select_du_page(1);
  CHECK(frames(du, 15, 14, kWhiten, &last) == plain1415 && last <= 17, "page 14->15 unchanged");
  CHECK(frames(du, 0, 2, kDarken, &last) == plain20 && last <= 17, "page 2->0 unchanged");
  // The page table adds nothing to unchanged pixels: black and white are never
  // driven, and grays (which DU binarizes in the factory table too) keep the
  // factory drive exactly.
  for (int f = 0; f < du->phases; ++f) {
    CHECK(action(du, f, 0, 0) == 0 && action(du, f, 15, 15) == 0, "page rail held pixel driven at %d", f);
  }
  for (int v = 1; v < 15; ++v) {
    my_waveform_select_du_page(0);
    int plainWhite = frames(phases(kDu), v, v, kWhiten, &last), plainBlack = frames(phases(kDu), v, v, kDarken, &last);
    my_waveform_select_du_page(1);
    CHECK(frames(du, v, v, kWhiten, &last) == plainWhite && frames(du, v, v, kDarken, &last) == plainBlack,
          "page %d->%d differs from the factory table", v, v);
  }
  // No whitening into black targets, no darkening into white ones.
  for (int to = 0; to < 16; ++to) {
    for (int from = 0; from < 16; ++from) {
      int l;
      if (to < 8) CHECK(frames(du, to, from, kWhiten, &l) == 0, "page whitens into %d from %d", to, from);
      if (to >= 8) CHECK(frames(du, to, from, kDarken, &l) == 0, "page darkens into %d from %d", to, from);
    }
  }
  my_waveform_select_du_page(0);
  CHECK(phases(kDu)->phases == 20, "back to plain DU");

  // 0/0 page table equals the plain table.
  my_waveform_set_du_settle(0, 0);
  my_waveform_select_du_page(1);
  CHECK(phases(kDu)->phases == 20 && frames(phases(kDu), 15, 0, kWhiten, &last) == 18, "0/0 page = plain");
  my_waveform_select_du_page(0);

  // Pulse probe: runs only its longest pulse; restore puts GL16 back at 48.
  const uint8_t ink[15] = {14, 12, 10, 8, 6, 6, 5, 4, 4, 3, 3, 3, 2, 2, 0};
  my_waveform_load_pulse_probe(ink, 15);
  const EpdWaveformPhases* gl = phases(kGl16);
  CHECK(gl->phases == 14, "probe phases %d", gl->phases);
  CHECK(frames(gl, 0, 15, kDarken, &last) == 14 && last == 13, "probe 15->0");
  CHECK(frames(gl, 10, 15, kDarken, &last) == 3, "probe 15->10");
  my_waveform_restore_gl16();
  CHECK(phases(kGl16)->phases == 48, "GL16 restored %d", phases(kGl16)->phases);

  if (failures) {
    printf("%d check(s) failed\n", failures);
    return 1;
  }
  printf("epdiy settle: all checks passed\n");
  return 0;
}
