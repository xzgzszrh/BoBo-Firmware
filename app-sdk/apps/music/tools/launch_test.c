/* Run the real app entry with distinct host labels. Unimplemented host calls
 * (including outlines and any early file/PCM call) are traps. */
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#include "bobo_app.h"
#include "system_player.h"

int app_main(int, char**);
static jmp_buf legacy;
static bobo_event_t events[2];
static int used, rows, fill_top, fill_bottom, selected;
static char* args[MUSIC_PICKER_ARGC + 1] = {
    "music", "/apps/music", NULL, "Heading", "System", "Background hint", "Classic", "Foreground hint", NULL};
void __wrap_player_init(void) { longjmp(legacy, 1); }
int bobo_screen_width(void) { return 480; }
int bobo_draw_header(const char* title) {
  assert(!strcmp(title, args[MUSIC_ARG_TITLE]));
  return 64;
}
int bobo_line_height(int font) {
  (void)font;
  return 24;
}
void bobo_clear(void) { rows = fill_top = fill_bottom = 0; }
void bobo_refresh(int mode) {
  (void)mode;
  assert(rows == 4 && fill_bottom > fill_top);
}
void bobo_fill_rect(int x, int y, int w, int h, bool black) {
  assert(x >= 0 && w > 0 && h > 0 && black && !fill_bottom);
  fill_top = y;
  fill_bottom = y + h;
}
void bobo_draw_text(int font, int x, int y, const char* s, bool black, bool bold) {
  (void)font;
  (void)x;
  (void)bold;
  assert(rows < 4 && !strcmp(s, args[MUSIC_ARG_SYSTEM + rows]));
  assert(black == (rows / 2 != selected) && black == !(y >= fill_top && y < fill_bottom));
  ++rows;
}
bool bobo_wait_event(bobo_event_t* ev, uint32_t ms) {
  assert(ms && used < 2);
  *ev = events[used++];
  if (ev->type == BOBO_EV_BUTTON && ev->button == BOBO_BTN_DOWN) selected ^= 1;
  return true;
}
static int launch(int argc, char* marker) {
  args[MUSIC_ARG_MARKER] = marker;
  selected = used = 0;
  if (setjmp(legacy)) return -1;
  return app_main(argc, args);
}
int main(void) {
  assert(launch(2, NULL) == -1 && !used);
  assert(launch(3, "bobo.official-music.picker/1") == -1 && !used);
  assert(launch(MUSIC_PICKER_ARGC, "unknown") == -1 && !used);
  events[0] = (bobo_event_t){.type = BOBO_EV_BUTTON, .button = BOBO_BTN_CONFIRM};
  assert(launch(MUSIC_PICKER_ARGC, MUSIC_PICKER_V2) == MUSIC_OPEN_PICKER && used == 1);
  events[0] = (bobo_event_t){.type = BOBO_EV_EXIT};
  assert(launch(MUSIC_PICKER_ARGC, MUSIC_PICKER_V2) == 0 && used == 1);
  events[0] = (bobo_event_t){.type = BOBO_EV_BUTTON, .button = BOBO_BTN_DOWN};
  events[1] = (bobo_event_t){.type = BOBO_EV_BUTTON, .button = BOBO_BTN_CONFIRM};
  assert(launch(MUSIC_PICKER_ARGC, MUSIC_PICKER_V2) == -1 && used == 2);
  args[MUSIC_ARG_CLASSIC] = NULL;
  assert(launch(MUSIC_PICKER_ARGC, MUSIC_PICKER_V2) == 0 && !used);
  puts("PASS app_main: legacy fallback, host labels, inverted selection, private intent before PCM, cancel, classic");
}
