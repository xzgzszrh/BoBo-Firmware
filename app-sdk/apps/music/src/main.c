/* 音乐: plays MP3, FLAC and WAV from the TF card. Four tabs (播放 / 歌曲 /
 * 专辑 / 歌手), album / artist / folder pages and the play queue. The app
 * task decodes into the host's audio buffer between events; drawing takes
 * the display for one frame at a time (a FAST refresh, HALF after the screen
 * was covered or when the big cover changes). */
#include <stdio.h>
#include <string.h>

#include "ui.h"
#include "system_player.h"

enum {
  PG_PLAYING,
  PG_SONGS,
  PG_ALBUMS,
  PG_ARTISTS,
  PG_ALBUM,
  PG_ARTIST,
  PG_FOLDER,
  PG_QUEUE,
  PG_COUNT
};

enum {
  A_NONE,
  A_TAB,
  A_PLAY,
  A_PREV,
  A_NEXT,
  A_SEEK,
  A_SHUFFLE,
  A_REPEAT,
  A_VOLUME,
  A_QUEUE,
  A_SONG,
  A_PAGE_PREV,
  A_PAGE_NEXT,
  A_PLAY_ALL,
  A_SHUFFLE_ALL,
  A_SORT,
  A_RESCAN,
  A_ALBUM,
  A_ARTIST,
  A_FOLDER,
  A_MODE,
  A_BACK,
  A_VOL_DOWN,
  A_VOL_UP,
  A_VOL_CLOSE,
  A_QUEUE_SONG,
};

#define SONG_ROWS 8
#define DETAIL_ROWS 7
#define ARTIST_ROWS 7
#define GRID 4
#define PROGRESS_EVERY_MS 10000
#define SAVE_EVERY_MS 30000

static int page = PG_SONGS;
static int pageNo[PG_COUNT];
static int detail = -1;    /* album / artist / folder of a detail page */
static int detailFrom = PG_SONGS;
static int songSort;       /* 0 by title, 1 by artist */
static int albumSort = 1;  /* 0 by name, 1 by artist */
static bool folderMode;
static bool volumeOpen;
static bool dirty = true;
static bool wantHalf = true;
static int fastCount;
static char toastText[64];
static uint32_t toastUntil;
static int coverJobs[8], coverClass[8], ncoverJobs;
static bool exitRequested;
static int lhSmall, lhBody, lhTitle;

static int screen_w(void) { return bobo_screen_width(); }
static int screen_h(void) { return bobo_screen_height(); }

static void show_toast(const char* message) {
  snprintf(toastText, sizeof(toastText), "%s", message);
  toastUntil = bobo_millis() + 2500;
  dirty = true;
}

static void show_error(void) {
  if (!player.error) return;
  if (player.error == BOBO_AUDIO_ERR_BUSY)
    show_toast("语音助手正在使用扬声器");
  else if (player.error == BOBO_AUDIO_ERR_NOMEM)
    show_toast("内存不足，无法播放");
  else if (player.error == -100)
    show_toast("这些文件无法播放");
  else
    show_toast("扬声器没有启动");
  player.error = 0;
}

static void queue_cover(int album, int cls) {
  for (int i = 0; i < ncoverJobs; ++i)
    if (coverJobs[i] == album && coverClass[i] == cls) return;
  if (ncoverJobs < 8) {
    coverJobs[ncoverJobs] = album;
    coverClass[ncoverJobs++] = cls;
  }
}

static int tab_of(int pg) {
  switch (pg) {
    case PG_PLAYING:
    case PG_QUEUE:
      return 0;
    case PG_SONGS:
      return 1;
    case PG_ALBUMS:
    case PG_ALBUM:
      return 2;
    default:
      return 3;
  }
}

static int pages_of(int n, int per) { return n <= 0 ? 1 : (n + per - 1) / per; }

/* The songs a list page shows, in its order. */
static int page_songs(const uint16_t** list) {
  switch (page) {
    case PG_SONGS:
      *list = songSort ? lib.artist_songs : lib.by_title;
      return lib.nsongs;
    case PG_ALBUM:
      return context_songs(CTX_ALBUM, detail, list);
    case PG_ARTIST:
      return context_songs(CTX_ARTIST, detail, list);
    case PG_FOLDER:
      return context_songs(CTX_FOLDER, detail, list);
    case PG_QUEUE:
      *list = player.queue;
      return player.qlen;
    default:
      *list = NULL;
      return 0;
  }
}

static int page_ctx(void) {
  return page == PG_ALBUM ? CTX_ALBUM : page == PG_ARTIST ? CTX_ARTIST : page == PG_FOLDER ? CTX_FOLDER : CTX_ALL;
}

static void folder_name(int f, char* out, size_t size) {
  const char* p = S(lib.folders[f].path);
  const char* slash = strrchr(p, '/');
  snprintf(out, size, "%s", !p[0] ? "TF 卡" : slash ? slash + 1 : p);
}

static const char* song_sub_place(int s) {
  /* Untagged files: where they are, like the mock-up's "未知歌手 · /Music/录音". */
  if (lib.songs[s].flags & SONG_NAMED_BY_FILE) {
    static char dir[256];
    song_dir(s, dir, sizeof(dir));
    return dir[0] ? dir : "/";
  }
  return album_display(lib.song_album[s]);
}

