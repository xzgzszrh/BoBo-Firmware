#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "mijia.h"
#include "third_party/qrcodegen/qrcodegen.h"

enum page { WELCOME, REGIONS, LOGIN, HOME, HOMES, DETAIL, CHOICES, SETTINGS, ABOUT, MESSAGE, CONFIRM };
enum action {
  A_NONE,
  A_BACK,
  A_LOGIN,
  A_MANUAL,
  A_CODE,
  A_REGIONS,
  A_REGION,
  A_HOME,
  A_HOMES,
  A_REFRESH,
  A_SETTINGS,
  A_SYNC,
  A_LOGOUT,
  A_ABOUT,
  A_PREV,
  A_NEXT,
  A_DEVICE,
  A_TOGGLE,
  A_BOOL,
  A_MINUS,
  A_PLUS,
  A_CHOICES,
  A_CHOICE,
  A_ACTION,
  A_ACCEPT,
  A_RETRY,
  A_CLEANUP
};
typedef struct {
  int x, y, w, h, action, arg;
} hit;
static hit hits[48];
static int hit_count;
static enum page page, return_page, confirm_return;
static int page_no, prop_page, choice_page, choice_prop, homes_page;
static int home_indices[MJ_MAX_DEVICES], home_size, content_top;
static int pending_action, pending_arg, retry_action, retry_arg;
static bool dirty, exit_requested, loading_shown, clean_refresh, init_failed;
/* The panel shows the page draw() last made (not a keyboard or the launcher). */
static bool screen_valid;
static unsigned refresh_count;
static int inbox_handle;
static char message[384], login_notice[384], login_url[1536], code_input[BOBO_AUTH_CODE_MAX + 1];
static uint8_t *qr, *qr_temp;
static bool qr_ready;

static void wipe_login(void* p, size_t n) {
  volatile unsigned char* v = p;
  while (n--) *v++ = 0;
}
static void close_inbox(void) {
  int handle = inbox_handle;
  inbox_handle = 0; /* Disarm before any further event or network work. */
  if (handle > 0) bobo_auth_inbox_close(handle);
  wipe_login(mj.oauth_state, sizeof(mj.oauth_state));
  wipe_login(login_url, sizeof(login_url));
  if (qr) wipe_login(qr, qrcodegen_BUFFER_LEN_FOR_VERSION(16));
  if (qr_temp) wipe_login(qr_temp, qrcodegen_BUFFER_LEN_FOR_VERSION(16));
  qr_ready = false;
}
static void clear_login(void) {
  close_inbox();
  wipe_login(code_input, sizeof(code_input));
}
static const char* const regions[] = {"cn", "de", "i2", "ru", "sg", "us"};

static int px(int n) { return bobo_screen_width() > 600 ? n * 5 / 4 : n; }
static int margin(void) { return px(24); }
static int width(void) { return bobo_screen_width(); }
static int height(void) { return bobo_screen_height(); }
static void change_page(enum page p) {
  if (page == LOGIN && p != LOGIN) clear_login();
  page = p;
  dirty = true;
  if (p == LOGIN) clean_refresh = true; /* crisp QR code */
}

static void add_hit(int x, int y, int w, int h, int action, int arg) {
  if (action == A_NONE || hit_count >= (int)(sizeof(hits) / sizeof(hits[0]))) return;
  hits[hit_count++] = (hit){x, y, w, h, action, arg};
}

static void clipped(int font, int x, int y, int w, const char* text, bool black, bool bold) {
  char buf[256];
  mj_copy(buf, sizeof(buf), text);
  size_t n = strlen(buf);
  while (n && bobo_text_width(font, buf, bold) > w) {
    do {
      --n;
    } while (n && ((unsigned char)buf[n] & 0xc0) == 0x80);
    buf[n] = '\0';
  }
  if (n) bobo_draw_text(font, x, y, buf, black, bold);
}

static int wrapped(const char* text, int x, int y, int w, int bottom, int font) {
  char line[256];
  size_t n = 0;
  const int lh = bobo_line_height(font) + px(5);
  while (*text && y + lh <= bottom) {
    unsigned char c = (unsigned char)*text;
    size_t k = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
    if (strlen(text) < k) break;
    if (*text == '\n') {
      line[n] = 0;
      bobo_draw_text(font, x, y, line, true, false);
      y += lh;
      n = 0;
      ++text;
      continue;
    }
    if (n + k >= sizeof(line)) {
      line[n] = 0;
      bobo_draw_text(font, x, y, line, true, false);
      y += lh;
      n = 0;
      continue;
    }
    memcpy(line + n, text, k);
    line[n + k] = 0;
    if (n && bobo_text_width(font, line, false) > w) {
      line[n] = 0;
      bobo_draw_text(font, x, y, line, true, false);
      y += lh;
      n = 0;
      continue;
    }
    n += k;
    text += k;
  }
  if (n && y + lh <= bottom) {
    line[n] = 0;
    bobo_draw_text(font, x, y, line, true, false);
    y += lh;
  }
  return y;
}

