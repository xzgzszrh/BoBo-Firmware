// 极速漫画 (comic-engine): a minimal local reading engine for CBZ / ZIP comics,
// the API 8 sample of app-sdk/docs/API8.md §6.2.
//
// The system starts it with argc = 4, argv[2] = the book's TF card path and
// argv[3] = the ref it stored last time (here: the page index as decimal
// text, "" the first time) once the user picked it in 设置 › 阅读 › 阅读引擎
// or under 打开方式 in BoBo 阅读. It lists the archive's pictures (zip.c),
// draws one page at a time with bobo_image_draw_mem, turns pages on taps,
// swipes and keys, and reports the position (bobo_book_position, needs
// "reader.engine") and the reading time (bobo_reading_*, "reading.stats").
// Started from the launcher (argc = 2) it explains how to pick it.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bobo_app.h"
#include "zip.h"

static zip_book_t book;
static uint8_t *image;  // the current page's bytes, grown as needed
static uint32_t image_cap;
static int page;        // index into book.pages
static bool stats_on;   // bobo_reading_begin succeeded

static int px(int n) { return bobo_screen_width() > 600 ? n * 5 / 4 : n; }

// Bytes of the UTF-8 character at p (a truncated sequence counts what is there).
static size_t utf8_len(const char *p) {
  const unsigned char c = (unsigned char)*p;
  const size_t n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
  for (size_t i = 1; i < n; ++i)
    if (!p[i]) return i;
  return n;
}

// Draws `text` wrapped to `width`, one character at a time ('\n' breaks a
// line); stops above `bottom`. Returns the y below the last line.
static int draw_wrapped(int font, const char *text, int x, int y, int width, int bottom) {
  const int step = bobo_line_height(font) + px(6);
  char line[160];
  size_t len = 0;
  int line_w = 0;
  for (const char *p = text;;) {
    const bool end = *p == '\0';
    const bool newline = *p == '\n';
    if (end && len == 0) break;
    size_t n = 0;
    int cw = 0;
    if (!end && !newline) {
      char ch[5];
      n = utf8_len(p);
      memcpy(ch, p, n);
      ch[n] = '\0';
      cw = bobo_text_advance(font, ch, false);
    }
    const bool full = n > 0 && len > 0 && (line_w + cw > width || len + n >= sizeof(line));
    if (end || newline || full) {
      if (y + step > bottom) break;
      line[len] = '\0';
      if (len) bobo_draw_text(font, x, y, line, true, false);
      y += step;
      len = 0;
      line_w = 0;
      if (end) break;
      if (newline) ++p;
      continue;  // a character that did not fit starts the next line
    }
    memcpy(line + len, p, n);
    len += n;
    line_w += cw;
    p += n;
  }
  return y;
}

// A text screen: the system header, the body and a hint at the bottom.
static void draw_message(const char *title, const char *body) {
  const int w = bobo_screen_width();
  const int h = bobo_screen_height();
  bobo_clear();
  const int top = bobo_draw_header(title) + px(16);
  draw_wrapped(BOBO_FONT_BODY, body, px(24), top, w - px(48), h - px(64));
  const char *hint = "返回键退出";
  bobo_draw_text(BOBO_FONT_SMALL, (w - bobo_text_width(BOBO_FONT_SMALL, hint, false)) / 2, h - px(44), hint, true,
                 false);
  bobo_refresh(BOBO_REFRESH_HALF);
}

// Shows a text screen until Back, or until the system closes the app.
static int message_loop(const char *title, const char *body) {
  draw_message(title, body);
  for (;;) {
    bobo_event_t ev;
    if (!bobo_wait_event(&ev, 60000)) continue;
    if (ev.type == BOBO_EV_EXIT) return 0;
    if (ev.type == BOBO_EV_BUTTON && ev.button == BOBO_BTN_BACK) return 0;
    if (ev.type == BOBO_EV_REDRAW) draw_message(title, body);
  }
}