static void format_total(char* out, size_t size, int count, const char* unit, uint64_t ms) {
  const unsigned minutes = (unsigned)udiv64(ms, 60000);
  if (minutes >= 60)
    snprintf(out, size, "%d %s · %u 小时 %u 分", count, unit, minutes / 60, minutes % 60);
  else
    snprintf(out, size, "%d %s · %u 分钟", count, unit, minutes);
}

/* ---- shared pieces --------------------------------------------------------------------- */

static void song_row(int y, int s, int action, int arg, bool thumb, int number) {
  const int w = screen_w(), rh = px(64);
  const bool now = s == player.cur;
  int x = SIDE;
  if (thumb) {
    const int a = lib.song_album[s];
    const int ts = cover_px(CS_ROW);
    const int ty = y + (rh - ts) / 2;
    if (album_cover(a, CS_ROW, x, ty, song_title(s))) queue_cover(a, CS_ROW);
    bobo_draw_rect(x, ty, ts, ts, 1, true);
    x += ts + px(12);
  } else if (number > 0) {
    char n[12];
    snprintf(n, sizeof(n), "%d", number);
    text(BOBO_FONT_SMALL, x, y + (rh - lhSmall) / 2, n, true);
    x += px(34);
  }
  const int right = w - SIDE;
  int textRight;
  if (now) {
    eq_marker(right - px(22), y + (rh - px(22)) / 2);
    textRight = right - px(40);
  } else {
    char d[16];
    format_time(lib.songs[s].dur_ms, d, sizeof(d));
    const int dw = text_w(BOBO_FONT_SMALL, d);
    text(BOBO_FONT_SMALL, right - dw, y + (rh - lhSmall) / 2, d, true);
    textRight = right - dw - px(12);
  }
  text_fitted(BOBO_FONT_BODY, x, y + px(9), textRight - x, song_title(s), now);
  char sub[320];
  snprintf(sub, sizeof(sub), "%s · %s", song_artist_name(s), song_sub_place(s));
  text_fitted(BOBO_FONT_SMALL, x, y + px(37), textRight - x, sub, false);
  hline(SIDE, y + rh - 1, w - 2 * SIDE);
  hit_add(0, y, w, rh - 1, action, arg);
}

static void back_link(const char* label) {
  const int y = px(46);
  chevron_left(SIDE, y + lhSmall / 2);
  text(BOBO_FONT_SMALL, SIDE + px(14), y, label, true);
  hit_add(0, px(38), SIDE + px(14) + text_w(BOBO_FONT_SMALL, label) + px(40), px(44), A_BACK, 0);
}

static void empty_library(int top) {
  const int w = screen_w();
  text_center(BOBO_FONT_BODY, w / 2, top, "没有找到音乐", true);
  text_center(BOBO_FONT_SMALL, w / 2, top + px(40), "把 MP3、FLAC、WAV 文件放进", true);
  text_center(BOBO_FONT_SMALL, w / 2, top + px(40) + lhSmall + px(4), "TF 卡的 Music 文件夹，再重新扫描", true);
  const int pw = pill_width("重新扫描");
  pill(w / 2 - pw / 2, top + px(110), "重新扫描", true, A_RESCAN, 0);
}

static void volume_sheet(void) {
  const int w = screen_w(), h = screen_h();
  const int sh = px(132), sy = h - TAB_H - sh - px(12);
  hit_add(0, 0, w, h, A_VOL_CLOSE, 0); /* a tap outside closes it */
  bobo_fill_round_rect(SIDE, sy, w - 2 * SIDE, sh, px(16), false);
  bobo_draw_round_rect(SIDE, sy, w - 2 * SIDE, sh, 2, px(16), true);
  hit_add(SIDE, sy, w - 2 * SIDE, sh, A_NONE, 0);
  char label[24];
  snprintf(label, sizeof(label), "音量 %d%%", player.volume);
  text(BOBO_FONT_BODY, SIDE + px(20), sy + px(16), label, true);
  text_right(BOBO_FONT_SMALL, w - SIDE - px(20), sy + px(20), "只在音乐里生效");
  const int cy = sy + px(88), r = px(24);
  const int lx = SIDE + px(20) + r, rx = w - SIDE - px(20) - r;
  circle_ring(lx, cy, r, 2, true);
  bobo_fill_rect(lx - px(9), cy - 1, px(18), 3, true);
  circle_ring(rx, cy, r, 2, true);
  bobo_fill_rect(rx - px(9), cy - 1, px(18), 3, true);
  bobo_fill_rect(rx - 1, cy - px(9), 3, px(18), true);
  hit_add(lx - r - px(8), cy - r - px(8), 2 * r + px(16), 2 * r + px(16), A_VOL_DOWN, 0);
  hit_add(rx - r - px(8), cy - r - px(8), 2 * r + px(16), 2 * r + px(16), A_VOL_UP, 0);
  const int bx = lx + r + px(16), bw = rx - r - px(16) - bx;
  bobo_draw_round_rect(bx, cy - px(6), bw, px(12), 2, px(6), true);
  const int fill = bw * player.volume / 100;
  if (fill > px(12)) bobo_fill_round_rect(bx, cy - px(6), fill, px(12), px(6), true);
}

/* ---- 播放 ------------------------------------------------------------------------------- */

static void draw_progress_area(void) {
  const int w = screen_w();
  bobo_fill_rect(SIDE, px(446), w - 2 * SIDE, px(38), false);
  progress_bar(SIDE, px(452), w - 2 * SIDE, player_position_ms(), player_duration_ms());
}