static void button(int x, int y, int w, int h, const char* label, int action, int arg, bool primary) {
  if (primary)
    bobo_fill_round_rect(x, y, w, h, px(10), true);
  else
    bobo_draw_round_rect(x, y, w, h, 2, px(10), true);
  int tw = bobo_text_width(BOBO_FONT_BODY, label, false);
  int tx = x + (w - tw) / 2;
  if (tx < x + px(6)) tx = x + px(6);
  clipped(BOBO_FONT_BODY, tx, y + (h - bobo_line_height(BOBO_FONT_BODY)) / 2, w - px(12), label, !primary, false);
  add_hit(x, y, w, h, action, arg);
}

static void footer(int current, int total) {
  const int m = margin(), y = height() - px(70), bw = px(108);
  char buf[48];
  if (current > 0) button(m, y, bw, px(48), "上一页", A_PREV, 0, false);
  if (current + 1 < total) button(width() - m - bw, y, bw, px(48), "下一页", A_NEXT, 0, false);
  snprintf(buf, sizeof(buf), "%d / %d", current + 1, total > 0 ? total : 1);
  int tw = bobo_text_width(BOBO_FONT_SMALL, buf, false);
  bobo_draw_text(BOBO_FONT_SMALL, (width() - tw) / 2, y + px(15), buf, true, false);
}

static int rows(int top, int row_h) {
  int n = (height() - px(92) - top) / row_h;
  return n > 0 ? n : 1;
}

static void rebuild_home(void) {
  home_size = 0;
  for (int i = 0; i < mj.device_count; ++i)
    if (!strcmp(mj.devices[i].home_id, mj.home_id)) home_indices[home_size++] = i;
}

static const char* home_name(void) {
  for (int i = 0; i < mj.home_count; ++i)
    if (!strcmp(mj.homes[i].id, mj.home_id)) return mj.homes[i].name;
  return "选择家庭";
}

static void show_message(const char* text, enum page back, int retry) {
  mj_copy(message, sizeof(message), text);
  return_page = back;
  retry_action = retry;
  retry_arg = 0;
  change_page(MESSAGE);
}

static void failed(enum page back, int retry) {
  if (exit_requested) return;
  if (mj_cleanup_pending()) {
    show_message(mj.error[0] ? mj.error : "退出状态尚未清理完成，请重试清理，勿继续 AI 控制。", WELCOME, A_CLEANUP);
  } else if (!mj.logged_in && back != LOGIN && back != WELCOME) {
    show_message(mj.error[0] ? mj.error : "登录已失效，请重新登录。", WELCOME, A_LOGIN);
  } else {
    show_message(mj.error[0] ? mj.error : "操作失败，请重试。", back, retry);
  }
}

void mj_progress(const char* text) {
  if (loading_shown || exit_requested) return;
  loading_shown = true;
  if (screen_valid) {
    /* A toast over the current page: one small fast update, no page swap. */
    const int m = margin(), h = px(60), y = height() - px(150), w = width() - 2 * m;
    bobo_fill_round_rect(m, y, w, h, px(12), false);
    bobo_draw_round_rect(m, y, w, h, 2, px(12), true);
    clipped(BOBO_FONT_BODY, m + px(18), y + (h - bobo_line_height(BOBO_FONT_BODY)) / 2, w - px(36), text, true, false);
    bobo_refresh(BOBO_REFRESH_FAST);
    return;
  }
  bobo_clear();
  int top = bobo_draw_header("米家");
  content_top = top;
  wrapped(text, margin(), top + px(60), width() - 2 * margin(), height() - px(150), BOBO_FONT_BODY);
  wrapped("加载中，请稍候。长按返回退出。", margin(), height() - px(140), width() - 2 * margin(), height() - px(40),
          BOBO_FONT_SMALL);
  bobo_refresh(BOBO_REFRESH_HALF);
  clean_refresh = false; /* the panel was just cleaned; the result can follow fast */
}

bool mj_cancelled(void) {
  bobo_event_t ev;
  for (int i = 0; i < 16 && bobo_wait_event(&ev, 0); ++i)
    if (ev.type == BOBO_EV_EXIT) {
      exit_requested = true;
      clear_login();
    }
  return exit_requested;
}

