// 书摊示例 (home-books-demo): the "online reader with its own engine" sample of
// app-sdk/docs/API8.md §6.1, without a network. Three built-in books
// (books.c), a list screen and a paginated reader.
//
// API 8 calls, and when:
//   bobo_reading_begin   opening a book (reading time counts in 阅读统计, "reading.stats")
//   bobo_reading_visible true while the text is on screen, false while the menu covers it
//   bobo_reading_page    every page turn (an activity event)
//   bobo_reading_finish  leaving the book (also done by the host when the app exits)
//   bobo_home_book_put   leaving a book: the home page's 最近阅读 gets an entry with
//                        ref "<key>:<page>" and the progress ("home.books")
//   bobo_home_book_remove / bobo_home_book_clear  from the menu / the list
// Tapping that home entry starts the app with argc = 4, argv[2] = "" and
// argv[3] = the ref: app_main opens the book at that page directly.
//
// Where an online reader goes to the network (this sample has none):
//   - the shelf, on the list screen, outside a drawing frame:
//       if (!bobo_wifi_connected()) -> "没有网络：连上 Wi-Fi 后点刷新" and a retry button;
//       int status = bobo_http("GET", "https://api.example.com/v1/shelf", headers, 1, NULL, 0,
//                              buf, cap, &len);
//     then parse the JSON into the book list (key = the service's book id, at most
//     64 bytes of A-Z a-z 0-9 . _ - : /).
//   - a chapter, when a book opens or the reader passes the last page of a chapter:
//     fetch its text into a malloc'ed buffer and paginate() it; the ref becomes
//     "<book id>:<chapter>:<page>" so the home entry reopens the same chapter.
//   - the cover, once per book: bobo_image_save_mem(jpeg, size, "user/c-<id>.bmp", w, h,
//     BOBO_IMAGE_FIT) and bobo_home_book_t.cover = "user/c-<id>.bmp".
//   - declare it in app.json "permissions" as a line of text, e.g.
//     "网络：连接 api.example.com 下载书架与章节".
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bobo_app.h"
#include "books.h"

#define READ_FONT BOBO_FONT_BODY
#define MAX_PAGES 64
#define ITEMS (BOOK_COUNT + 1)  // the books and the 清空 button
#define MENU_ROWS 3

static int pages[MAX_PAGES + 1];  // byte offset where each page of the open book starts
static int page_count;            // 0: not paginated yet
static int current = -1;          // the open book, -1 on the list
static int page;
static bool menu_open;
static bool stats_on;  // bobo_reading_begin succeeded
static int sel;        // list cursor for button boards
static int item_y[ITEMS], item_h[ITEMS];
static int menu_y[MENU_ROWS], menu_h;
static char notice[128];

static int px(int n) { return bobo_screen_width() > 600 ? n * 5 / 4 : n; }

static size_t utf8_len(const char *p) {
  const unsigned char c = (unsigned char)*p;
  const size_t n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
  for (size_t i = 1; i < n; ++i)
    if (!p[i]) return i;
  return n;
}

static void draw_centered(int font, int y, const char *text, bool black, bool bold) {
  bobo_draw_text(font, (bobo_screen_width() - bobo_text_width(font, text, bold)) / 2, y, text, black, bold);
}

// ---- Saved positions (the app's own state store) ------------------------------

static int saved_page(int book) {
  char name[48], value[16];
  snprintf(name, sizeof(name), "page.%s", kBooks[book].key);
  return bobo_state_get(name, value, sizeof(value)) > 0 ? atoi(value) : -1;
}

static void save_page(int book, int at) {
  char name[48], value[16];
  snprintf(name, sizeof(name), "page.%s", kBooks[book].key);
  snprintf(value, sizeof(value), "%d", at);
  bobo_state_set(name, value);
}

// ---- Text layout ----------------------------------------------------------------

static int line_step(void) { return bobo_line_height(READ_FONT) + px(10); }

static int text_left(void) { return px(28); }

static int text_width(void) { return bobo_screen_width() - 2 * text_left(); }

static int footer_top(void) { return bobo_screen_height() - bobo_line_height(BOBO_FONT_SMALL) - px(28); }

static int lines_per_page(int text_top) {
  const int n = (footer_top() - px(8) - text_top) / line_step();
  return n > 0 ? n : 1;
}