static void draw_playing(void) {
  const int w = screen_w();
  const int s = player.cur;
  if (s < 0 || !lib.nsongs) {
    list_head(px(40), "播放", "");
    if (!lib.nsongs) {
      empty_library(px(260));
    } else {
      text_center(BOBO_FONT_BODY, w / 2, px(280), "还没有在播放的歌曲", true);
      const int pw = pill_width("全部随机播放");
      pill(w / 2 - pw / 2, px(330), "全部随机播放", true, A_SHUFFLE_ALL, 0);
    }
    return;
  }
  char buf[320];
  snprintf(buf, sizeof(buf), "%s · %d / %d", player.playing ? "正 在 播 放" : "已 暂 停", player.qpos + 1, player.qlen);
  text(BOBO_FONT_SMALL, SIDE, px(46), buf, true);
  char route[48];
  if (bobo_audio_route(route, sizeof(route)) == BOBO_AUDIO_ROUTE_HEADSET) {
    char name[48];
    text_fit(BOBO_FONT_SMALL, route[0] ? route : "耳机", px(150), name, sizeof(name));
    const int ph = pill_height(), pw = text_w(BOBO_FONT_SMALL, name) + px(16) + px(6) + px(20);
    const int px0 = w - SIDE - pw;
    bobo_draw_round_rect(px0, px(42), pw, ph, 2, ph / 2, true);
    icon_headphones(px0 + px(10), px(42) + (ph - px(16)) / 2);
    text(BOBO_FONT_SMALL, px0 + px(10) + px(16) + px(6), px(42) + px(4), name, true);
  }

  vinyl(px(144), px(88), px(250));
  const int sx = SIDE, sy = px(78), ss = px(270);
  bobo_fill_rect(sx, sy, ss, ss, false);
  if (album_cover(lib.song_album[s], CS_SLEEVE, sx + 1, sy + 1, song_title(s)))
    queue_cover(lib.song_album[s], CS_SLEEVE);
  bobo_draw_rect(sx, sy, ss, ss, 2, true);

  text_fitted(BOBO_FONT_TITLE, SIDE, px(368), w - 2 * SIDE, song_title(s), false);
  snprintf(buf, sizeof(buf), "%s · %s", song_artist_name(s), album_display(lib.song_album[s]));
  text_fitted(BOBO_FONT_BODY, SIDE, px(410), w - 2 * SIDE, buf, false);
  draw_progress_area();
  hit_add(SIDE - px(12), px(436), w - 2 * SIDE + px(24), px(48), A_SEEK, 0);

  const int cy = px(544), cx = w / 2;
  play_button(cx, cy, px(84), player.playing);
  hit_add(cx - px(50), cy - px(50), px(100), px(100), A_PLAY, 0);
  const int is = px(40);
  const int prevX = cx - px(42) - px(46) - is, nextX = cx + px(42) + px(46);
  icon_prev(prevX, cy - is / 2, is);
  icon_next(nextX, cy - is / 2, is);
  hit_add(prevX - px(14), cy - px(34), is + px(28), px(68), A_PREV, 0);
  hit_add(nextX - px(14), cy - px(34), is + px(28), px(68), A_NEXT, 0);

  static const char* const kRepeat[3] = {"顺序播放", "列表循环", "单曲循环"};
  char vol[24];
  snprintf(vol, sizeof(vol), "音量 %d%%", player.volume);
  const char* labels[4] = {"随机", kRepeat[player.repeat], vol, "播放列表"};
  const int actions[4] = {A_SHUFFLE, A_REPEAT, A_VOLUME, A_QUEUE};
  int total = 0;
  for (int i = 0; i < 4; ++i) total += pill_width(labels[i]);
  const int gap = (w - 2 * SIDE - total) / 3;
  int x = SIDE;
  for (int i = 0; i < 4; ++i) {
    pill(x, px(608), labels[i], i == 0 && player.shuffle, actions[i], 0);
    x += pill_width(labels[i]) + gap;
  }

  hline(SIDE, px(664), w - 2 * SIDE);
  const int next = player_next_song();
  text(BOBO_FONT_SMALL, SIDE, px(674), "下一首", true);
  const int nx = SIDE + text_w(BOBO_FONT_SMALL, "下一首") + px(10);
  if (next >= 0)
    snprintf(buf, sizeof(buf), "%s — %s", song_title(next), song_artist_name(next));
  else
    snprintf(buf, sizeof(buf), "%s", "列表播完后停止");
  text_fitted(BOBO_FONT_SMALL, nx, px(674), w - SIDE - nx, buf, false);
}

/* ---- 歌曲 / detail lists / 播放列表 ------------------------------------------------------- */