static const char* inbox_error(int error) {
  switch (error) {
    case BOBO_AUTH_ERR_NETWORK:
      return "自动接收已停止：Wi-Fi 断开或网络变化。请连接同一 Wi-Fi 后重试，也可选择手工登录。";
    case BOBO_AUTH_ERR_BUSY:
      return "自动接收未就绪：收件箱或名称服务被占用。请稍后重试，或选择手工登录。";
    case BOBO_AUTH_ERR_CONFLICT:
      return "自动接收未就绪：名称冲突或端口暂被占用。刚完成回跳时请等约两分钟再试，或选择手工登录。";
    case BOBO_AUTH_ERR_EXPIRED:
      return "扫码授权已超时。请重试生成二维码，或选择手工登录。";
    case BOBO_AUTH_ERR_DENIED:
      return "授权已被拒绝。请重新扫码授权，或选择手工登录。";
    case BOBO_AUTH_ERR_BUFFER:
      return "授权码长度异常，自动接收已停止。请重试，或选择手工登录。";
    case BOBO_AUTH_ERR_INVALID:
      return "授权收件箱参数或回跳地址不匹配，自动接收未就绪。请升级固件后重试，或选择手工登录。";
    default:
      return "自动接收发生未知错误，已停止。请重试，或选择手工登录。";
  }
}
static void login_stopped(const char* text) {
  clear_login();
  mj_copy(login_notice, sizeof(login_notice), text);
  change_page(LOGIN);
}
static bool prepare_qr(void) {
  if (!mj_prepare_login(login_url, sizeof(login_url))) return false;
  /* Reuse PSRAM buffers; QR work buffers exceed the app task's stack budget. */
  if (!qr) qr = malloc(qrcodegen_BUFFER_LEN_FOR_VERSION(16));
  if (!qr_temp) qr_temp = malloc(qrcodegen_BUFFER_LEN_FOR_VERSION(16));
  if (!qr || !qr_temp) {
    mj_copy(mj.error, sizeof(mj.error), "内存不足，请退出后重试。");
    return false;
  }
  qr_ready = qrcodegen_encodeText(login_url, qr_temp, qr, qrcodegen_Ecc_MEDIUM, 1, 16, qrcodegen_Mask_AUTO, true);
  if (!qr_ready) mj_copy(mj.error, sizeof(mj.error), "授权二维码生成失败，请重试。");
  return qr_ready;
}
static void start_login(bool automatic) {
  clear_login(); /* Retry always closes the previous handle before opening another. */
  if (!prepare_qr()) {
    clear_login();
    failed(WELCOME, A_LOGIN);
    return;
  }
  if (mj_cancelled()) {
    clear_login();
    return;
  }
  if (automatic) {
    if (!(bobo_capabilities() & BOBO_CAP_AUTH_INBOX)) {
      login_stopped("固件不支持自动接收，请升级固件后重试，或明确选择手工扫码登录。");
      return;
    }
    char redirect[sizeof(MJ_REDIRECT) + 16] = {0};
    int handle = bobo_auth_inbox_open(mj.oauth_state, redirect, sizeof(redirect));
    if (handle <= 0) {
      login_stopped(inbox_error(handle));
      return;
    }
    inbox_handle = handle;
    if (memcmp(redirect, MJ_REDIRECT, sizeof(MJ_REDIRECT))) {
      login_stopped(inbox_error(BOBO_AUTH_ERR_INVALID));
      return;
    }
    mj_copy(login_notice, sizeof(login_notice),
            "手机与本机连接同一 Wi-Fi。扫码授权后将自动登录，无需按确认键。等待最长十分钟。");
  } else {
    mj_copy(login_notice, sizeof(login_notice),
            "手工模式：不会自动接收。扫码授权后，复制回跳地址中的 code 或完整链接，在本机输入。");
  }
  change_page(LOGIN);
}

static void draw_welcome(int top) {
  int m = margin(), w = width() - 2 * m;
  int y = wrapped("连接小米账号，在墨水屏上查看与控制家中设备。", m, top + px(24), w, top + px(160), BOBO_FONT_BODY);
  button(m, y + px(22), w, px(56), mj_region_name(mj.region), A_REGIONS, 0, false);
  button(m, y + px(100), w, px(60), "扫码登录", A_LOGIN, 0, true);
  wrapped(
      "手机与本机连接同一 "
      "Wi-Fi，扫码授权后自动登录。自动接收不可用时可明确选择手工登录。请勿把授权码或密码发到聊天里。",
      m, y + px(184), w, height() - px(150), BOBO_FONT_SMALL);
  button(m, height() - px(94), w, px(52), "关于与使用说明", A_ABOUT, 0, false);
}

static void draw_regions(int top) {
  int y = top + px(12), m = margin();
  for (int i = 0; i < 6; ++i) {
    button(m, y, width() - 2 * m, px(56), mj_region_name(regions[i]), A_REGION, i, !strcmp(mj.region, regions[i]));
    y += px(68);
  }
  wrapped("区域须与米家 App 一致。切换区域会退出当前账号。", m, y + px(8), width() - 2 * m, height() - px(24),
          BOBO_FONT_SMALL);
}

static void draw_login(int top) {
  int m = margin(), w = width() - 2 * m, y = top + px(12);
  clipped(BOBO_FONT_SMALL, m, y, w, mj_region_name(mj.region), true, false);
  y += px(34);
  if (qr_ready) {
    int n = qrcodegen_getSize(qr);
    int available = height() - y - px(320);
    if (available > w) available = w;
    int scale = available / (n + 8);
    if (scale > 0) {
      int side = (n + 8) * scale, x = (width() - side) / 2;
      for (int row = 0; row < n; ++row)
        for (int col = 0; col < n; ++col)
          if (qrcodegen_getModule(qr, col, row))
            bobo_fill_rect(x + (col + 4) * scale, y + (row + 4) * scale, scale, scale, true);
      y += side + px(14);
    }
  }
  wrapped(login_notice[0] ? login_notice : "自动接收未启动。请重试，或选择手工扫码登录。", m, y, w, height() - px(178),
          BOBO_FONT_SMALL);
  button(m, height() - px(162), w, px(52), "重试自动接收", A_LOGIN, 0, false);
  button(m, height() - px(94), w, px(56), qr_ready ? "手工输入 code / 链接" : "手工扫码登录",
         qr_ready ? A_CODE : A_MANUAL, 0, !inbox_handle);
}