// Lays out `text` from byte `pos`: at most `max_lines` lines, wrapped one
// character at a time ('\n' ends a line). Draws them at (x, y) when `draw`.
// Returns the byte where the next line starts.
static int lay_out(const char *text, int pos, int max_lines, int x, int y, bool draw) {
  const int width = text_width();
  char line[192];
  size_t len = 0;
  int line_w = 0, lines = 0;
  while (lines < max_lines) {
    const char c = text[pos];
    if (c == '\0' && len == 0) break;
    size_t n = 0;
    int cw = 0;
    if (c != '\0' && c != '\n') {
      char ch[5];
      n = utf8_len(text + pos);
      memcpy(ch, text + pos, n);
      ch[n] = '\0';
      cw = bobo_text_advance(READ_FONT, ch, false);
    }
    const bool full = n > 0 && len > 0 && (line_w + cw > width || len + n >= sizeof(line));
    if (c == '\0' || c == '\n' || full) {
      if (draw && len) {
        line[len] = '\0';
        bobo_draw_text(READ_FONT, x, y + lines * line_step(), line, true, false);
      }
      ++lines;
      len = 0;
      line_w = 0;
      if (c == '\n') ++pos;
      if (c == '\0') break;
      continue;  // a character that did not fit starts the next line
    }
    memcpy(line + len, text + pos, n);
    len += n;
    line_w += cw;
    pos += (int)n;
  }
  return pos;
}

// Splits the open book into pages for this screen.
static void paginate(int text_top) {
  const char *text = kBooks[current].text;
  const int per_page = lines_per_page(text_top);
  int pos = 0;
  page_count = 0;
  while (text[pos] && page_count < MAX_PAGES) {
    pages[page_count++] = pos;
    pos = lay_out(text, pos, per_page, 0, 0, false);
    while (text[pos] == '\n') ++pos;  // no blank line at the top of a page
  }
  if (page_count == 0) pages[page_count++] = 0;
  pages[page_count] = pos;
}

static int progress(void) { return page_count > 1 ? page * 100 / (page_count - 1) : 100; }

// ---- Reader screen ------------------------------------------------------------------

static const char *const kMenu[MENU_ROWS] = {"继续阅读", "回到书单", "从首页移除这本书"};

static void draw_menu(void) {
  const int w = bobo_screen_width();
  menu_h = bobo_line_height(BOBO_FONT_BODY) + px(28);
  const int panel_h = MENU_ROWS * menu_h + px(16);
  const int y0 = footer_top() - panel_h - px(8);
  bobo_fill_round_rect(px(20), y0, w - px(40), panel_h, px(12), false);
  bobo_draw_round_rect(px(20), y0, w - px(40), panel_h, 2, px(12), true);
  for (int i = 0; i < MENU_ROWS; ++i) {
    menu_y[i] = y0 + px(8) + i * menu_h;
    bobo_draw_text(BOBO_FONT_BODY, px(44), menu_y[i] + px(14), kMenu[i], true, i == 0);
  }
}

static void draw_reader(int mode) {
  const book_t *b = &kBooks[current];
  const int w = bobo_screen_width();
  bobo_clear();
  const int text_top = bobo_draw_header(b->title) + px(12);
  if (page_count == 0) {
    paginate(text_top);
    if (page >= page_count) page = page_count - 1;
    if (page < 0) page = 0;
  }
  lay_out(b->text, pages[page], lines_per_page(text_top), text_left(), text_top, true);
  char footer[48];
  snprintf(footer, sizeof(footer), "第 %d / %d 页", page + 1, page_count);
  const int fy = footer_top() + px(8);
  bobo_draw_text(BOBO_FONT_SMALL, text_left(), fy, footer, true, false);
  const char *hint = "点中间打开菜单";
  bobo_draw_text(BOBO_FONT_SMALL, w - text_left() - bobo_text_width(BOBO_FONT_SMALL, hint, false), fy, hint, true,
                 false);
  if (menu_open) draw_menu();
  bobo_refresh(mode);
  // Reading time counts only while the text is readable: not under the menu.
  if (stats_on) bobo_reading_visible(!menu_open);
}

static void open_book(int index, int at_page) {
  current = index;
  page = at_page > 0 ? at_page : 0;
  page_count = 0;
  menu_open = false;
  notice[0] = '\0';
  const int rc = bobo_reading_begin(kBooks[index].key, kBooks[index].title);
  stats_on = rc == BOBO_OK;
  if (!stats_on) bobo_log("books: reading_begin %d (reading.stats off?)", rc);
  draw_reader(BOBO_REFRESH_HALF);
}