static void draw_song_list(void) {
  const int w = screen_w();
  const uint16_t* list;
  const int n = page_songs(&list);
  int top, rows;
  if (page == PG_SONGS) {
    char aside[64];
    format_total(aside, sizeof(aside), lib.nsongs, "首", lib.total_ms);
    list_head(px(40), "歌曲", aside);
    if (!lib.nsongs) {
      empty_library(px(260));
      return;
    }
    const int ty = px(112);
    pill(SIDE, ty, "全部播放", true, A_PLAY_ALL, 0);
    pill(SIDE + pill_width("全部播放") + px(12), ty, "随机播放", false, A_SHUFFLE_ALL, 0);
    const char* sort = songSort ? "按歌手" : "按歌名";
    const int sw = text_w(BOBO_FONT_SMALL, sort);
    text(BOBO_FONT_SMALL, w - SIDE - sw - px(14), ty + px(4), sort, true);
    chevron_down(w - SIDE - px(8), ty + px(4) + lhSmall / 2);
    hit_add(w - SIDE - sw - px(30), ty - px(8), sw + px(30) + SIDE, pill_height() + px(16), A_SORT, 0);
    top = px(150);
    rows = SONG_ROWS;
  } else if (page == PG_QUEUE) {
    back_link("正在播放");
    char aside[64];
    snprintf(aside, sizeof(aside), "%d 首%s", player.qlen, player.shuffle ? " · 随机" : "");
    text(BOBO_FONT_TITLE, SIDE, px(76), "播放列表", true);
    text_right(BOBO_FONT_SMALL, w - SIDE, px(84), aside);
    hline(SIDE, px(112), w - 2 * SIDE);
    top = px(118);
    rows = SONG_ROWS;
  } else {
    /* Album, artist or folder page. */
    const int hy = px(80);
    char title[160], line2[200], line3[96];
    back_link(page == PG_ALBUM ? "专辑" : page == PG_ARTIST ? "歌手" : "文件夹");
    const int hs = cover_px(CS_DETAIL);
    if (page == PG_ALBUM) {
      const album_t* al = &lib.albums[detail];
      if (album_cover(detail, CS_DETAIL, SIDE, hy, album_display(detail))) queue_cover(detail, CS_DETAIL);
      bobo_draw_rect(SIDE, hy, hs, hs, 2, true);
      snprintf(title, sizeof(title), "%s", album_display(detail));
      snprintf(line2, sizeof(line2), "%s", S(al->artist)[0] ? S(al->artist) : "未知歌手");
      const unsigned minutes = (unsigned)(al->dur_ms / 60000);
      if (al->year)
        snprintf(line3, sizeof(line3), "%d 首 · %u 分钟 · %u", al->count, minutes, (unsigned)al->year);
      else
        snprintf(line3, sizeof(line3), "%d 首 · %u 分钟", al->count, minutes);
    } else if (page == PG_ARTIST) {
      const artist_t* ar = &lib.artists[detail];
      const char* name = S(ar->name)[0] ? S(ar->name) : "未知歌手";
      avatar(SIDE + hs / 2, hy + hs / 2, hs - px(8), name, true);
      snprintf(title, sizeof(title), "%s", name);
      snprintf(line2, sizeof(line2), "%d 首 · %d 张专辑", ar->count, ar->albums);
      line3[0] = '\0';
    } else {
      const folder_t* f = &lib.folders[detail];
      circle_ring(SIDE + hs / 2, hy + hs / 2, hs / 2 - px(4), 2, true);
      icon_folder(SIDE + hs / 2, hy + hs / 2, true);
      folder_name(detail, title, sizeof(title));
      snprintf(line2, sizeof(line2), "%s", S(f->path)[0] ? S(f->path) : "/");
      snprintf(line3, sizeof(line3), "%d 首", f->count);
    }
    const int tx = SIDE + hs + px(16), tw = w - SIDE - tx;
    text_fitted(BOBO_FONT_TITLE, tx, hy, tw, title, false);
    text_fitted(BOBO_FONT_SMALL, tx, hy + lhTitle + px(4), tw, line2, false);
    if (line3[0]) text_fitted(BOBO_FONT_SMALL, tx, hy + lhTitle + lhSmall + px(8), tw, line3, false);
    const int py = hy + hs - pill_height();
    pill(tx, py, "播放全部", true, A_PLAY_ALL, 0);
    pill(tx + pill_width("播放全部") + px(10), py, "随机", false, A_SHUFFLE_ALL, 0);
    hline(SIDE, hy + hs + px(14), w - 2 * SIDE);
    top = hy + hs + px(16);
    rows = DETAIL_ROWS;
  }
  const int pages = pages_of(n, rows);
  if (pageNo[page] >= pages) pageNo[page] = pages - 1;
  if (pageNo[page] < 0) pageNo[page] = 0;
  for (int i = 0; i < rows; ++i) {
    const int idx = pageNo[page] * rows + i;
    if (idx >= n) break;
    const int s = list[idx];
    const bool thumb = page != PG_ALBUM;
    song_row(top + i * px(64), s, page == PG_QUEUE ? A_QUEUE_SONG : A_SONG, idx, thumb,
             page == PG_ALBUM ? (lib.songs[s].track ? lib.songs[s].track : idx + 1) : 0);
  }
  pager(px(686), pageNo[page], pages, A_PAGE_PREV, A_PAGE_NEXT);
}

/* ---- 专辑 -------------------------------------------------------------------------------- */