// Started without a book: how to make this the reader of CBZ / ZIP files.
static int show_help(void) {
  static char body[1024];
  snprintf(body, sizeof(body),
           "这是一个阅读引擎：它替系统打开 CBZ / ZIP 漫画，自己不列书。\n"
           "\n"
           "启用：设置 > 阅读 > 阅读引擎，把 CBZ 或 ZIP 选成「极速漫画」。只想试一次：在 BoBo 阅读的书库里"
           "长按一本漫画 > 打开方式 > 极速漫画。\n"
           "\n"
           "之后从书库或首页「最近阅读」打开漫画就由它显示，并回到上次那一页。\n"
           "\n"
           "示例引擎只显示 ZIP 里未压缩（stored）的 JPEG / PNG 页面；压缩过的漫画用 zip -0 重新打包，"
           "或者继续用系统阅读器。\n"
           "\n"
           "本机：阅读引擎权限%s，阅读时长权限%s，按键权限%s（应用信息 > 权限）。",
           bobo_has_capability("reader.engine") ? "已开启" : "已关闭",
           bobo_has_capability("reading.stats") ? "已开启" : "已关闭",
           bobo_has_capability("buttons") ? "已开启" : "已关闭");
  return message_loop("极速漫画", body);
}

static const char *describe(int rc) {
  switch (rc) {
    case ZIP_ERR_OPEN:
      return "打不开这个文件：它可能已被移走或改名。";
    case ZIP_ERR_IO:
      return "读 TF 卡出错了。退出后再打开一次试试。";
    case ZIP_ERR_FORMAT:
      return "这不是有效的 ZIP / CBZ 文件，或者文件已损坏。";
    case ZIP_ERR_ZIP64:
      return "这是 ZIP64 格式（超过 4 GB 或 65535 个文件），示例引擎不支持。";
    case ZIP_ERR_NOMEM:
      return "内存不够打开这本书。";
    case ZIP_ERR_EMPTY:
      return "压缩包里没有 JPEG / PNG / BMP 图片。";
    case ZIP_ERR_DEFLATE:
      return "这一页在 ZIP 里是压缩存储的（deflate）。示例引擎只显示未压缩（stored）的页面："
             "用 zip -0 重新打包，或在 设置 > 阅读 > 阅读引擎 里换回系统阅读器。";
    case ZIP_ERR_ENCRYPTED:
      return "这一页加了密码，不能显示。";
    case ZIP_ERR_TOO_BIG:
      return "这一页的图片超过 4 MB，示例引擎不显示。";
    default:
      return "这一页的图片解不开（支持 JPEG、PNG、BMP）。";
  }
}

// Reads and draws the current page. Reading time counts only while a page is
// really on screen, so the visible flag follows the result.
static void draw_page(int mode) {
  const int w = bobo_screen_width();
  const int h = bobo_screen_height();
  const int n = zip_read_page(&book, page, &image, &image_cap);  // file work before the drawing frame
  bobo_clear();
  const int top = bobo_draw_status_bar();
  const int foot = bobo_line_height(BOBO_FONT_SMALL) + px(12);
  // FIT keeps the whole page; or in BOBO_IMAGE_GRAY for 4 gray levels (slower refresh).
  const bool shown = n > 0 && bobo_image_draw_mem(image, (size_t)n, 0, top, w, h - top - foot, BOBO_IMAGE_FIT);
  if (!shown) {
    static char text[512];
    snprintf(text, sizeof(text), "第 %d 页（%s）\n\n%s", page + 1, book.pages[page].name, describe(n > 0 ? 0 : n));
    draw_wrapped(BOBO_FONT_BODY, text, px(24), top + px(24), w - px(48), h - foot);
  }
  char footer[32];
  snprintf(footer, sizeof(footer), "%d / %d", page + 1, book.count);
  bobo_draw_text(BOBO_FONT_SMALL, (w - bobo_text_width(BOBO_FONT_SMALL, footer, false)) / 2, h - foot + px(4),
                 footer, true, false);
  bobo_refresh(mode);
  if (stats_on) bobo_reading_visible(shown);
}

// Stores where the reader is: the system passes the ref back as argv[3] the
// next time it opens this book, and shows the percentage in 最近阅读.
static void save_position(void) {
  char ref[16];
  snprintf(ref, sizeof(ref), "%d", page);
  const int progress = book.count > 1 ? page * 100 / (book.count - 1) : 100;
  const int rc = bobo_book_position(ref, progress);
  if (rc != BOBO_OK) bobo_log("comic: bobo_book_position failed (%d)", rc);
}

static void turn(int delta) {
  const int next = page + delta;
  if (next < 0 || next >= book.count) return;  // before the first / after the last page
  page = next;
  draw_page(BOBO_REFRESH_FAST);
  if (stats_on) bobo_reading_page();  // a page turn is reading activity
  save_position();
}

