/* Drawing helpers: text, shapes, the tab bar, covers and the player widgets.
 * Pure black and white; sizes follow the 480 x 800 mock-ups via px(). */
#include <stdio.h>
#include <string.h>

#include "ui.h"

/* ---- hit regions ------------------------------------------------------------------ */

#define MAX_HITS 64
static hit_t hits[MAX_HITS];
static int nhits;

void hits_reset(void) { nhits = 0; }

void hit_add(int x, int y, int w, int h, int action, int arg) {
  if (nhits < MAX_HITS) hits[nhits++] = (hit_t){x, y, w, h, action, arg};
}

const hit_t* hit_find(int x, int y) {
  for (int i = nhits - 1; i >= 0; --i) /* later (smaller, on top) first */
    if (x >= hits[i].x && x < hits[i].x + hits[i].w && y >= hits[i].y && y < hits[i].y + hits[i].h) return &hits[i];
  return NULL;
}

/* ---- text ------------------------------------------------------------------------- */

int text_w(int font, const char* s) { return bobo_text_width(font, s, false); }

void text(int font, int x, int y, const char* s, bool black) { bobo_draw_text(font, x, y, s, black, false); }

void text_bold(int font, int x, int y, const char* s, bool black) {
  bobo_draw_text(font, x, y, s, black, false);
  bobo_draw_text(font, x + 1, y, s, black, false);
}

void text_right(int font, int right, int y, const char* s) { text(font, right - text_w(font, s), y, s, true); }

void text_center(int font, int cx, int y, const char* s, bool black) { text(font, cx - text_w(font, s) / 2, y, s, black); }

void text_fitted(int font, int x, int y, int max_w, const char* s, bool bold) {
  char buf[256];
  text_fit(font, s, bold ? max_w - 1 : max_w, buf, sizeof(buf));
  if (bold)
    text_bold(font, x, y, buf, true);
  else
    text(font, x, y, buf, true);
}

/* ---- shapes ------------------------------------------------------------------------ */

void circle_fill(int cx, int cy, int r, bool black) { bobo_fill_round_rect(cx - r, cy - r, 2 * r, 2 * r, r, black); }

void circle_ring(int cx, int cy, int r, int lw, bool black) {
  bobo_draw_round_rect(cx - r, cy - r, 2 * r, 2 * r, lw, r, black);
}

void hline(int x, int y, int w) { bobo_fill_rect(x, y, w, 1, true); }

void triangle(int x, int y, int w, int h, bool right, bool black) {
  for (int r = 0; r < h; ++r) {
    const int t = 2 * r < h ? r : h - 1 - r;
    const int len = w * (2 * t + 1) / h;
    if (len <= 0) continue;
    bobo_fill_rect(right ? x : x + w - len, y + r, len, 1, black);
  }
}

/* ---- pills, tabs, small glyphs ---------------------------------------------------------- */

int pill_height(void) { return bobo_line_height(BOBO_FONT_SMALL) + px(8); }
int pill_width(const char* label) { return text_w(BOBO_FONT_SMALL, label) + px(22); }

void pill(int x, int y, const char* label, bool on, int action, int arg) {
  const int w = pill_width(label), h = pill_height();
  if (on)
    bobo_fill_round_rect(x, y, w, h, h / 2, true);
  else
    bobo_draw_round_rect(x, y, w, h, 2, h / 2, true);
  text(BOBO_FONT_SMALL, x + px(11), y + px(4), label, !on);
  if (action) hit_add(x - px(4), y - px(8), w + px(8), h + px(16), action, arg);
}

static int P(int v) { return v * px(26) / 26; }

static void tab_icon(int i, int x, int y, bool black) {
  const int lw = 2;
  switch (i) {
    case 0:
      circle_ring(x + P(13), y + P(13), P(10), lw, black);
      circle_ring(x + P(13), y + P(13), P(3), lw, black);
      break;
    case 1:
      bobo_draw_line(x + P(9), y + P(19), x + P(9), y + P(5), lw, black);
      bobo_draw_line(x + P(9), y + P(5), x + P(21), y + P(3), lw, black);
      bobo_draw_line(x + P(21), y + P(3), x + P(21), y + P(17), lw, black);
      circle_ring(x + P(6), y + P(19), P(3), lw, black);
      circle_ring(x + P(18), y + P(17), P(3), lw, black);
      break;
    case 2:
      bobo_draw_rect(x + P(3), y + P(3), P(20), P(20), lw, black);
      circle_ring(x + P(13), y + P(13), P(5), lw, black);
      break;
    default: {
      circle_ring(x + P(13), y + P(9), P(5), lw, black);
      static const int kShoulders[][2] = {{4, 23}, {6, 19}, {9, 17}, {13, 16}, {17, 17}, {20, 19}, {22, 23}};
      for (int k = 0; k + 1 < 7; ++k)
        bobo_draw_line(x + P(kShoulders[k][0]), y + P(kShoulders[k][1]), x + P(kShoulders[k + 1][0]),
                       y + P(kShoulders[k + 1][1]), lw, black);
      break;
    }
  }
}