static void draw_home(int top) {
  int m = margin(), y = top + px(8), small = px(72), gap = px(8);
  button(m, y, width() - 2 * m - 2 * (small + gap), px(50), home_name(), A_HOMES, 0, false);
  button(width() - m - 2 * small - gap, y, small, px(50), "刷新", A_REFRESH, 0, false);
  button(width() - m - small, y, small, px(50), "设置", A_SETTINGS, 0, false);
  y += px(70);
  int per = rows(y, px(108)), pages = (home_size + per - 1) / per;
  if (page_no >= pages) page_no = pages > 0 ? pages - 1 : 0;
  if (!home_size) {
    wrapped("这个家庭还没有设备。可以切换家庭，或重新同步。", m, y + px(40), width() - 2 * m, height() - px(190),
            BOBO_FONT_BODY);
    button(m, height() - px(166), width() - 2 * m, px(52), "重新同步设备", A_SYNC, 0, true);
  }
  for (int k = page_no * per; k < home_size && k < (page_no + 1) * per; ++k) {
    int idx = home_indices[k];
    mj_device* d = &mj.devices[idx];
    int rw = width() - 2 * m, toggle_w = px(80);
    bool toggle = !mj.cached && d->online && d->main_bool && d->main_valid;
    int text_w = rw - (toggle ? toggle_w + px(14) : 0);
    clipped(BOBO_FONT_SMALL, m, y, text_w, d->room[0] ? d->room : "未分配房间", true, false);
    clipped(BOBO_FONT_BODY, m, y + px(26), text_w, d->name, true, true);
    char status[160];
    snprintf(status, sizeof(status), "%s · %s",
             mj.cached   ? "待同步"
             : d->online ? "在线"
                         : "离线",
             d->summary[0] ? d->summary : "点开查看状态");
    clipped(BOBO_FONT_SMALL, m, y + px(63), text_w, status, true, false);
    add_hit(m, y, text_w, px(100), A_DEVICE, idx);
    if (toggle)
      button(width() - m - toggle_w, y + px(26), toggle_w, px(52), d->main_on ? "开" : "关", A_TOGGLE, idx, d->main_on);
    bobo_draw_line(m, y + px(100), width() - m, y + px(100), 1, true);
    y += px(108);
  }
  footer(page_no, pages);
}

static void draw_homes(int top) {
  int m = margin(), y = top + px(16), per = rows(y, px(72));
  for (int i = homes_page * per; i < mj.home_count && i < (homes_page + 1) * per; ++i) {
    button(m, y, width() - 2 * m, px(60), mj.homes[i].name, A_HOME, i, !strcmp(mj.homes[i].id, mj.home_id));
    y += px(72);
  }
  if (!mj.home_count)
    wrapped("暂无家庭，请返回后重新同步。", m, y, width() - 2 * m, height() - px(100), BOBO_FONT_BODY);
  footer(homes_page, (mj.home_count + per - 1) / per);
}

static bool choice_matches(const mj_prop* p, int index) {
  const char* value = p->choices[index].value;
  if (!strcmp(p->value, value)) return true;
  if (p->value[0] != '"' || value[0] != '"') return false;
  mj_json a = {0}, b = {0};
  char left[128], right[128];
  bool equal = mj_json_parse(&a, p->value) && mj_json_parse(&b, value) && mj_json_string(&a, 0, left, sizeof(left)) &&
               mj_json_string(&b, 0, right, sizeof(right)) && !strcmp(left, right);
  mj_json_free(&a);
  mj_json_free(&b);
  return equal;
}

/* MIoT spec unit names as the symbols people read; others as given. */
static const char* unit_label(const char* unit) {
  static const char* const map[][2] = {
      {"percentage", "%"}, {"celsius", "°C"}, {"fahrenheit", "°F"}, {"kelvin", "K"}, {"seconds", "秒"},
      {"minutes", "分钟"}, {"hours", "小时"}, {"days", "天"},           {"watt", "W"},  {"arcdegrees", "°"},
      {"metre", "m"},      {"pascal", "Pa"},  {"none", ""}};
  for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); ++i)
    if (!strcmp(unit, map[i][0])) return map[i][1];
  return unit;
}

static void prop_value(const mj_prop* p, char* out, size_t cap) {
  if (!p->valid) {
    mj_copy(out, cap, "状态未知");
    return;
  }
  if (p->is_bool) {
    mj_copy(out, cap, !strcmp(p->value, "true") ? "开" : "关");
    return;
  }
  for (int i = 0; i < p->choice_count; ++i)
    if (choice_matches(p, i)) {
      mj_copy(out, cap, p->choices[i].label);
      return;
    }
  const char* unit = unit_label(p->unit);
  snprintf(out, cap, "%s%s%s", p->value, unit[0] && unit[0] != '%' ? " " : "", unit);
}

