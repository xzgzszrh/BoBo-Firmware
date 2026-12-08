/* Dev test: exercises the developer tools end to end (app-sdk/docs/recipes/debug-crash.md).
 *
 *   浮点运算   double and 64-bit arithmetic: the firmware's libgcc helpers (API 6)
 *   长日志     a 600-byte bobo_log message (log.subscribe gets it whole)
 *   键盘       bobo_keyboard; bobo.py text "..." --submit types into it
 *   崩溃       writes through a NULL pointer three calls deep: the device reboots,
 *              bobo.py crash --symbolize names crash_store() in this file
 *
 * At start it logs each button's rectangle, so a script can tap them without a screenshot. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bobo_app.h"

static int px(int n) { return bobo_screen_width() > 600 ? n * 5 / 4 : n; }

enum { B_MATH, B_LOG, B_KEYBOARD, B_CRASH, B_EXIT, B_COUNT };
static const char* const kLabels[B_COUNT] = {"浮点运算", "长日志", "键盘", "崩溃（空指针写）", "退出"};
static struct {
  int x, y, w, h;
} buttons[B_COUNT];
static char status[160] = "点一个按钮";

static void layout(void) {
  int y = px(96) + px(56);
  for (int i = 0; i < B_COUNT; ++i, y += px(72)) {
    buttons[i].x = px(24);
    buttons[i].y = y;
    buttons[i].w = bobo_screen_width() - px(48);
    buttons[i].h = px(56);
    bobo_log("button %d %s at %d,%d size %dx%d (center %d %d)", i, kLabels[i], buttons[i].x, buttons[i].y,
             buttons[i].w, buttons[i].h, buttons[i].x + buttons[i].w / 2, buttons[i].y + buttons[i].h / 2);
  }
}

static void draw(int refresh) {
  bobo_clear();
  const int top = bobo_draw_header("开发测试");
  bobo_draw_text(BOBO_FONT_BODY, px(24), top + px(16), status, true, false);
  for (int i = 0; i < B_COUNT; ++i) {
    bobo_draw_round_rect(buttons[i].x, buttons[i].y, buttons[i].w, buttons[i].h, 2, px(10), true);
    bobo_draw_text(BOBO_FONT_BODY, buttons[i].x + px(16), buttons[i].y + px(14), kLabels[i], true, false);
  }
  bobo_refresh(refresh);
}

/* Plain C arithmetic that needs libgcc on these CPUs: double division (__divdf3),
 * int64 division and modulo (__divdi3, __umoddi3), conversions, clz. */
static void math(void) {
  volatile double a = 22.0, b = 7.0;
  volatile int64_t big = 9007199254740993LL;
  volatile uint64_t ub = 18446744073709551557ULL;
  const double q = a / b;
  const int64_t d = big / 1000003;
  const uint64_t m = ub % 4294967291ULL;
  const int clz = __builtin_clz((unsigned)(d & 0xFFFFFF) | 1);
  const long milli = (long)(q * 1000.0);
  snprintf(status, sizeof(status), "22/7=%ld/1000 big/1000003=%lld mod=%llu clz=%d", milli, (long long)d,
           (unsigned long long)m, clz);
  bobo_log("math %s", status);
}

static void long_log(void) {
  char text[640];
  int n = 0;
  for (int i = 0; n < 600; ++i) n += snprintf(text + n, sizeof(text) - n, "[%03d] 日志片段 ", i);
  bobo_log("long %d bytes: %s", n, text);
  snprintf(status, sizeof(status), "已写 %d 字节的日志", n);
}

/* noinline: three real frames for the backtrace. */
__attribute__((noinline)) static void crash_store(volatile int* where, int value) {
  bobo_log("crash: writing %d to %p", value, (void*)where);
  *where = value; /* the faulting store */
}
__attribute__((noinline)) static void crash_middle(int value) { crash_store((volatile int*)0, value + 1); }
__attribute__((noinline)) static void crash_now(void) { crash_middle(41); }

int app_main(int argc, char* argv[]) {
  (void)argc;
  bobo_log("devtest started in %s, screen %dx%d", argv[1], bobo_screen_width(), bobo_screen_height());
  layout();
  draw(BOBO_REFRESH_HALF);
  for (;;) {
    bobo_event_t ev;
    if (!bobo_wait_event(&ev, 60000)) continue;
    if (ev.type == BOBO_EV_EXIT || (ev.type == BOBO_EV_BUTTON && ev.button == BOBO_BTN_BACK)) break;
    if (ev.type == BOBO_EV_REDRAW) draw(BOBO_REFRESH_HALF);
    if (ev.type != BOBO_EV_TAP) continue;
    int hit = -1;
    for (int i = 0; i < B_COUNT; ++i)
      if (ev.x >= buttons[i].x && ev.x < buttons[i].x + buttons[i].w && ev.y >= buttons[i].y &&
          ev.y < buttons[i].y + buttons[i].h)
        hit = i;
    bobo_log("tap %d,%d -> %d", ev.x, ev.y, hit);
    if (hit == B_MATH) {
      math();
    } else if (hit == B_LOG) {
      long_log();
    } else if (hit == B_KEYBOARD) {
      char typed[128];
      if (bobo_keyboard("输入一段文字", "", typed, sizeof(typed), false)) {
        bobo_log("keyboard: %s", typed);
        snprintf(status, sizeof(status), "键盘：%s", typed);
      } else {
        snprintf(status, sizeof(status), "键盘已取消");
      }
      draw(BOBO_REFRESH_HALF);
      continue;
    } else if (hit == B_CRASH) {
      crash_now();
    } else if (hit == B_EXIT) {
      break;
    } else {
      continue;
    }
    draw(BOBO_REFRESH_FAST);
  }
  bobo_log("devtest exits");
  return 7;  /* shows up as app_main's code in app.stop / app events */
}