void tab_bar(int active, int action) {
  const int w = bobo_screen_width(), h = bobo_screen_height();
  const int top = h - TAB_H;
  bobo_fill_rect(0, top, w, TAB_H, false);
  hline(0, top, w);
  static const char* const kLabels[4] = {"播放", "歌曲", "专辑", "歌手"};
  const int pad = px(12), tw = (w - 2 * pad) / 4;
  const int boxW = px(46), boxH = px(34), gap = px(4);
  const int lh = bobo_line_height(BOBO_FONT_SMALL);
  const int y0 = top + (TAB_H - boxH - gap - lh) / 2;
  for (int i = 0; i < 4; ++i) {
    const int cx = pad + tw * i + tw / 2;
    const bool on = i == active;
    if (on) bobo_fill_round_rect(cx - boxW / 2, y0, boxW, boxH, px(6), true);
    tab_icon(i, cx - P(13), y0 + (boxH - P(26)) / 2, !on);
    const int lx = cx - text_w(BOBO_FONT_SMALL, kLabels[i]) / 2;
    if (on)
      text_bold(BOBO_FONT_SMALL, lx, y0 + boxH + gap, kLabels[i], true);
    else
      text(BOBO_FONT_SMALL, lx, y0 + boxH + gap, kLabels[i], true);
    hit_add(pad + tw * i, top + 1, tw, TAB_H - 1, action, i);
  }
}

void chevron_right(int x, int cy) {
  const int s = px(5);
  bobo_draw_line(x, cy - s, x + s, cy, 2, true);
  bobo_draw_line(x + s, cy, x, cy + s, 2, true);
}

void chevron_left(int x, int cy) {
  const int s = px(5);
  bobo_draw_line(x + s, cy - s, x, cy, 2, true);
  bobo_draw_line(x, cy, x + s, cy + s, 2, true);
}

void chevron_down(int x, int cy) {
  const int s = px(4);
  bobo_draw_line(x, cy - s / 2, x + s, cy + s / 2, 2, true);
  bobo_draw_line(x + s, cy + s / 2, x + 2 * s, cy - s / 2, 2, true);
}

void eq_marker(int x, int y) {
  static const int kHeights[3] = {10, 20, 14};
  for (int i = 0; i < 3; ++i) {
    const int h = px(kHeights[i]);
    bobo_fill_rect(x + i * px(8), y + px(22) - h, px(5), h, true);
  }
}

void icon_prev(int x, int y, int s) {
  const int u = s / 40 ? s / 40 : 1;
  (void)u;
  bobo_fill_rect(x + s * 10 / 40, y + s * 8 / 40, s * 4 / 40, s * 24 / 40, true);
  triangle(x + s * 15 / 40, y + s * 8 / 40, s * 19 / 40, s * 24 / 40, false, true);
}

void icon_next(int x, int y, int s) {
  bobo_fill_rect(x + s * 26 / 40, y + s * 8 / 40, s * 4 / 40, s * 24 / 40, true);
  triangle(x + s * 6 / 40, y + s * 8 / 40, s * 19 / 40, s * 24 / 40, true, true);
}

void icon_headphones(int x, int y) {
  const int s = px(16);
  bobo_draw_round_rect(x + s * 2 / 16, y + s * 2 / 16, s * 12 / 16, s * 14 / 16, 2, s * 6 / 16, true);
  bobo_fill_rect(x + s * 2 / 16, y + s * 9 / 16, s * 12 / 16, s * 8 / 16, false);
  bobo_fill_rect(x + s * 1 / 16, y + s * 9 / 16, s * 4 / 16, s * 6 / 16, true);
  bobo_fill_rect(x + s * 11 / 16, y + s * 9 / 16, s * 4 / 16, s * 6 / 16, true);
}

void icon_speaker(int x, int y) {
  const int s = px(16);
  bobo_fill_rect(x + s * 2 / 16, y + s * 6 / 16, s * 3 / 16, s * 5 / 16, true);
  triangle(x + s * 4 / 16, y + s * 3 / 16, s * 5 / 16, s * 11 / 16, false, true);
  bobo_draw_line(x + s * 11 / 16, y + s * 5 / 16, x + s * 12 / 16, y + s * 8 / 16, 2, true);
  bobo_draw_line(x + s * 12 / 16, y + s * 9 / 16, x + s * 11 / 16, y + s * 12 / 16, 2, true);
}

void icon_folder(int cx, int cy, bool black) {
  const int w = px(22), h = px(16);
  const int x = cx - w / 2, y = cy - h / 2;
  bobo_draw_rect(x, y + px(3), w, h - px(3), 2, black);
  bobo_fill_rect(x, y, w * 2 / 5, px(4), black);
}

/* ---- the player's widgets ---------------------------------------------------------------- */