static void draw_detail(int top) {
  if (mj.selected_device < 0 || mj.selected_device >= mj.device_count || !mj.spec) return;
  mj_device* d = &mj.devices[mj.selected_device];
  int m = margin(), y = top + px(8), w = width() - 2 * m;
  clipped(BOBO_FONT_BODY, m, y + px(6), w - px(88), d->name, true, true);
  clipped(BOBO_FONT_SMALL, m, y + px(37), w - px(88),
          mj.cached   ? "待同步 · 请返回首页刷新"
          : d->online ? "在线 · 操作后读取确认"
                      : "离线 · 暂不可控制",
          true, false);
  button(width() - m - px(80), y, px(80), px(52), "刷新", A_REFRESH, 0, false);
  y += px(78);
  int count = mj.spec->prop_count + mj.spec->action_count;
  int per = rows(y, px(120)), pages = (count + per - 1) / per;
  if (prop_page >= pages) prop_page = pages > 0 ? pages - 1 : 0;
  for (int i = prop_page * per; i < count && i < (prop_page + 1) * per; ++i) {
    if (i < mj.spec->prop_count) {
      mj_prop* p = &mj.spec->props[i];
      char value[192];
      prop_value(p, value, sizeof(value));
      clipped(BOBO_FONT_BODY, m, y, w, p->name, true, true);
      bool control = !mj.cached && p->writable && d->online;
      if (control && p->is_bool && p->valid) {
        clipped(BOBO_FONT_SMALL, m, y + px(43), w - px(114), value, true, false);
        button(width() - m - px(102), y + px(36), px(102), px(52), "切换", A_BOOL, i, false);
      } else if (control && p->choice_count) {
        clipped(BOBO_FONT_SMALL, m, y + px(43), w - px(114), value, true, false);
        button(width() - m - px(102), y + px(36), px(102), px(52), "选择", A_CHOICES, i, false);
      } else if (control && p->numeric && p->has_range && p->valid) {
        int bw = px(56);
        button(m, y + px(36), bw, px(52), "-", A_MINUS, i, false);
        clipped(BOBO_FONT_SMALL, m + bw + px(12), y + px(49), w - 2 * bw - px(24), value, true, false);
        button(width() - m - bw, y + px(36), bw, px(52), "+", A_PLUS, i, false);
      } else {
        clipped(BOBO_FONT_SMALL, m, y + px(43), w, value, true, false);
      }
    } else {
      int a = i - mj.spec->prop_count;
      mj_action* act = &mj.spec->actions[a];
      clipped(BOBO_FONT_BODY, m, y, w, act->name, true, true);
      if (!mj.cached && !act->input_count && d->online)
        button(m, y + px(36), w, px(52), "执行", A_ACTION, a, false);
      else
        clipped(BOBO_FONT_SMALL, m, y + px(43), w,
                act->input_count ? "此操作需要参数，暂不支持触摸执行"
                : mj.cached      ? "待同步，暂不可控制"
                                 : "设备离线",
                true, false);
    }
    bobo_draw_line(m, y + px(110), width() - m, y + px(110), 1, true);
    y += px(120);
  }
  if (!count)
    wrapped("未找到可显示的属性。可尝试刷新，或在米家 App 中操作。", m, y + px(30), w, height() - px(100),
            BOBO_FONT_BODY);
  footer(prop_page, pages);
}

static void draw_choices(int top) {
  mj_prop* p = &mj.spec->props[choice_prop];
  int m = margin(), y = top + px(12), w = width() - 2 * m;
  clipped(BOBO_FONT_BODY, m, y, w, p->name, true, true);
  y += px(48);
  int per = rows(y, px(68));
  for (int i = choice_page * per; i < p->choice_count && i < (choice_page + 1) * per; ++i) {
    button(m, y, w, px(56), p->choices[i].label, A_CHOICE, i, p->valid && choice_matches(p, i));
    y += px(68);
  }
  footer(choice_page, (p->choice_count + per - 1) / per);
}

static void draw_settings(int top) {
  int m = margin(), w = width() - 2 * m, y = top + px(18);
  clipped(BOBO_FONT_BODY, m, y, w, mj.nickname[0] ? mj.nickname : "已登录小米账号", true, true);
  y += px(44);
  char info[192];
  snprintf(info, sizeof(info), "%s · %d 个家庭 · %d 台设备", mj_region_name(mj.region), mj.home_count, mj.device_count);
  y = wrapped(info, m, y, w, y + px(90), BOBO_FONT_SMALL) + px(20);
  button(m, y, w, px(56), "切换服务器区域", A_REGIONS, 0, false);
  y += px(72);
  button(m, y, w, px(56), "重新同步设备", A_SYNC, 0, false);
  y += px(72);
  button(m, y, w, px(56), "退出登录", A_LOGOUT, 0, false);
  y += px(72);
  button(m, y, w, px(56), "关于与使用说明", A_ABOUT, 0, false);
  y += px(72);
  if (mj.cached || mj.truncated)
    wrapped(mj.truncated ? "设备或规格数量超过本版上限，部分内容未显示。" : "设备名单来自缓存，请联网刷新状态。", m, y,
            w, height() - px(20), BOBO_FONT_SMALL);
}