// The reading-time key of a book: "cbz-" and the FNV-1a hash of its path
// (1..64 bytes of A-Z a-z 0-9 . _ - : /).
static void book_key(const char *path, char *out, size_t size) {
  uint32_t h = 2166136261u;
  for (const unsigned char *p = (const unsigned char *)path; *p; ++p) h = (h ^ *p) * 16777619u;
  snprintf(out, size, "cbz-%08lx", (unsigned long)h);
}

// The file name without its extension (the host cuts titles to 63 bytes).
static void book_title(const char *path, char *out, size_t size) {
  const char *slash = strrchr(path, '/');
  snprintf(out, size, "%s", slash ? slash + 1 : path);
  char *dot = strrchr(out, '.');
  if (dot && dot != out) *dot = '\0';
}

int app_main(int argc, char *argv[]) {
  const char *path = argc >= 4 ? argv[2] : "";
  const char *ref = argc >= 4 ? argv[3] : "";
  if (!path[0]) return show_help();  // from the launcher

  const int rc = zip_open(&book, path);
  if (rc != ZIP_OK) {
    static char body[512];
    snprintf(body, sizeof(body), "%s\n\n%s", describe(rc), path);
    return message_loop("极速漫画", body);
  }
  page = ref[0] ? (int)strtol(ref, NULL, 10) : 0;
  if (page < 0 || page >= book.count) page = 0;

  // The page keys (named after the user's 侧键翻页 setting), short presses
  // only: claiming the double press would delay every turn by ~350 ms. The
  // narrow back edge keeps a right swipe near the left edge a page turn.
  // Without the "buttons" permission nothing is lent and the side keys keep
  // arriving as BOBO_BTN_UP / BOBO_BTN_DOWN (handled below).
  const uint32_t lent =
      bobo_buttons_claim(BOBO_KEY_PAGE_BACK | BOBO_KEY_PAGE_FORWARD | BOBO_CLAIM_NARROW_BACK_EDGE, BOBO_GESTURE_SHORT);
  bobo_log("comic: %d pages (%d other entries), ref \"%s\", keys lent 0x%lx", book.count, book.skipped, ref,
           (unsigned long)lent);

  static char key[24], title[256];
  book_key(path, key, sizeof(key));
  book_title(path, title, sizeof(title));
  stats_on = bobo_reading_begin(key, title) == BOBO_OK;
  draw_page(BOBO_REFRESH_HALF);
  save_position();

  bool running = true;
  while (running) {
    bobo_event_t ev;
    if (!bobo_wait_event(&ev, 60000)) continue;
    switch (ev.type) {
      case BOBO_EV_EXIT:
        running = false;
        break;
      case BOBO_EV_REDRAW:  // the control center or a popup covered the page
        draw_page(BOBO_REFRESH_HALF);
        break;
      case BOBO_EV_TAP:
        turn(ev.x < bobo_screen_width() / 2 ? -1 : 1);
        break;
      case BOBO_EV_SWIPE:  // swipe left or up: next page
        turn(ev.dx < 0 || (ev.dx == 0 && ev.dy < 0) ? 1 : -1);
        break;
      case BOBO_EV_KEY:  // a claimed key: button = BOBO_BTN_PAGE_*, x = BOBO_GESTURE_*
        if (ev.button == BOBO_BTN_PAGE_FORWARD)
          turn(1);
        else if (ev.button == BOBO_BTN_PAGE_BACK)
          turn(-1);
        break;
      case BOBO_EV_BUTTON:  // keys that are not lent arrive as before
        if (ev.button == BOBO_BTN_BACK)
          running = false;
        else if (ev.button == BOBO_BTN_DOWN || ev.button == BOBO_BTN_RIGHT || ev.button == BOBO_BTN_CONFIRM)
          turn(1);
        else if (ev.button == BOBO_BTN_UP || ev.button == BOBO_BTN_LEFT)
          turn(-1);
        break;
      default:
        break;
    }
  }

  save_position();
  if (stats_on) bobo_reading_finish();  // leaving the app finishes too; explicit is clearer
  bobo_buttons_claim(0, 0);             // the host gives the keys back on exit anyway
  zip_close(&book);
  free(image);
  return 0;
}
