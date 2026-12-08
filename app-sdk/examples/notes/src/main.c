// 便签: one note kept in the app's state store. Shows the note; Confirm or a
// tap edits it with the system keyboard; Back closes the app.
#include <string.h>

#include "bobo_app.h"

static char note[600];

// Draws `text` wrapped to `width`, one UTF-8 character at a time.
static void draw_wrapped(const char *text, int x, int y, int width, int bottom) {
  const int line_h = bobo_line_height(BOBO_FONT_BODY) + 6;
  char line[160];
  size_t len = 0;
  for (const char *p = text; *p && y + line_h <= bottom;) {
    size_t n = 1;
    const unsigned char c = (unsigned char)*p;
    if (c >= 0xF0)
      n = 4;
    else if (c >= 0xE0)
      n = 3;
    else if (c >= 0xC0)
      n = 2;
    const bool newline = *p == '\n';
    bool full = len + n >= sizeof(line);
    if (!newline && !full) {
      memcpy(line + len, p, n);
      line[len + n] = '\0';
      full = len > 0 && bobo_text_width(BOBO_FONT_BODY, line, false) > width;
    }
    if (newline || full) {
      line[len] = '\0';
      bobo_draw_text(BOBO_FONT_BODY, x, y, line, true, false);
      y += line_h;
      len = 0;
      if (newline) p += 1;
      continue;  // a character that did not fit starts the next line
    }
    len += n;
    p += n;
  }
  if (len && y + line_h <= bottom) {
    line[len] = '\0';
    bobo_draw_text(BOBO_FONT_BODY, x, y, line, true, false);
  }
}

static void draw(void) {
  const int w = bobo_screen_width();
  const int h = bobo_screen_height();
  bobo_clear();
  const int top = bobo_draw_header("便签") + 16;
  const int side = 24;
  bobo_draw_round_rect(side, top, w - 2 * side, h - top - 80, 2, 12, true);
  if (note[0])
    draw_wrapped(note, side + 18, top + 18, w - 2 * side - 36, h - 100);
  else
    bobo_draw_text(BOBO_FONT_BODY, side + 18, top + 18, "还没有内容，点一下开始写。", true, false);
  const char *hint = "点击或确认键编辑 · 返回键退出";
  bobo_draw_text(BOBO_FONT_SMALL, (w - bobo_text_width(BOBO_FONT_SMALL, hint, false)) / 2, h - 56, hint, true, false);
  bobo_refresh(BOBO_REFRESH_FAST);
}

static void edit(void) {
  char text[sizeof(note)];
  if (!bobo_keyboard("编辑便签", note, text, sizeof(text), false)) return;
  strcpy(note, text);
  bobo_state_set("note", note);
}

int app_main(int argc, char *argv[]) {
  (void)argc;
  bobo_log("notes: started in %s", argv[1]);
  if (bobo_state_get("note", note, sizeof(note)) < 0) note[0] = '\0';
  bool dirty = true;
  for (;;) {
    if (dirty) draw();
    dirty = false;
    bobo_event_t ev;
    if (!bobo_wait_event(&ev, 60000)) continue;
    if (ev.type == BOBO_EV_EXIT) return 0;
    if (ev.type == BOBO_EV_REDRAW) dirty = true;
    if (ev.type == BOBO_EV_BUTTON && ev.button == BOBO_BTN_BACK) return 0;
    if ((ev.type == BOBO_EV_BUTTON && ev.button == BOBO_BTN_CONFIRM) || ev.type == BOBO_EV_TAP) {
      edit();
      dirty = true;
    }
  }
}