static void draw(void) {
  hit_count = 0;
  bobo_clear();
  const char* title = "米家";
  if (page == SETTINGS)
    title = "米家设置";
  else if (page == REGIONS)
    title = "选择服务器";
  else if (page == LOGIN)
    title = "登录米家";
  else if (page == HOMES)
    title = "选择家庭";
  else if (page == DETAIL)
    title = "设备详情";
  else if (page == CHOICES)
    title = "选择模式";
  else if (page == ABOUT)
    title = "关于米家";
  int top = bobo_draw_header(title), m = margin(), w = width() - 2 * m;
  content_top = top;
  switch (page) {
    case WELCOME:
      draw_welcome(top);
      break;
    case REGIONS:
      draw_regions(top);
      break;
    case LOGIN:
      draw_login(top);
      break;
    case HOME:
      draw_home(top);
      break;
    case HOMES:
      draw_homes(top);
      break;
    case DETAIL:
      draw_detail(top);
      break;
    case CHOICES:
      draw_choices(top);
      break;
    case SETTINGS:
      draw_settings(top);
      break;
    case ABOUT:
      wrapped(
          "米家 · BoBo 应用 0.2.0\n通过小米官方 Home Assistant "
          "云接口连接。非小米官方客户端。\n\n在页面打开或点击刷新时更新，不提供实时推送。离线设备不可控制。\n\n二维码："
          "Nayuki QR Code generator（MIT）。JSON：jsmn（MIT）。\n\n同一 Wi-Fi 自动接收或本机手工输入；回跳链接会核验 "
          "state。凭据保存在设备状态库，不写日志。\n\n同步网络调用无法中断，退出可能要等待请求完成。",
          m, top + px(20), w, height() - px(32), BOBO_FONT_SMALL);
      break;
    case MESSAGE:
      wrapped(message, m, top + px(40), w, height() - px(200), BOBO_FONT_BODY);
      if (retry_action)
        button(m, height() - px(170), w, px(56),
               retry_action == A_LOGIN     ? "重新登录"
               : retry_action == A_CLEANUP ? "重试清理"
                                           : "重试",
               A_RETRY, 0, true);
      button(m, height() - px(94), w, px(52), "返回", A_BACK, 0, false);
      break;
    case CONFIRM:
      wrapped(message, m, top + px(40), w, height() - px(200), BOBO_FONT_BODY);
      button(m, height() - px(170), w, px(56), "确认", A_ACCEPT, 0, true);
      button(m, height() - px(94), w, px(52), "取消", A_BACK, 0, false);
      break;
  }
  const bool clean = clean_refresh || refresh_count >= 20;
  bobo_refresh(clean ? BOBO_REFRESH_HALF : BOBO_REFRESH_FAST);
  refresh_count = clean ? 0 : refresh_count + 1;
  clean_refresh = false;
  screen_valid = true;
  dirty = false;
  loading_shown = false;
}

static void refresh_home(void) {
  rebuild_home();
  if (!content_top) mj_progress("正在读取设备状态");
  int per = rows(content_top + px(78), px(108));
  int start = page_no * per;
  if (start >= home_size) start = 0;
  int end = start + per;
  if (end > home_size) end = home_size;
  if (end > start && !mj_refresh_overview(home_indices[start], home_indices[end - 1] - home_indices[start] + 1))
    failed(HOME, A_REFRESH);
}

static void sync_devices(void) {
  if (mj_sync()) {
    page_no = 0;
    rebuild_home();
    change_page(HOME);
    refresh_home();
  } else
    failed(HOME, A_SYNC);
}

static void poll_login(void) {
  if (page != LOGIN || inbox_handle <= 0 || exit_requested) return;
  wipe_login(code_input, sizeof(code_input));
  int n = bobo_auth_inbox_poll(inbox_handle, code_input, sizeof(code_input));
  if (!n) {
    wipe_login(code_input, sizeof(code_input));
    return;
  }
  if (n < 0) {
    login_stopped(inbox_error(n));
    return;
  }
  /* Do not accept a truncated, unterminated or embedded-NUL host result. */
  if (n > BOBO_AUTH_CODE_MAX || code_input[n] || strlen(code_input) != (size_t)n) {
    login_stopped(inbox_error(BOBO_AUTH_ERR_BUFFER));
    return;
  }
  close_inbox(); /* Host code/state gone before exchange; retain only this one input until consumed. */
  loading_shown = false;
  bool ok = mj_login_code(code_input);
  clear_login();
  if (exit_requested) return;
  if (ok)
    sync_devices();
  else
    failed(WELCOME, A_LOGIN);
}

static void back(void) {
  if (init_failed) {
    exit_requested = true;
    return;
  }
  switch (page) {
    case WELCOME:
    case HOME:
      exit_requested = true;
      break;
    case LOGIN:
      change_page(WELCOME);
      break;
    case REGIONS:
      change_page(mj.logged_in ? SETTINGS : WELCOME);
      break;
    case HOMES:
    case DETAIL:
    case SETTINGS:
      change_page(HOME);
      break;
    case CHOICES:
      change_page(DETAIL);
      break;
    case ABOUT:
      change_page(mj.logged_in ? SETTINGS : WELCOME);
      break;
    case MESSAGE:
      change_page(return_page);
      break;
    case CONFIRM:
      change_page(confirm_return);
      break;
  }
}

