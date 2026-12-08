/* Drawing helpers for the player's screens (pure black and white). */
#pragma once

#include "music.h"

#define SIDE px(24)
#define TAB_H px(74)

typedef struct {
  int x, y, w, h, action, arg;
} hit_t;

void hits_reset(void);
void hit_add(int x, int y, int w, int h, int action, int arg);
const hit_t* hit_find(int x, int y);

void text(int font, int x, int y, const char* s, bool black);
void text_bold(int font, int x, int y, const char* s, bool black); /* the UI font has no bold: double strike */
void text_right(int font, int right, int y, const char* s);
void text_center(int font, int cx, int y, const char* s, bool black);
void text_fitted(int font, int x, int y, int max_w, const char* s, bool bold);
int text_w(int font, const char* s);

void circle_fill(int cx, int cy, int r, bool black);
void circle_ring(int cx, int cy, int r, int lw, bool black);
void hline(int x, int y, int w);
void triangle(int x, int y, int w, int h, bool right, bool black); /* pointing right or left */

int pill_width(const char* label);
int pill_height(void);
void pill(int x, int y, const char* label, bool on, int action, int arg);
void tab_bar(int active, int action);
void chevron_right(int x, int cy);
void chevron_down(int x, int cy);
void chevron_left(int x, int cy);
void eq_marker(int x, int y);
void icon_prev(int x, int y, int s);
void icon_next(int x, int y, int s);
void icon_headphones(int x, int y);
void icon_speaker(int x, int y);
void icon_folder(int cx, int cy, bool black);
void vinyl(int x, int y, int d);
void play_button(int cx, int cy, int d, bool playing);
void progress_bar(int x, int y, int w, uint32_t pos, uint32_t dur);
/* Black square, white ring, the first character (when the square is large). */
void placeholder_cover(int x, int y, int size, const char* title);
/* gencover.c: the generated 「声波」/「唱纹」 cover of an album without art (covers.html). */
void gen_cover(int album, int x, int y, int size, const char* fallback_title);
void gen_cover_reset(void); /* album indices changed (rescan) */
/* The album's cached cover, else a generated one; true when the real cover may exist but is not made yet. */
bool album_cover(int album, int cls, int x, int y, const char* title);
void avatar(int cx, int cy, int d, const char* name, bool filled);
void list_head(int top, const char* title, const char* aside);
void pager(int y, int page, int pages, int prev_action, int next_action);
void toast(const char* message);