// Leaves the open book: remembers the page, puts the book on the home page
// (unless `home` is false) and ends the reading-time session.
static void close_book(bool home) {
  const book_t *b = &kBooks[current];
  save_page(current, page);
  if (home) {
    char ref[96];
    snprintf(ref, sizeof(ref), "%s:%d", b->key, page);
    const bobo_home_book_t entry = {
        .key = b->key,
        .title = b->title,
        .author = b->author,
        .ref = ref,
        .cover = NULL,  // or a 1-bit BMP of the app folder, e.g. "user/c-lamp.bmp"
        .progress = progress(),
    };
    const int rc = bobo_home_book_put(&entry);
    if (rc == BOBO_OK)
      snprintf(notice, sizeof(notice), "「%s」已放到首页「最近阅读」。", b->title);
    else if (rc == BOBO_ERR_DENIED)
      snprintf(notice, sizeof(notice), "首页书籍权限已关闭：在 应用信息 > 权限 里打开。");
    else
      snprintf(notice, sizeof(notice), "没能放到首页（错误 %d）。", rc);
  }
  if (stats_on) bobo_reading_finish();
  stats_on = false;
  menu_open = false;
  current = -1;
}

static void turn(int delta) {
  const int next = page + delta;
  if (menu_open || next < 0 || next >= page_count) return;
  page = next;
  draw_reader(BOBO_REFRESH_FAST);
  if (stats_on) bobo_reading_page();
}

static void draw_list(int mode);

static void menu_action(int row) {
  if (row == 0) {  // 继续阅读
    menu_open = false;
    draw_reader(BOBO_REFRESH_FAST);
  } else if (row == 1) {  // 回到书单
    close_book(true);
    draw_list(BOBO_REFRESH_HALF);
  } else {  // 从首页移除这本书: remove it and leave without putting it back
    const char *key = kBooks[current].key;
    const int rc = bobo_home_book_remove(key);
    close_book(false);
    if (rc == BOBO_OK)
      snprintf(notice, sizeof(notice), "已从首页移除。");
    else
      snprintf(notice, sizeof(notice), "没能从首页移除（错误 %d）。", rc);
    draw_list(BOBO_REFRESH_HALF);
  }
}

static void reader_event(const bobo_event_t *ev) {
  const int w = bobo_screen_width();
  switch (ev->type) {
    case BOBO_EV_REDRAW:
      draw_reader(BOBO_REFRESH_HALF);
      break;
    case BOBO_EV_TAP:
      if (menu_open) {
        for (int i = 0; i < MENU_ROWS; ++i)
          if (ev->y >= menu_y[i] && ev->y < menu_y[i] + menu_h) {
            menu_action(i);
            return;
          }
        menu_open = false;  // a tap outside closes the menu
        draw_reader(BOBO_REFRESH_FAST);
      } else if (ev->x < w / 3) {
        turn(-1);
      } else if (ev->x > w * 2 / 3) {
        turn(1);
      } else {
        menu_open = true;
        draw_reader(BOBO_REFRESH_FAST);
      }
      break;
    case BOBO_EV_LONG_TAP:
      if (!menu_open) {
        menu_open = true;
        draw_reader(BOBO_REFRESH_FAST);
      }
      break;
    case BOBO_EV_SWIPE:  // left or up: next page
      turn(ev->dx < 0 || (ev->dx == 0 && ev->dy < 0) ? 1 : -1);
      break;
    case BOBO_EV_BUTTON:
      if (ev->button == BOBO_BTN_BACK) {
        if (menu_open) {
          menu_open = false;
          draw_reader(BOBO_REFRESH_FAST);
        } else {
          close_book(true);
          draw_list(BOBO_REFRESH_HALF);
        }
      } else if (ev->button == BOBO_BTN_CONFIRM) {
        if (menu_open) {
          menu_action(0);
        } else {
          menu_open = true;
          draw_reader(BOBO_REFRESH_FAST);
        }
      } else if (ev->button == BOBO_BTN_DOWN || ev->button == BOBO_BTN_RIGHT) {
        turn(1);
      } else if (ev->button == BOBO_BTN_UP || ev->button == BOBO_BTN_LEFT) {
        turn(-1);
      }
      break;
    default:
      break;
  }
}

// ---- List screen --------------------------------------------------------------------