static void draw_albums(void) {
  const int w = screen_w();
  char aside[32];
  snprintf(aside, sizeof(aside), "%d 张", lib.nalbums);
  list_head(px(40), "专辑", aside);
  if (!lib.nsongs) {
    empty_library(px(260));
    return;
  }
  const int ty = px(112);
  const char* sort = albumSort ? "按歌手" : "按专辑名";
  text(BOBO_FONT_SMALL, SIDE, ty + px(4), sort, true);
  const int sw = text_w(BOBO_FONT_SMALL, sort);
  chevron_down(SIDE + sw + px(6), ty + px(4) + lhSmall / 2);
  hit_add(0, ty - px(8), SIDE + sw + px(40), pill_height() + px(16), A_SORT, 0);
  const int rw = pill_width("重新扫描");
  pill(w - SIDE - rw, ty, "重新扫描", false, A_RESCAN, 0);

  const uint16_t* order = albumSort ? lib.albums_by_artist : lib.albums_by_name;
  const int pages = pages_of(lib.nalbums, GRID);
  if (pageNo[page] >= pages) pageNo[page] = pages - 1;
  const int cs = cover_px(CS_GRID);
  for (int i = 0; i < GRID; ++i) {
    const int idx = pageNo[page] * GRID + i;
    if (idx >= lib.nalbums) break;
    const int a = order[idx];
    const album_t* al = &lib.albums[a];
    const int x = SIDE + (i % 2) * (cs + px(24)), y = px(150) + (i / 2) * px(270);
    if (album_cover(a, CS_GRID, x, y, album_display(a))) queue_cover(a, CS_GRID);
    bobo_draw_rect(x, y, cs, cs, 2, true);
    text_fitted(BOBO_FONT_BODY, x, y + cs + px(6), cs, album_display(a), false);
    char sub[200];
    const char* artist = S(al->artist)[0] ? S(al->artist) : "未知歌手";
    if (al->year)
      snprintf(sub, sizeof(sub), "%s · %d 首 · %u", artist, al->count, (unsigned)al->year);
    else
      snprintf(sub, sizeof(sub), "%s · %d 首", artist, al->count);
    text_fitted(BOBO_FONT_SMALL, x, y + cs + px(6) + lhBody + px(2), cs, sub, false);
    hit_add(x, y, cs, cs + px(56), A_ALBUM, a);
  }
  pager(px(686), pageNo[page], pages, A_PAGE_PREV, A_PAGE_NEXT);
}

/* ---- 歌手 / 文件夹 ------------------------------------------------------------------------- */

static void draw_artists(void) {
  const int w = screen_w();
  char aside[32];
  if (folderMode)
    snprintf(aside, sizeof(aside), "%d 个文件夹", lib.nfolders);
  else
    snprintf(aside, sizeof(aside), "%d 位", lib.nartists);
  list_head(px(40), "歌手", aside);
  if (!lib.nsongs) {
    empty_library(px(260));
    return;
  }
  const int ty = px(112);
  pill(SIDE, ty, "歌手", !folderMode, A_MODE, 0);
  pill(SIDE + pill_width("歌手") + px(12), ty, "文件夹", folderMode, A_MODE, 1);
  const int n = folderMode ? lib.nfolders : lib.nartists;
  const int pages = pages_of(n, ARTIST_ROWS);
  if (pageNo[page] >= pages) pageNo[page] = pages - 1;
  const int rh = px(72), d = px(50);
  const int curArtist = player.cur >= 0 ? lib.song_artist[player.cur] : -1;
  const int curFolder = player.cur >= 0 ? lib.song_folder[player.cur] : -1;
  for (int i = 0; i < ARTIST_ROWS; ++i) {
    const int idx = pageNo[page] * ARTIST_ROWS + i;
    if (idx >= n) break;
    const int y = px(150) + i * rh;
    const int cx = SIDE + d / 2, cy = y + rh / 2;
    char name[160], sub[300];
    if (folderMode) {
      const folder_t* f = &lib.folders[idx];
      if (idx == curFolder) {
        circle_fill(cx, cy, d / 2, true);
        icon_folder(cx, cy, false);
      } else {
        circle_ring(cx, cy, d / 2, 2, true);
        icon_folder(cx, cy, true);
      }
      folder_name(idx, name, sizeof(name));
      char parent[256];
      snprintf(parent, sizeof(parent), "%s", S(f->path));
      char* slash = strrchr(parent, '/');
      if (slash) *slash = '\0';
      snprintf(sub, sizeof(sub), "%d 首 · %s", f->count, parent[0] ? parent : "/");
      hit_add(0, y, w, rh - 1, A_FOLDER, idx);
    } else {
      const artist_t* ar = &lib.artists[idx];
      snprintf(name, sizeof(name), "%s", S(ar->name)[0] ? S(ar->name) : "未知歌手");
      avatar(cx, cy, d, S(ar->name)[0] ? name : "?", idx == curArtist);
      if (ar->albums)
        snprintf(sub, sizeof(sub), "%d 首 · %d 张专辑", ar->count, ar->albums);
      else
        snprintf(sub, sizeof(sub), "%d 首", ar->count);
      hit_add(0, y, w, rh - 1, A_ARTIST, idx);
    }
    const int tx = SIDE + d + px(14), tw = w - SIDE - px(24) - tx;
    text_fitted(BOBO_FONT_BODY, tx, y + px(12), tw, name, false);
    text_fitted(BOBO_FONT_SMALL, tx, y + px(40), tw, sub, false);
    chevron_right(w - SIDE - px(8), cy);
    hline(SIDE, y + rh - 1, w - 2 * SIDE);
  }
  pager(px(686), pageNo[page], pages, A_PAGE_PREV, A_PAGE_NEXT);
}

/* ---- frames ------------------------------------------------------------------------------- */

static void draw(void) {
  hits_reset();
  ncoverJobs = 0;
  bobo_clear();
  bobo_draw_status_bar();
  switch (page) {
    case PG_PLAYING:
      draw_playing();
      break;
    case PG_ALBUMS:
      draw_albums();
      break;
    case PG_ARTISTS:
      draw_artists();
      break;
    default:
      draw_song_list();
      break;
  }
  tab_bar(tab_of(page), A_TAB);
  if (volumeOpen && page == PG_PLAYING) volume_sheet();
  if (toastText[0] && bobo_millis() < toastUntil) toast(toastText);
  if (wantHalf || fastCount >= 20) {
    bobo_refresh(BOBO_REFRESH_HALF);
    fastCount = 0;
  } else {
    bobo_refresh(BOBO_REFRESH_FAST);
    ++fastCount;
  }
  wantHalf = false;
}