static void confirm(int action, int arg, const char* text) {
  confirm_return = page;
  pending_action = action;
  pending_arg = arg;
  mj_copy(message, sizeof(message), text);
  change_page(CONFIRM);
}

static void paginate(int delta) {
  int* p = NULL;
  if (page == HOME)
    p = &page_no;
  else if (page == DETAIL)
    p = &prop_page;
  else if (page == CHOICES)
    p = &choice_page;
  else if (page == HOMES)
    p = &homes_page;
  if (p) {
    /* Only permit directions currently offered by the rendered page. */
    bool allowed = false;
    for (int i = 0; i < hit_count; ++i)
      if (hits[i].action == (delta > 0 ? A_NEXT : A_PREV)) allowed = true;
    if (allowed) {
      *p += delta;
      dirty = true;
      if (page == HOME) refresh_home();
    }
  }
}

static void dispatch(int action, int arg) {
  loading_shown = false;
  dirty = true;
  if (action == A_REGION || action == A_LOGOUT || action == A_CLEANUP || action == A_ACCEPT) clear_login();
  switch (action) {
    case A_BACK:
      back();
      break;
    case A_LOGIN:
      start_login(true);
      break;
    case A_MANUAL:
      start_login(false);
      break;
    case A_CODE:
      clear_login(); /* Keyboard owns the screen; never leave a network inbox running behind it. */
      screen_valid = false;
      clean_refresh = true;
      mj_copy(login_notice, sizeof(login_notice), "自动接收已关闭。可重试自动接收，或重新选择手工扫码登录。");
      if (bobo_keyboard("手工输入 code 或完整回跳链接", "", code_input, sizeof(code_input), true)) {
        if (strlen(code_input) >= sizeof(code_input) - 1) {
          clear_login();
          show_message("输入过长，可能已被键盘截断。请重试自动接收，或只输入未截断的 code。", LOGIN, A_CODE);
          break;
        }
        bool ok = mj_login(code_input);
        clear_login();
        if (exit_requested) break;
        if (ok)
          sync_devices();
        else
          failed(LOGIN, A_CODE);
      }
      clear_login();
      break;
    case A_REGIONS:
      change_page(REGIONS);
      break;
    case A_REGION:
      if (arg < 0 || arg >= 6) break;
      if (!strcmp(mj.region, regions[arg])) {
        change_page(mj.logged_in ? SETTINGS : WELCOME);
        break;
      }
      if (mj.logged_in)
        confirm(A_REGION, arg, "切换区域将退出当前账号并清空设备名单。是否继续？");
      else if (mj_set_region(regions[arg]))
        change_page(WELCOME);
      else
        failed(WELCOME, 0);
      break;
    case A_HOMES:
      homes_page = 0;
      change_page(HOMES);
      break;
    case A_HOME:
      if (mj_select_home(arg)) {
        page_no = 0;
        rebuild_home();
        change_page(HOME);
        refresh_home();
      } else
        failed(HOMES, 0);
      break;
    case A_REFRESH:
      if (page == DETAIL) {
        if (!mj_refresh_device()) failed(DETAIL, A_REFRESH);
      } else if (mj.cached)
        sync_devices();
      else
        refresh_home();
      break;
    case A_SETTINGS:
      change_page(SETTINGS);
      break;
    case A_SYNC:
      sync_devices();
      break;
    case A_LOGOUT:
      confirm(A_LOGOUT, 0, "退出登录会清空 token 和设备名单。下次使用需要重新扫码授权。是否继续？");
      break;
    case A_ABOUT:
      change_page(ABOUT);
      break;
    case A_PREV:
      paginate(-1);
      break;
    case A_NEXT:
      paginate(1);
      break;
    case A_DEVICE:
      if (mj_open_device(arg)) {
        prop_page = 0;
        change_page(DETAIL);
      } else {
        failed(HOME, A_DEVICE);
        retry_arg = arg;
      }
      break;
    case A_TOGGLE:
      if (!mj_toggle_device(arg)) failed(HOME, A_REFRESH);
      break;
    case A_BOOL:
      if (arg >= 0 && arg < mj.spec->prop_count && mj.spec->props[arg].valid)
        if (!mj_set_property(arg, !strcmp(mj.spec->props[arg].value, "true") ? "false" : "true"))
          failed(DETAIL, A_REFRESH);
      break;
    case A_MINUS:
    case A_PLUS:
      if (arg >= 0 && arg < mj.spec->prop_count) {
        mj_prop* p = &mj.spec->props[arg];
        if (!p->valid || !p->has_range || p->step <= 0) break;
        char* end;
        double n = strtod(p->value, &end);
        if (end == p->value || *end || !(n >= p->min && n <= p->max)) {
          show_message("当前数值超出规格范围，请先刷新确认。", DETAIL, A_REFRESH);
          break;
        }
        bool wide_integer = !strcmp(p->format, "int64") || !strcmp(p->format, "uint64");
        if (wide_integer && (n < -9007199254740991.0 || n > 9007199254740991.0)) {
          show_message("当前整数超出触摸步进的精确范围，请在米家 App 中操作。", DETAIL, 0);
          break;
        }
        n += action == A_PLUS ? p->step : -p->step;
        if (n < p->min) n = p->min;
        if (n > p->max) n = p->max;
        if (wide_integer && (n < -9007199254740991.0 || n > 9007199254740991.0)) {
          show_message("目标整数超出触摸步进的精确范围，请在米家 App 中操作。", DETAIL, 0);
          break;
        }
        char value[64];
        snprintf(value, sizeof(value), "%.17g", n);
        if (strcmp(value, p->value) && !mj_set_property(arg, value)) failed(DETAIL, A_REFRESH);
      }
      break;
    case A_CHOICES:
      choice_prop = arg;
      choice_page = 0;
      change_page(CHOICES);
      break;
    case A_CHOICE:
      if (arg >= 0 && arg < mj.spec->props[choice_prop].choice_count) {
        if (mj_set_property(choice_prop, mj.spec->props[choice_prop].choices[arg].value))
          change_page(DETAIL);
        else
          failed(DETAIL, A_REFRESH);
      }
      break;
    case A_ACTION:
      if (arg >= 0 && arg < mj.spec->action_count) {
        char prompt[224];
        snprintf(prompt, sizeof(prompt), "确认执行“%s”？", mj.spec->actions[arg].name);
        confirm(A_ACTION, arg, prompt);
      }
      break;
    case A_ACCEPT:
      if (pending_action == A_LOGOUT) {
        if (mj_logout()) {
          home_size = 0;
          qr_ready = false;
          change_page(WELCOME);
        } else
          failed(SETTINGS, 0);
      } else if (pending_action == A_REGION) {
        if (mj_set_region(regions[pending_arg])) {
          home_size = 0;
          qr_ready = false;
          change_page(WELCOME);
        } else
          failed(SETTINGS, 0);
      } else if (pending_action == A_ACTION) {
        change_page(DETAIL);
        if (!mj_run_action(pending_arg)) failed(DETAIL, A_REFRESH);
      }
      break;
    case A_CLEANUP:
      if (mj_logout()) {
        home_size = 0;
        qr_ready = false;
        if (init_failed)
          exit_requested = true;
        else
          change_page(WELCOME);
      } else
        failed(WELCOME, A_CLEANUP);
      break;
    case A_RETRY: {
      int retry = retry_action, saved_arg = retry_arg;
      change_page(return_page);
      dispatch(retry, saved_arg);
      break;
    }
    default:
      break;
  }
}