static void draw_list(int mode) {
  const int w = bobo_screen_width();
  const int h = bobo_screen_height();
  const int x = px(24), rw = w - px(48);
  const int body = bobo_line_height(BOBO_FONT_BODY), small = bobo_line_height(BOBO_FONT_SMALL);
  bobo_clear();
  int y = bobo_draw_header("书摊示例") + px(8);
  for (int i = 0; i < BOOK_COUNT; ++i) {
    const int row_h = body + small + px(32);
    item_y[i] = y;
    item_h[i] = row_h;
    if (i == sel) bobo_fill_rect(x, y + px(10), px(5), row_h - px(20), true);  // the cursor
    bobo_draw_text(BOBO_FONT_BODY, x + px(18), y + px(12), kBooks[i].title, true, true);
    char sub[96];
    const int at = saved_page(i);
    if (at >= 0)
      snprintf(sub, sizeof(sub), "%s · 读到第 %d 页", kBooks[i].author, at + 1);
    else
      snprintf(sub, sizeof(sub), "%s · 还没读", kBooks[i].author);
    bobo_draw_text(BOBO_FONT_SMALL, x + px(18), y + px(18) + body, sub, true, false);
    y += row_h;
  }
  y += px(16);
  const int bh = body + px(24);
  item_y[BOOK_COUNT] = y;
  item_h[BOOK_COUNT] = bh;
  const bool on = sel == BOOK_COUNT;
  if (on) bobo_fill_round_rect(x, y, rw, bh, bh / 2, true);
  else bobo_draw_round_rect(x, y, rw, bh, 2, bh / 2, true);
  draw_centered(BOBO_FONT_BODY, y + px(12), "清空首页上的书", !on, false);
  y += bh + px(24);

  char line[96];
  snprintf(line, sizeof(line), "首页书籍权限：%s", bobo_has_capability("home.books") ? "已开启" : "已关闭");
  bobo_draw_text(BOBO_FONT_SMALL, x, y, line, true, false);
  y += small + px(8);
  snprintf(line, sizeof(line), "阅读时长权限：%s", bobo_has_capability("reading.stats") ? "已开启" : "已关闭");
  bobo_draw_text(BOBO_FONT_SMALL, x, y, line, true, false);
  y += small + px(16);
  if (notice[0]) bobo_draw_text(BOBO_FONT_SMALL, x, y, notice, true, true);
  draw_centered(BOBO_FONT_SMALL, h - small - px(24), "点一本书开始读 · 返回键退出", true, false);
  bobo_refresh(mode);
}

static void list_activate(int item) {
  if (item < BOOK_COUNT) {
    open_book(item, saved_page(item));
    return;
  }
  const int rc = bobo_home_book_clear();
  if (rc == BOBO_OK)
    snprintf(notice, sizeof(notice), "已清空本应用放在首页的书。");
  else if (rc == BOBO_ERR_DENIED)
    snprintf(notice, sizeof(notice), "首页书籍权限已关闭：在 应用信息 > 权限 里打开。");
  else
    snprintf(notice, sizeof(notice), "没能清空（错误 %d）。", rc);
  draw_list(BOBO_REFRESH_FAST);
}

// Returns true when the app should exit.
static bool list_event(const bobo_event_t *ev) {
  switch (ev->type) {
    case BOBO_EV_REDRAW:
      draw_list(BOBO_REFRESH_HALF);
      break;
    case BOBO_EV_TAP:
      for (int i = 0; i < ITEMS; ++i)
        if (ev->y >= item_y[i] && ev->y < item_y[i] + item_h[i]) {
          sel = i;
          list_activate(i);
          break;
        }
      break;
    case BOBO_EV_BUTTON:
      if (ev->button == BOBO_BTN_BACK) return true;
      if (ev->button == BOBO_BTN_CONFIRM) {
        list_activate(sel);
      } else if (ev->button == BOBO_BTN_DOWN || ev->button == BOBO_BTN_RIGHT) {
        sel = (sel + 1) % ITEMS;
        draw_list(BOBO_REFRESH_FAST);
      } else if (ev->button == BOBO_BTN_UP || ev->button == BOBO_BTN_LEFT) {
        sel = (sel + ITEMS - 1) % ITEMS;
        draw_list(BOBO_REFRESH_FAST);
      }
      break;
    default:
      break;
  }
  return false;
}

// ---- Start ------------------------------------------------------------------------------

// The ref of a home entry is "<key>:<page>"; opens that book, or returns false.
static bool open_ref(const char *ref) {
  const char *colon = strrchr(ref, ':');
  if (!colon) return false;
  const size_t n = (size_t)(colon - ref);
  for (int i = 0; i < BOOK_COUNT; ++i)
    if (strlen(kBooks[i].key) == n && strncmp(kBooks[i].key, ref, n) == 0) {
      open_book(i, atoi(colon + 1));
      return true;
    }
  return false;
}

int app_main(int argc, char *argv[]) {
  // From this app's entry in the home page's 最近阅读: argv[2] = "", argv[3] = its ref.
  const bool from_home = argc >= 4 && argv[2][0] == '\0' && argv[3][0] != '\0';
  if (!(from_home && open_ref(argv[3]))) draw_list(BOBO_REFRESH_HALF);

  for (;;) {
    bobo_event_t ev;
    if (!bobo_wait_event(&ev, 60000)) continue;
    if (ev.type == BOBO_EV_EXIT) break;
    if (current >= 0)
      reader_event(&ev);
    else if (list_event(&ev))
      break;
  }
  // Leaving the app while reading: put the book on the home page and finish
  // the reading-time session (the host would finish it too).
  if (current >= 0) close_book(true);
  return 0;
}