/* Only the progress line: a small differential refresh of a few pixels. */
static void draw_progress_tick(void) {
  draw_progress_area();
  bobo_refresh(BOBO_REFRESH_FAST);
}

/* ---- scanning -------------------------------------------------------------------------------- */

static uint32_t scanDrawnAt;
static bool scanFirst;

static void draw_scan(int found, int files, const char* dir) {
  const int w = screen_w();
  bobo_clear();
  bobo_draw_status_bar();
  list_head(px(40), "正在扫描", "");
  char line[96];
  snprintf(line, sizeof(line), "已找到 %d 首（%d 个文件）", found, files);
  text(BOBO_FONT_BODY, SIDE, px(130), line, true);
  text_fitted(BOBO_FONT_SMALL, SIDE, px(168), w - 2 * SIDE, dir && dir[0] ? dir : "/", false);
  /* A bar that moves on with every update. */
  const int bw = w - 2 * SIDE, seg = bw / 5;
  bobo_draw_round_rect(SIDE, px(206), bw, px(10), 2, px(5), true);
  const int at = (int)((bobo_millis() / 700) % 5);
  bobo_fill_round_rect(SIDE + at * seg, px(206), seg, px(10), px(5), true);
  text(BOBO_FONT_SMALL, SIDE, px(240), "先扫 /Music，再扫 TF 卡上的其他文件夹（隐藏文件夹除外）", true);
  text(BOBO_FONT_SMALL, SIDE, px(240) + lhSmall + px(4), "支持 MP3、FLAC、WAV。扫描时音乐不会停。", true);
  bobo_refresh(scanFirst ? BOBO_REFRESH_HALF : BOBO_REFRESH_FAST);
  scanFirst = false;
}

static bool scan_progress(int found, int files, const char* dir) {
  player_pump(30);
  bobo_event_t ev;
  while (bobo_wait_event(&ev, 0)) {
    if (ev.type == BOBO_EV_EXIT) {
      exitRequested = true;
      return false;
    }
    if (ev.type == BOBO_EV_AUDIO) player_audio_event(ev.button);
  }
  if (bobo_millis() - scanDrawnAt > 1500) {
    draw_scan(found, files, dir);
    scanDrawnAt = bobo_millis();
    player_pump(30);
  }
  return true;
}

static void run_scan(void) {
  const uint32_t t0 = bobo_millis();
  scanFirst = true;
  draw_scan(0, 0, "/Music");
  scanDrawnAt = bobo_millis();
  player_scan_begin();
  library_scan(scan_progress);
  player_scan_end();
  gen_cover_reset();
  bobo_log("scan took %u ms", (unsigned)(bobo_millis() - t0));
  memset(pageNo, 0, sizeof(pageNo));
  if (page >= PG_ALBUM && page != PG_QUEUE) page = tab_of(page) == 2 ? PG_ALBUMS : tab_of(page) == 3 ? PG_ARTISTS : PG_SONGS;
  wantHalf = true;
  dirty = true;
}

/* ---- input ------------------------------------------------------------------------------------- */

static void open_page(int pg) {
  if (pg != page) {
    page = pg;
    volumeOpen = false;
  }
  dirty = true;
}

static void flip(int delta) {
  int n = 0, per = 1;
  const uint16_t* list;
  switch (page) {
    case PG_ALBUMS:
      n = lib.nalbums;
      per = GRID;
      break;
    case PG_ARTISTS:
      n = folderMode ? lib.nfolders : lib.nartists;
      per = ARTIST_ROWS;
      break;
    case PG_PLAYING:
      return;
    default:
      n = page_songs(&list);
      per = page == PG_SONGS || page == PG_QUEUE ? SONG_ROWS : DETAIL_ROWS;
      break;
  }
  const int pages = pages_of(n, per);
  const int next = pageNo[page] + delta;
  if (next < 0 || next >= pages) return;
  pageNo[page] = next;
  dirty = true;
}

static void play_from_page(int index, bool shuffle) {
  const uint16_t* list;
  const int n = page_songs(&list);
  if (n <= 0) return;
  player_play_list(page_ctx(), page == PG_SONGS ? 0 : detail, list, n, index, shuffle);
  show_error();
  open_page(PG_PLAYING);
  wantHalf = true;
}

static void set_volume(int v) {
  player_set_volume(v);
  dirty = true;
}