int app_main(int argc, char* argv[]) {
  (void)argc;
  (void)argv;
  clear_login();
  page = WELCOME;
  dirty = true;
  clean_refresh = true;
  screen_valid = false;
  exit_requested = loading_shown = init_failed = false;
  login_notice[0] = 0;
  if (!mj_init()) {
    init_failed = true;
    show_message(mj.error[0] ? mj.error : "初始化失败，请退出后重试。", WELCOME, mj_cleanup_pending() ? A_CLEANUP : 0);
  } else if (mj.logged_in) {
    change_page(HOME);
    rebuild_home();
    if (!mj.device_count || mj.cached)
      sync_devices();
    else
      refresh_home();
  }
  while (!exit_requested) {
    if (dirty) draw();
    bobo_event_t ev;
    if (!bobo_wait_event(&ev, page == LOGIN && inbox_handle > 0 ? 100 : 60000)) {
      poll_login();
      continue;
    }
    switch (ev.type) {
      case BOBO_EV_EXIT:
        exit_requested = true;
        break;
      case BOBO_EV_REDRAW:
        dirty = true;
        clean_refresh = true;
        screen_valid = false;
        break;
      case BOBO_EV_BUTTON:
        if (ev.button == BOBO_BTN_BACK) {
          back();
          dirty = true;
        } else if (ev.button == BOBO_BTN_DOWN || ev.button == BOBO_BTN_RIGHT)
          paginate(1);
        else if (ev.button == BOBO_BTN_UP || ev.button == BOBO_BTN_LEFT)
          paginate(-1);
        break;
      case BOBO_EV_SWIPE:
        if (ev.dy < 0 || ev.dx < 0)
          paginate(1);
        else if (ev.dy > 0 || ev.dx > 0)
          paginate(-1);
        break;
      case BOBO_EV_TAP:
        for (int i = hit_count - 1; i >= 0; --i) {
          hit h = hits[i];
          if (ev.x >= h.x && ev.x < h.x + h.w && ev.y >= h.y && ev.y < h.y + h.h) {
            dispatch(h.action, h.arg);
            break;
          }
        }
        break;
      default:
        break;
    }
    poll_login();
  }
  clear_login();
  free(qr);
  free(qr_temp);
  qr = qr_temp = NULL;
  mj_free();
  return 0;
}