void vinyl(int x, int y, int d) {
  const int r = d / 2, cx = x + r, cy = y + r;
  circle_fill(cx, cy, r, true);
  /* Grooves: hairline rings between the rim and the label. */
  for (int k = 1; k <= 5; ++k) circle_ring(cx, cy, r - k * (r - px(43)) / 6, 1, false);
  circle_fill(cx, cy, px(43), false);
  circle_ring(cx, cy, px(43), 2, true);
  circle_fill(cx, cy, px(5), true);
}

void play_button(int cx, int cy, int d, bool playing) {
  circle_fill(cx, cy, d / 2, true);
  const int bh = px(30);
  if (playing) {
    const int bw = px(8), gap = px(10);
    bobo_fill_rect(cx - gap / 2 - bw, cy - bh / 2, bw, bh, false);
    bobo_fill_rect(cx + gap / 2, cy - bh / 2, bw, bh, false);
  } else {
    const int tw = px(26);
    triangle(cx - tw / 2 + px(3), cy - bh / 2, tw, bh, true, false);
  }
}

void progress_bar(int x, int y, int w, uint32_t pos, uint32_t dur) {
  bobo_fill_rect(x, y + 1, w, 1, true);
  bobo_fill_rect(x, y + 2, w, 1, true);
  const int fill = dur ? (int)muldiv((uint32_t)w, pos > dur ? dur : pos, dur) : 0;
  if (fill > 0) bobo_fill_rect(x, y, fill, px(4), true);
  char a[16], b[16];
  format_time(pos, a, sizeof(a));
  format_time(dur, b, sizeof(b));
  const int ty = y + px(4) + px(8);
  text(BOBO_FONT_SMALL, x, ty, a, true);
  text_right(BOBO_FONT_SMALL, x + w, ty, b);
}

void placeholder_cover(int x, int y, int size, const char* title) {
  bobo_fill_rect(x, y, size, size, true);
  const bool large = size >= px(100);
  /* Small thumbnails get a slightly wider ring so the character fits inside. */
  circle_ring(x + size / 2, y + size / 2, size * (large ? 30 : 38) / 100, large ? 2 : 1, false);
  char c[8];
  first_char(title, c, sizeof(c));
  const int font = size >= px(200) ? BOBO_FONT_TITLE : large ? BOBO_FONT_BODY : BOBO_FONT_SMALL;
  text_center(font, x + size / 2, y + size / 2 - bobo_line_height(font) / 2, c, false);
}

bool album_cover(int album, int cls, int x, int y, const char* title) {
  const int size = cover_px(cls);
  if (album >= 0 && cover_draw(album, cls, x, y)) return false;
  if (album >= 0 && lib.albums[album].art != COVER_NONE) {
    /* Art may exist and is being converted: a quiet frame until it is ready. */
    bobo_fill_rect(x, y, size, size, false);
    bobo_draw_rect(x, y, size, size, 1, true);
    return true;
  }
  gen_cover(album, x, y, size, title);
  return false;
}

void avatar(int cx, int cy, int d, const char* name, bool filled) {
  if (filled)
    circle_fill(cx, cy, d / 2, true);
  else
    circle_ring(cx, cy, d / 2, 2, true);
  char c[8];
  first_char(name, c, sizeof(c));
  text_center(BOBO_FONT_TITLE, cx, cy - bobo_line_height(BOBO_FONT_TITLE) / 2, c, !filled);
}

void list_head(int top, const char* title, const char* aside) {
  const int w = bobo_screen_width();
  text(BOBO_FONT_TITLE, SIDE, top + px(26), title, true);
  if (aside && aside[0]) text_right(BOBO_FONT_SMALL, w - SIDE, top + px(34), aside);
  hline(SIDE, top + px(60), w - 2 * SIDE);
}

void pager(int y, int page, int pages, int prev_action, int next_action) {
  if (pages <= 1) return;
  const int w = bobo_screen_width();
  char label[32];
  snprintf(label, sizeof(label), "%d / %d", page + 1, pages);
  const int tw = text_w(BOBO_FONT_SMALL, label);
  const int cx = w / 2;
  const int lh = bobo_line_height(BOBO_FONT_SMALL);
  text(BOBO_FONT_SMALL, cx - tw / 2, y, label, true);
  chevron_left(cx - tw / 2 - px(22) - px(5), y + lh / 2);
  chevron_right(cx + tw / 2 + px(22), y + lh / 2);
  hit_add(0, y - px(14), cx, lh + px(28), prev_action, 0);
  hit_add(cx, y - px(14), w - cx, lh + px(28), next_action, 0);
}

void toast(const char* message) {
  const int w = bobo_screen_width(), h = bobo_screen_height();
  const int tw = text_w(BOBO_FONT_SMALL, message) + px(32);
  const int th = bobo_line_height(BOBO_FONT_SMALL) + px(16);
  const int x = (w - tw) / 2, y = h - TAB_H - th - px(16);
  bobo_fill_round_rect(x, y, tw, th, th / 2, true);
  text(BOBO_FONT_SMALL, x + px(16), y + px(8), message, false);
}