static void act(const hit_t* h, int x) {
  const int w = screen_w();
  switch (h->action) {
    case A_TAB: {
      static const int kTabPage[4] = {PG_PLAYING, PG_SONGS, PG_ALBUMS, PG_ARTISTS};
      open_page(kTabPage[h->arg]);
      break;
    }
    case A_PLAY:
      if (player.cur < 0) break;
      player_toggle();
      show_error();
      dirty = true;
      break;
    case A_PREV:
      player_prev();
      show_error();
      wantHalf = true;
      dirty = true;
      break;
    case A_NEXT:
      player_next();
      show_error();
      wantHalf = true;
      dirty = true;
      break;
    case A_SEEK: {
      const uint32_t dur = player_duration_ms();
      int rel = x - SIDE;
      if (rel < 0) rel = 0;
      if (rel > w - 2 * SIDE) rel = w - 2 * SIDE;
      if (dur) player_seek(muldiv(dur, (uint32_t)rel, (uint32_t)(w - 2 * SIDE)));
      show_error();
      dirty = true;
      break;
    }
    case A_SHUFFLE:
      player_set_shuffle(!player.shuffle);
      show_toast(player.shuffle ? "随机播放" : "按顺序播放");
      break;
    case A_REPEAT:
      player_cycle_repeat();
      dirty = true;
      break;
    case A_VOLUME:
      volumeOpen = !volumeOpen;
      dirty = true;
      break;
    case A_VOL_DOWN:
      set_volume(player.volume - 10);
      break;
    case A_VOL_UP:
      set_volume(player.volume + 10);
      break;
    case A_VOL_CLOSE:
      volumeOpen = false;
      player_save();
      dirty = true;
      break;
    case A_QUEUE:
      if (player.qlen <= 0) break;
      pageNo[PG_QUEUE] = player.qpos / SONG_ROWS;
      open_page(PG_QUEUE);
      break;
    case A_SONG:
      play_from_page(h->arg, player.shuffle);
      break;
    case A_QUEUE_SONG:
      if (h->arg >= 0 && h->arg < player.qlen) {
        player_play_queue_index(h->arg);
        show_error();
        open_page(PG_PLAYING);
        wantHalf = true;
      }
      break;
    case A_PAGE_PREV:
      flip(-1);
      break;
    case A_PAGE_NEXT:
      flip(1);
      break;
    case A_PLAY_ALL:
      play_from_page(0, false);
      break;
    case A_SHUFFLE_ALL:
      if (page == PG_PLAYING) page = PG_SONGS;
      play_from_page(-1, true);
      break;
    case A_SORT:
      if (page == PG_SONGS) songSort = !songSort;
      if (page == PG_ALBUMS) albumSort = !albumSort;
      pageNo[page] = 0;
      dirty = true;
      break;
    case A_RESCAN:
      run_scan();
      break;
    case A_ALBUM:
      detail = h->arg;
      detailFrom = page;
      pageNo[PG_ALBUM] = 0;
      open_page(PG_ALBUM);
      break;
    case A_ARTIST:
      detail = h->arg;
      detailFrom = page;
      pageNo[PG_ARTIST] = 0;
      open_page(PG_ARTIST);
      break;
    case A_FOLDER:
      detail = h->arg;
      detailFrom = page;
      pageNo[PG_FOLDER] = 0;
      open_page(PG_FOLDER);
      break;
    case A_MODE:
      folderMode = h->arg != 0;
      pageNo[PG_ARTISTS] = 0;
      dirty = true;
      break;
    case A_BACK:
      open_page(page == PG_QUEUE ? PG_PLAYING : detailFrom);
      break;
    default:
      break;
  }
}

/* Back: closes the volume sheet, leaves a sub-page, else the app. */
static bool on_back(void) {
  if (volumeOpen) {
    volumeOpen = false;
    player_save();
    dirty = true;
    return false;
  }
  if (page == PG_QUEUE) {
    open_page(PG_PLAYING);
    return false;
  }
  if (page == PG_ALBUM || page == PG_ARTIST || page == PG_FOLDER) {
    open_page(detailFrom);
    return false;
  }
  return true;
}

static void on_button(int button, bool* quit) {
  switch (button) {
    case BOBO_BTN_BACK:
      *quit = on_back();
      break;
    case BOBO_BTN_LEFT:
      if (page == PG_PLAYING) {
        player_prev();
        wantHalf = true;
        dirty = true;
      } else {
        flip(-1);
      }
      break;
    case BOBO_BTN_RIGHT:
      if (page == PG_PLAYING) {
        player_next();
        wantHalf = true;
        dirty = true;
      } else {
        flip(1);
      }
      break;
    case BOBO_BTN_UP:
    case BOBO_BTN_DOWN:
      if (page == PG_PLAYING) {
        set_volume(player.volume + (button == BOBO_BTN_UP ? 10 : -10));
        char t[24];
        snprintf(t, sizeof(t), "音量 %d%%", player.volume);
        show_toast(t);
      } else {
        flip(button == BOBO_BTN_DOWN ? 1 : -1);
      }
      break;
    case BOBO_BTN_CONFIRM:
      if (page == PG_PLAYING && player.cur >= 0) {
        player_toggle();
        dirty = true;
      }
      break;
    default:
      break;
  }
}

/* Returning the intent happens before scanning or opening foreground PCM. */
static int choose_player(char* const argv[]) {
  int selected = 0, top = 0;
  const int h = px(88), w = screen_w();
  bool redraw = true, half = true;
  for (;;) {
    if (redraw) {
      bobo_clear();
      top = bobo_draw_header(argv[MUSIC_ARG_TITLE]) + px(24);
      for (int i = 0; i < 2; ++i) {
        int y = top + i * h;
        if (i == selected) bobo_fill_rect(SIDE, y, w - 2 * SIDE, h, true);
        text(BOBO_FONT_BODY, SIDE + px(12), y + px(8), argv[i ? MUSIC_ARG_CLASSIC : MUSIC_ARG_SYSTEM], i != selected);
        text(BOBO_FONT_SMALL, SIDE + px(12), y + px(47), argv[i ? MUSIC_ARG_CLASSIC_HINT : MUSIC_ARG_SYSTEM_HINT],
             i != selected);
      }
      bobo_refresh(half ? BOBO_REFRESH_HALF : BOBO_REFRESH_FAST);
      half = redraw = false;
    }
    bobo_event_t ev;
    if (!bobo_wait_event(&ev, 1000)) continue;
    if (ev.type == BOBO_EV_EXIT || (ev.type == BOBO_EV_BUTTON && ev.button == BOBO_BTN_BACK)) return 0;
    if (ev.type == BOBO_EV_REDRAW) half = redraw = true;
    if (ev.type == BOBO_EV_TAP && ev.x >= SIDE && ev.x < w - SIDE && ev.y >= top && ev.y < top + 2 * h)
      return ev.y < top + h ? MUSIC_OPEN_PICKER : -1;
    if (ev.type != BOBO_EV_BUTTON) continue;
    if (ev.button == BOBO_BTN_CONFIRM) return selected ? -1 : MUSIC_OPEN_PICKER;
    if (ev.button == BOBO_BTN_UP || ev.button == BOBO_BTN_DOWN || ev.button == BOBO_BTN_LEFT || ev.button == BOBO_BTN_RIGHT) {
      selected ^= 1;
      redraw = true;
    }
  }
}

int app_main(int argc, char* argv[]) {
  if (argc == MUSIC_PICKER_ARGC && argv && argv[MUSIC_ARG_MARKER] && !strcmp(argv[MUSIC_ARG_MARKER], MUSIC_PICKER_V2)) {
    for (int i = MUSIC_ARG_TITLE; i < MUSIC_PICKER_ARGC; ++i) {
      if (!argv[i] || !*argv[i]) return 0;
    }
    int choice = choose_player(argv);
    if (choice >= 0) return choice;
  }
  lhSmall = bobo_line_height(BOBO_FONT_SMALL);
  lhBody = bobo_line_height(BOBO_FONT_BODY);
  lhTitle = bobo_line_height(BOBO_FONT_TITLE);
  player_init();
  const uint32_t t0 = bobo_millis();
  const bool loaded = library_load();
  bobo_log("library %s: %d songs in %u ms", loaded ? "cached" : "missing", lib.nsongs, (unsigned)(bobo_millis() - t0));
  if (!loaded) run_scan();
  if (exitRequested) {
    player_shutdown();
    return 0;
  }
  player_restore();
  page = player.cur >= 0 ? PG_PLAYING : PG_SONGS;
  wantHalf = true;
  dirty = true;
  uint32_t progressAt = bobo_millis(), savedAt = bobo_millis();
  bool quit = false;
  while (!quit) {
    if (player_pump(30)) {
      dirty = true;
      if (page == PG_PLAYING) wantHalf = true;
    }
    if (toastText[0] && bobo_millis() >= toastUntil) {
      toastText[0] = '\0';
      dirty = true;
    }
    if (dirty) {
      dirty = false;
      /* A frame blocks the app task for the panel refresh (a HALF plus the
       * gray cover pass is ~1.5 s): queue enough audio first. Right after a
       * song starts the buffer is nearly empty. */
      const uint32_t t0 = bobo_millis();
      while (player_needs_data() && player_buffered_ms() < 2500 && bobo_millis() - t0 < 800) player_pump(50);
      draw();
      progressAt = bobo_millis();
      continue;
    }
    /* Covers that are not cached yet: one at a time, the audio topped up first. */
    if (ncoverJobs > 0 && !player_needs_data()) {
      --ncoverJobs;
      cover_make(coverJobs[ncoverJobs], coverClass[ncoverJobs]);
      if (!ncoverJobs) dirty = true;
      continue;
    }
    const uint32_t timeout = player_needs_data() ? 5 : player.playing ? 250 : 1000;
    bobo_event_t ev;
    if (!bobo_wait_event(&ev, timeout)) {
      const uint32_t now = bobo_millis();
      if (page == PG_PLAYING && player.playing && !volumeOpen && now - progressAt >= PROGRESS_EVERY_MS) {
        draw_progress_tick();
        progressAt = now;
      }
      if (player.playing && now - savedAt >= SAVE_EVERY_MS) {
        player_save();
        savedAt = now;
      }
      continue;
    }
    switch (ev.type) {
      case BOBO_EV_EXIT:
        quit = true;
        break;
      case BOBO_EV_REDRAW:
        wantHalf = true;
        dirty = true;
        break;
      case BOBO_EV_AUDIO:
        player_audio_event(ev.button);
        if (ev.button == BOBO_AUDIO_EV_INTERRUPTED) player_save();
        dirty = true;
        break;
      case BOBO_EV_BUTTON:
        on_button(ev.button, &quit);
        break;
      case BOBO_EV_TAP: {
        const hit_t* h = hit_find(ev.x, ev.y);
        if (h && h->action != A_NONE) act(h, ev.x);
        break;
      }
      case BOBO_EV_SWIPE:
        if (page == PG_PLAYING && ev.dx) {
          if (ev.dx < 0)
            player_next();
          else
            player_prev();
          wantHalf = true;
          dirty = true;
        } else if (ev.dy) {
          flip(ev.dy < 0 ? 1 : -1);
        } else if (ev.dx) {
          flip(ev.dx < 0 ? 1 : -1);
        }
        break;
      default:
        break;
    }
  }
  player_shutdown();
  library_free();
  return 0;
}
