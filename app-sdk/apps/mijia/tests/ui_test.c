/* Host-only UI contract test. Synthetic fixtures; never connects to a device. */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/main.c"

mj_context mj;
static int sw, sh, tracing, set_count, action_count, refresh_start, refresh_count_arg;
static char last_value[128];
static bool open_ok = true, sync_ok = true, logout_ok = true, cleanup_pending_mock;
static int last_open_index = -1, sync_count;
static bool drawing, wifi_mock = true, prepare_ok = true, login_ok = true, keyboard_ok, exit_on_zero;
static uint32_t caps_mock =
    BOBO_CAP_HTTP_LOG_PRIVACY | BOBO_CAP_MCP_LOG_PRIVACY | BOBO_CAP_AUTH_INBOX | BOBO_CAP_RANDOM_BYTES;
static int open_result = 7, live_handle, open_count, close_count, poll_count, raw_login_count, manual_login_count;
static int poll_result, poll_mode, event_script, event_step;
static const char* redirect_mock = MJ_REDIRECT;
static const char* keyboard_value = "FAKE_MANUAL";
static const char* received_code = "FAKE_AUTO";
static void outside_frame(void) { assert(!drawing); }
static bool zeroed(const void* p, size_t n) {
  const unsigned char* s = p;
  for (size_t i = 0; i < n; ++i)
    if (s[i]) return false;
  return true;
}
static int scale(int n) { return sw > 600 ? n * 5 / 4 : n; }
static void bounds(int x, int y, int w, int h) {
  if (!(x >= 0 && y >= 0 && w >= 0 && h >= 0 && x + w <= sw && y + h <= sh)) {
    fprintf(stderr, "out of bounds page=%d screen=%dx%d rect=%d,%d,%d,%d\n", page, sw, sh, x, y, w, h);
    abort();
  }
}
static void op(const char* kind, int x, int y, int w, int h, int a, int b) {
  bounds(x, y, w, h);
  if (tracing)
    printf("{\"op\":\"%s\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"a\":%d,\"b\":%d}\n", kind, x, y, w, h, a, b);
}
int bobo_screen_width(void) { return sw; }
int bobo_screen_height(void) { return sh; }
void bobo_clear(void) {
  drawing = true;
  if (tracing) puts("{\"op\":\"clear\"}");
}
void bobo_fill_rect(int x, int y, int w, int h, bool black) { op("fill", x, y, w, h, black, 0); }
void bobo_draw_rect(int x, int y, int w, int h, int lw, bool black) { op("rect", x, y, w, h, lw, black); }
void bobo_fill_round_rect(int x, int y, int w, int h, int r, bool black) { op("roundfill", x, y, w, h, r, black); }
void bobo_draw_round_rect(int x, int y, int w, int h, int lw, int r, bool black) {
  (void)lw;
  op("round", x, y, w, h, r, black);
}
void bobo_draw_line(int x1, int y1, int x2, int y2, int lw, bool black) {
  op("line", x1, y1, x2 - x1, y2 - y1, lw, black);
}
void bobo_draw_bitmap(const uint8_t* b, int w, int h, int x, int y, bool black) {
  (void)b;
  op("bitmap", x, y, w, h, black, 0);
}
int bobo_line_height(int font) { return scale(font == BOBO_FONT_SMALL ? 25 : font == BOBO_FONT_BODY ? 32 : 38); }
int bobo_text_width(int font, const char* s, bool bold) {
  (void)bold;
  int n = 0, base = font == BOBO_FONT_SMALL ? 23 : font == BOBO_FONT_BODY ? 29 : 35;
  for (const unsigned char* p = (const unsigned char*)s; *p; ++p)
    if ((*p & 0xc0) != 0x80) n += *p < 128 ? scale(base / 2) : scale(base);
  return n;
}
void bobo_draw_text(int font, int x, int y, const char* s, bool black, bool bold) {
  bounds(x, y, bobo_text_width(font, s, bold), bobo_line_height(font));
  char escaped[2048];
  mj_json_escape(s, escaped, sizeof(escaped));
  if (tracing)
    printf("{\"op\":\"text\",\"font\":%d,\"x\":%d,\"y\":%d,\"black\":%d,\"bold\":%d,\"text\":\"%s\"}\n", font, x, y,
           black, bold, escaped);
}
int bobo_draw_header(const char* s) {
  bobo_draw_text(BOBO_FONT_TITLE, scale(55), scale(52), s, true, true);
  bobo_draw_line(scale(24), scale(98), sw - scale(24), scale(98), 1, true);
  return scale(112);
}
void bobo_refresh(int mode) {
  (void)mode;
  assert(drawing);
  drawing = false;
}
bool bobo_wait_event(bobo_event_t* e, uint32_t timeout) {
  outside_frame();
  if (!timeout && exit_on_zero) {
    exit_on_zero = false;
    memset(e, 0, sizeof(*e));
    e->type = BOBO_EV_EXIT;
    return true;
  }
  if (!event_script || !timeout) return false;
  memset(e, 0, sizeof(*e));
  ++event_step;
  assert(event_step <= 6);
  if (event_step == 1) {
    assert(page == WELCOME && timeout == 60000);
    for (int i = 0; i < hit_count; ++i)
      if (hits[i].action == A_LOGIN) {
        e->type = BOBO_EV_TAP;
        e->x = hits[i].x + 2;
        e->y = hits[i].y + 2;
        return true;
      }
    assert(false);
  }
  if (event_script == 1 && event_step <= 3) {
    assert(page == LOGIN && inbox_handle > 0 && timeout == 100);
    poll_result = event_step == 3 ? (int)strlen(received_code) : 0;
    return false; /* Real main-loop timeout, no confirm button or manual entry. */
  }
  e->type = BOBO_EV_EXIT;
  return true;
}
bool bobo_keyboard(const char* t, const char* i, char* o, size_t n, bool p) {
  (void)t;
  (void)i;
  outside_frame();
  assert(p && n == BOBO_AUTH_CODE_MAX + 1);
  assert(!live_handle && !inbox_handle && zeroed(mj.oauth_state, sizeof(mj.oauth_state)));
  if (keyboard_ok) mj_copy(o, n, keyboard_value);
  return keyboard_ok;
}
uint32_t bobo_millis(void) { return 123456789; }
void bobo_delay(uint32_t ms) { (void)ms; }
void bobo_log(const char* fmt, ...) { (void)fmt; }
int bobo_battery_percent(void) { return 80; }
bool bobo_wifi_connected(void) {
  outside_frame();
  return wifi_mock;
}
uint32_t bobo_capabilities(void) {
  outside_frame();
  return caps_mock;
}
int bobo_auth_inbox_open(const char* state, char* out, size_t cap) {
  outside_frame();
  assert(!live_handle && strlen(state) == 40 && !strcmp(state, mj.oauth_state));
  ++open_count;
  if (!wifi_mock) return BOBO_AUTH_ERR_NETWORK;
  if (open_result <= 0) return open_result;
  mj_copy(out, cap, redirect_mock);
  live_handle = open_result;
  return open_result;
}
int bobo_auth_inbox_poll(int handle, char* out, size_t cap) {
  outside_frame();
  assert(handle > 0 && handle == live_handle && page == LOGIN);
  assert(cap == BOBO_AUTH_CODE_MAX + 1 && zeroed(out, cap));
  ++poll_count;
  if (poll_mode == 1)
    memset(out, 'x', cap); /* Missing terminator. */
  else if (poll_mode == 2) {
    out[0] = 'x';
    out[1] = 0;
  } else
    mj_copy(out, cap, received_code);
  return poll_result; /* Deliberately redelivers on repeated poll: app must disarm. */
}
void bobo_auth_inbox_close(int handle) {
  outside_frame();
  assert(handle > 0 && handle == live_handle);
  ++close_count;
  live_handle = 0;
}

const char* mj_region_name(const char* r) {
  if (!strcmp(r, "cn")) return "中国大陆";
  if (!strcmp(r, "de")) return "欧洲";
  if (!strcmp(r, "i2")) return "印度";
  if (!strcmp(r, "ru")) return "俄罗斯";
  if (!strcmp(r, "sg")) return "新加坡";
  return "美国";
}
bool mj_init(void) { return true; }
void mj_free(void) {}
bool mj_set_region(const char* r) {
  outside_frame();
  assert(!live_handle && !inbox_handle);
  mj_copy(mj.region, sizeof(mj.region), r);
  mj.logged_in = false;
  return true;
}
bool mj_prepare_login(char* out, size_t cap) {
  outside_frame();
  assert(!live_handle && !inbox_handle);
  if (!prepare_ok) {
    mj_copy(mj.error, sizeof(mj.error), "请升级固件后重试。");
    return false;
  }
  mj_copy(mj.oauth_state, sizeof(mj.oauth_state), "0000000000000000000000000000000000000000");
  mj_copy(out, cap,
          "https://account.xiaomi.com/oauth2/"
          "authorize?redirect_uri=http%3A%2F%2Fhomeassistant.local%3A8123&client_id=2882303761520251711&response_type="
          "code&device_id=ha.00000000-0000-4000-8000-000000000000&state=0000000000000000000000000000000000000000&skip_"
          "confirm=false");
  return true;
}
bool mj_login(const char* s) {
  outside_frame();
  assert(!live_handle && !inbox_handle && !strcmp(s, keyboard_value));
  ++manual_login_count;
  mj.logged_in = login_ok;
  return login_ok;
}
bool mj_login_code(const char* s) {
  outside_frame();
  assert(!live_handle && !inbox_handle && !strcmp(s, received_code));
  assert(zeroed(mj.oauth_state, sizeof(mj.oauth_state)) && zeroed(login_url, sizeof(login_url)));
  assert(!qr_ready && zeroed(qr, qrcodegen_BUFFER_LEN_FOR_VERSION(16)));
  ++raw_login_count;
  mj.logged_in = login_ok;
  if (!login_ok) mj_copy(mj.error, sizeof(mj.error), "授权码交换失败，请重试。");
  return login_ok;
}
bool mj_logout(void) {
  mj.logged_in = false;
  cleanup_pending_mock = !logout_ok;
  if (!logout_ok) mj_copy(mj.error, sizeof(mj.error), "退出状态未清理完成，勿继续 AI 控制。");
  return logout_ok;
}
bool mj_cleanup_pending(void) { return cleanup_pending_mock; }
bool mj_sync(void) {
  outside_frame();
  ++sync_count;
  if (!sync_ok)
    mj.logged_in = false;
  else
    mj.cached = false;
  return sync_ok;
}
bool mj_select_home(int i) {
  mj_copy(mj.home_id, sizeof(mj.home_id), mj.homes[i].id);
  return true;
}
bool mj_open_device(int i) {
  last_open_index = i;
  if (open_ok) mj.selected_device = i;
  return open_ok;
}
bool mj_refresh_device(void) { return true; }
bool mj_refresh_overview(int start, int count) {
  refresh_start = start;
  refresh_count_arg = count;
  return true;
}
bool mj_set_property(int i, const char* value) {
  ++set_count;
  mj_copy(last_value, sizeof(last_value), value);
  mj_copy(mj.spec->props[i].value, sizeof(mj.spec->props[i].value), value);
  mj.spec->props[i].valid = true;
  return true;
}
bool mj_run_action(int i) {
  (void)i;
  ++action_count;
  return true;
}
bool mj_toggle_device(int i) {
  (void)i;
  return true;
}
void mj_build_device_table(void) {}

static void fixture(void) {
  memset(&mj, 0, sizeof(mj));
  mj.homes = calloc(MJ_MAX_HOMES, sizeof(mj_home));
  mj.devices = calloc(MJ_MAX_DEVICES, sizeof(mj_device));
  mj.spec = calloc(1, sizeof(mj_spec));
  assert(mj.homes && mj.devices && mj.spec);
  mj.home_count = 12;
  mj.device_count = 24;
  mj.selected_device = 0;
  mj.logged_in = true;
  mj_copy(mj.region, sizeof(mj.region), "cn");
  mj_copy(mj.home_id, sizeof(mj.home_id), "fixture-home-0");
  mj_copy(mj.nickname, sizeof(mj.nickname), "测试账号（合成数据）");
  for (int i = 0; i < mj.home_count; ++i) {
    snprintf(mj.homes[i].id, sizeof(mj.homes[i].id), "fixture-home-%d", i);
    snprintf(mj.homes[i].name, sizeof(mj.homes[i].name), "测试家庭 %d", i + 1);
  }
  for (int i = 0; i < mj.device_count; ++i) {
    mj_device* d = &mj.devices[i];
    snprintf(d->did, sizeof(d->did), "fixture-device-%d", i);
    mj_copy(d->home_id, sizeof(d->home_id), mj.home_id);
    snprintf(d->name, sizeof(d->name), "客厅很长很长的落地灯 %d", i + 1);
    mj_copy(d->room, sizeof(d->room), i < 8 ? "客厅" : i < 16 ? "卧室" : "阳台");
    mj_copy(d->summary, sizeof(d->summary), i % 2 ? "关" : "开");
    d->online = i % 4 != 3;
    d->main_valid = d->main_bool = true;
    d->main_on = i % 2 == 0;
  }
  mj.spec->prop_count = 8;
  mj.spec->action_count = 2;
  for (int i = 0; i < 8; ++i) {
    mj_prop* p = &mj.spec->props[i];
    p->siid = 2;
    p->piid = i + 1;
    p->readable = true;
    p->valid = true;
    mj_copy(p->name, sizeof(p->name), "测试属性");
    mj_copy(p->value, sizeof(p->value), "23.5");
  }
  mj_prop* p = &mj.spec->props[0];
  p->is_bool = true;
  p->writable = true;
  mj_copy(p->name, sizeof(p->name), "开关");
  mj_copy(p->value, sizeof(p->value), "true");
  p = &mj.spec->props[1];
  p->numeric = p->has_range = p->writable = true;
  p->min = 16;
  p->max = 30;
  p->step = 0.5;
  mj_copy(p->name, sizeof(p->name), "目标温度");
  mj_copy(p->unit, sizeof(p->unit), "℃");
  p = &mj.spec->props[2];
  p->writable = true;
  p->choice_count = 16;
  mj_copy(p->name, sizeof(p->name), "模式");
  mj_copy(p->value, sizeof(p->value), "0");
  for (int i = 0; i < 16; ++i) {
    snprintf(p->choices[i].value, sizeof(p->choices[i].value), "%d", i);
    snprintf(p->choices[i].label, sizeof(p->choices[i].label), "舒适模式 %d", i + 1);
  }
  mj_copy(mj.spec->props[3].name, sizeof(mj.spec->props[3].name), "非常长的传感器属性名称测试");
  mj_copy(mj.spec->actions[0].name, sizeof(mj.spec->actions[0].name), "停止窗帘");
  mj_copy(mj.spec->actions[1].name, sizeof(mj.spec->actions[1].name), "带参数的操作");
  mj.spec->actions[1].input_count = 1;
  rebuild_home();
  page_no = prop_page = choice_page = homes_page = 0;
  choice_prop = 2;
  qr_ready = false;
  assert(prepare_qr());
}

static void capture(enum page p, const char* name) {
  change_page(p);
  tracing = 1;
  printf("{\"op\":\"begin\",\"name\":\"%s\",\"width\":%d,\"height\":%d}\n", name, sw, sh);
  draw();
  for (int i = 0; i < hit_count; ++i) {
    hit* h = &hits[i];
    bounds(h->x, h->y, h->w, h->h);
    assert(h->h >= scale(48));
    for (int j = 0; j < i; ++j) {
      hit* o = &hits[j];
      assert(h->x + h->w <= o->x || o->x + o->w <= h->x || h->y + h->h <= o->y || o->y + o->h <= h->y);
    }
  }
  puts("{\"op\":\"end\"}");
  tracing = 0;
}

static void assert_login_cleared(void) {
  assert(!live_handle && !inbox_handle && !qr_ready);
  assert(zeroed(code_input, sizeof(code_input)) && zeroed(login_url, sizeof(login_url)));
  assert(zeroed(mj.oauth_state, sizeof(mj.oauth_state)));
  assert(!qr || zeroed(qr, qrcodegen_BUFFER_LEN_FOR_VERSION(16)));
  assert(!qr_temp || zeroed(qr_temp, qrcodegen_BUFFER_LEN_FOR_VERSION(16)));
}
static void assert_conflict_notice(void) {
  assert(
      !strcmp(login_notice, "自动接收未就绪：名称冲突或端口暂被占用。刚完成回跳时请等约两分钟再试，或选择手工登录。"));
}
static void test_inbox(void) {
  clear_login();
  mj.logged_in = false;
  page = WELCOME;
  int logins = raw_login_count, manual = manual_login_count, syncs = sync_count;
  dispatch(A_LOGIN, 0);
  assert(page == LOGIN && inbox_handle > 0 && qr_ready);
  int closes = close_count, polls = poll_count;
  poll_result = 0;
  poll_login();
  assert(poll_count == polls + 1 && close_count == closes && raw_login_count == logins);
  assert(zeroed(code_input, sizeof(code_input))); /* Host may write even on a waiting/error result. */
  poll_result = (int)strlen(received_code);
  poll_login();
  assert(page == HOME && raw_login_count == logins + 1 && sync_count == syncs + 1 && close_count == closes + 1);
  assert_login_cleared();
  polls = poll_count;
  for (int i = 0; i < 4; ++i) poll_login();
  assert(poll_count == polls && raw_login_count == logins + 1 && manual_login_count == manual);

  char longest[BOBO_AUTH_CODE_MAX + 1];
  memset(longest, 'x', sizeof(longest) - 1);
  longest[sizeof(longest) - 1] = 0;
  received_code = longest;
  dispatch(A_LOGIN, 0);
  poll_result = BOBO_AUTH_CODE_MAX;
  poll_login();
  assert(raw_login_count == logins + 2 && page == HOME);
  assert_login_cleared();
  received_code = "FAKE_AUTO";

  logins = raw_login_count;
  const int errors[] = {BOBO_AUTH_ERR_INVALID,  BOBO_AUTH_ERR_NETWORK,  BOBO_AUTH_ERR_BUSY,
                        BOBO_AUTH_ERR_CONFLICT, BOBO_AUTH_ERR_EXPIRED,  BOBO_AUTH_ERR_DENIED,
                        BOBO_AUTH_ERR_BUFFER,   BOBO_AUTH_ERR_INTERNAL, -9876};
  for (unsigned i = 0; i < sizeof(errors) / sizeof(errors[0]); ++i) {
    dispatch(A_LOGIN, 0);
    closes = close_count;
    poll_result = errors[i];
    poll_login();
    assert(page == LOGIN && raw_login_count == logins && close_count == closes + 1);
    assert(login_notice[0] && !strstr(login_notice, "FAKE"));
    if (errors[i] == BOBO_AUTH_ERR_CONFLICT) assert_conflict_notice();
    assert_login_cleared();
    char name[40];
    snprintf(name, sizeof(name), "login-poll-error-%u", i);
    capture(LOGIN, name);
    polls = poll_count;
    poll_login();
    assert(polls == poll_count);
  }
  for (int mode = 0; mode < 3; ++mode) {
    dispatch(A_LOGIN, 0);
    poll_mode = mode;
    poll_result = mode == 0 ? BOBO_AUTH_CODE_MAX + 1 : mode == 1 ? BOBO_AUTH_CODE_MAX : 8;
    poll_login();
    assert(raw_login_count == logins && page == LOGIN);
    assert_login_cleared();
  }
  poll_mode = poll_result = 0;
  for (unsigned i = 0; i < sizeof(errors) / sizeof(errors[0]); ++i) {
    open_result = errors[i];
    dispatch(A_LOGIN, 0);
    assert(page == LOGIN && raw_login_count == logins && login_notice[0]);
    if (errors[i] == BOBO_AUTH_ERR_CONFLICT) assert_conflict_notice();
    assert_login_cleared();
  }
  open_result = 0;
  dispatch(A_LOGIN, 0);
  assert(page == LOGIN);
  assert_login_cleared();
  open_result = 7;
  const char* redirects[] = {MJ_REDIRECT "/", MJ_REDIRECT ".evil", "https://homeassistant.local:8123", ""};
  for (unsigned i = 0; i < sizeof(redirects) / sizeof(redirects[0]); ++i) {
    redirect_mock = redirects[i];
    closes = close_count;
    dispatch(A_LOGIN, 0);
    assert(page == LOGIN && close_count == closes + 1 && raw_login_count == logins);
    assert_login_cleared();
  }
  redirect_mock = MJ_REDIRECT;
  wifi_mock = false;
  dispatch(A_LOGIN, 0);
  assert(page == LOGIN && strstr(login_notice, "Wi-Fi"));
  assert_login_cleared();
  wifi_mock = true;
  int opens = open_count;
  caps_mock &= ~BOBO_CAP_AUTH_INBOX;
  dispatch(A_LOGIN, 0);
  assert(page == LOGIN && open_count == opens && strstr(login_notice, "升级固件"));
  assert_login_cleared();
  capture(LOGIN, "login-no-inbox");
  dispatch(A_MANUAL, 0);
  assert(page == LOGIN && qr_ready && !inbox_handle && open_count == opens);
  assert(strstr(login_notice, "不会自动接收"));
  capture(LOGIN, "login-manual");
  caps_mock |= BOBO_CAP_AUTH_INBOX;
  dispatch(A_CODE, 0); /* Cancel keyboard after closing manual QR. */
  assert_login_cleared();

  const int actions[] = {A_BACK, A_REGIONS, A_ABOUT, A_REGION, A_LOGIN, A_MANUAL, A_CODE, A_LOGOUT};
  for (unsigned i = 0; i < sizeof(actions) / sizeof(actions[0]); ++i) {
    mj.logged_in = false;
    dispatch(A_LOGIN, 0);
    closes = close_count;
    dispatch(actions[i], actions[i] == A_REGION ? 1 : 0);
    assert(close_count == closes + 1 && raw_login_count == logins);
    if (actions[i] == A_LOGIN)
      assert(inbox_handle > 0);
    else
      assert(!live_handle && !inbox_handle);
    clear_login();
    assert_login_cleared();
  }
  keyboard_ok = true;
  keyboard_value = longest;
  dispatch(A_LOGIN, 0);
  dispatch(A_CODE, 0);
  assert(page == MESSAGE && strstr(message, "截断") && manual_login_count == manual);
  assert_login_cleared();
  keyboard_value = "FAKE_MANUAL";
  dispatch(A_LOGIN, 0);
  dispatch(A_CODE, 0);
  assert(page == HOME && manual_login_count == manual + 1);
  assert_login_cleared();
  keyboard_ok = false;
  login_ok = false;
  dispatch(A_LOGIN, 0);
  poll_result = (int)strlen(received_code);
  poll_login();
  assert(page == MESSAGE && retry_action == A_LOGIN && raw_login_count == logins + 1);
  assert_login_cleared();
  closes = close_count;
  dispatch(A_RETRY, 0);
  assert(page == LOGIN && live_handle && close_count == closes);
  clear_login();
  login_ok = true;
  prepare_ok = false;
  opens = open_count;
  dispatch(A_LOGIN, 0);
  assert(page == MESSAGE && open_count == opens && strstr(message, "升级固件"));
  assert_login_cleared();
  prepare_ok = true;

  dispatch(A_LOGIN, 0);
  closes = close_count;
  exit_on_zero = true;
  assert(mj_cancelled());
  assert(close_count == closes + 1);
  assert_login_cleared();
  exit_requested = false;

  /* Drive the actual app_main timeout/EXIT loop, with no confirmation events. */
  for (int script = 1; script <= 2; ++script) {
    mj.logged_in = false;
    poll_result = event_step = 0;
    event_script = script;
    logins = raw_login_count;
    closes = close_count;
    assert(app_main(0, NULL) == 0);
    assert(raw_login_count == logins + (script == 1 ? 1 : 0));
    assert(close_count == closes + 1 && !qr && !qr_temp);
    assert_login_cleared();
  }
  event_script = event_step = 0;
  exit_requested = false;
  mj.logged_in = true;
}

static void test_choice_labels(void) {
  mj_prop* p = calloc(1, sizeof(*p));
  assert(p);
  p->valid = true;
  p->choice_count = 1;
  mj_copy(p->value, sizeof(p->value), "\"auto\"");
  mj_copy(p->choices[0].value, sizeof(p->choices[0].value), "\"\\u0061uto\"");
  mj_copy(p->choices[0].label, sizeof(p->choices[0].label), "自动");
  char label[128];
  prop_value(p, label, sizeof(label));
  assert(choice_matches(p, 0) && !strcmp(label, "自动"));
  mj_copy(p->value, sizeof(p->value), "\"manual\"");
  assert(!choice_matches(p, 0));
  free(p);
}

static void test_cleanup(void) {
  page = SETTINGS;
  logout_ok = false;
  dispatch(A_LOGOUT, 0);
  dispatch(A_ACCEPT, 0);
  assert(page == MESSAGE && !mj.logged_in && retry_action == A_CLEANUP);
  assert(strstr(message, "勿继续 AI 控制"));
  dispatch(A_RETRY, 0);
  assert(page == MESSAGE && retry_action == A_CLEANUP && mj_cleanup_pending());
  logout_ok = true;
  dispatch(A_RETRY, 0);
  assert(page == WELCOME && !mj_cleanup_pending() && home_size == 0);
  cleanup_pending_mock = true;
  init_failed = true;
  exit_requested = false;
  failed(WELCOME, 0);
  dispatch(A_RETRY, 0);
  assert(exit_requested && !mj_cleanup_pending());
  init_failed = false;
  exit_requested = false;
}

static void test_cached(void) {
  mj.cached = true;
  capture(HOME, "cached-home");
  for (int i = 0; i < hit_count; ++i) assert(hits[i].action != A_TOGGLE);
  capture(DETAIL, "cached-detail");
  for (int i = 0; i < hit_count; ++i) {
    int action = hits[i].action;
    assert(action != A_BOOL && action != A_MINUS && action != A_PLUS && action != A_CHOICES && action != A_ACTION);
  }
  page = HOME;
  int before = sync_count;
  dispatch(A_REFRESH, 0);
  assert(sync_count == before + 1 && !mj.cached && page == HOME);
}

static void test_actions(void) {
  page = HOME;
  page_no = 0;
  draw();
  refresh_home();
  int per = rows(content_top + scale(78), scale(108));
  assert(refresh_start == 0 && refresh_count_arg == per);
  dispatch(A_NEXT, 0);
  assert(page_no == 1 && refresh_start == per);
  draw();
  dispatch(A_PREV, 0);
  assert(page_no == 0);
  page = DETAIL;
  dispatch(A_PLUS, 1);
  assert(!strcmp(last_value, "24"));
  dispatch(A_MINUS, 1);
  assert(!strcmp(last_value, "23.5"));
  dispatch(A_BOOL, 0);
  assert(!strcmp(last_value, "false"));
  dispatch(A_CHOICES, 2);
  assert(page == CHOICES);
  dispatch(A_CHOICE, 5);
  assert(page == DETAIL && !strcmp(last_value, "5"));
  int before = action_count;
  dispatch(A_ACTION, 0);
  assert(page == CONFIRM && action_count == before);
  dispatch(A_BACK, 0);
  assert(page == DETAIL && action_count == before);
  dispatch(A_ACTION, 0);
  dispatch(A_ACCEPT, 0);
  assert(action_count == before + 1);
  page = SETTINGS;
  dispatch(A_LOGOUT, 0);
  assert(mj.logged_in && page == CONFIRM);
  dispatch(A_BACK, 0);
  assert(mj.logged_in && page == SETTINGS);
  assert(set_count >= 4);
  page = HOME;
  open_ok = false;
  dispatch(A_DEVICE, 7);
  assert(page == MESSAGE && retry_action == A_DEVICE && retry_arg == 7);
  open_ok = true;
  dispatch(A_RETRY, 0);
  assert(page == DETAIL && last_open_index == 7);
  mj.selected_device = 0;
  page = SETTINGS;
  sync_ok = false;
  dispatch(A_SYNC, 0);
  assert(page == MESSAGE && !mj.logged_in && retry_action == A_LOGIN);
  dispatch(A_RETRY, 0);
  assert(page == LOGIN);
  sync_ok = true;
  mj.logged_in = true;
  page = DETAIL;
  int calls = set_count;
  mj_copy(mj.spec->props[1].value, sizeof(mj.spec->props[1].value), "1e309");
  dispatch(A_PLUS, 1);
  assert(page == MESSAGE && set_count == calls);
  mj_prop* numeric = &mj.spec->props[1];
  numeric->min = 0;
  numeric->max = 4294967295.0;
  numeric->step = 1;
  mj_copy(numeric->format, sizeof(numeric->format), "uint32");
  mj_copy(numeric->value, sizeof(numeric->value), "1234567890");
  page = DETAIL;
  dispatch(A_PLUS, 1);
  assert(!strcmp(last_value, "1234567891"));
  numeric->max = 18446744073709551615.0;
  mj_copy(numeric->format, sizeof(numeric->format), "uint64");
  mj_copy(numeric->value, sizeof(numeric->value), "9007199254740992");
  calls = set_count;
  dispatch(A_PLUS, 1);
  assert(page == MESSAGE && set_count == calls);
  mj_copy(numeric->value, sizeof(numeric->value), "9007199254740991");
  page = DETAIL;
  dispatch(A_PLUS, 1);
  assert(page == MESSAGE && set_count == calls);
  init_failed = true;
  exit_requested = false;
  back();
  assert(exit_requested);
  init_failed = false;
  exit_requested = false;
}

int main(void) {
  for (int target = 0; target < 2; ++target) {
    sw = target ? 684 : 480;
    sh = target ? 1216 : 800;
    fixture();
    capture(WELCOME, "welcome");
    capture(REGIONS, "regions");
    dispatch(A_LOGIN, 0);
    capture(LOGIN, "login");
    capture(HOME, "home");
    capture(HOMES, "homes");
    capture(DETAIL, "detail");
    prop_page = 1;
    capture(DETAIL, "detail-next");
    prop_page = 0;
    capture(CHOICES, "choices");
    capture(SETTINGS, "settings");
    capture(ABOUT, "about");
    mj_copy(message, sizeof(message), "网络未连接，请检查 Wi-Fi 后点击重试。现有设备名单仍可浏览，状态可能已过期。");
    retry_action = A_REFRESH;
    capture(MESSAGE, "error");
    mj_copy(message, sizeof(message), "退出登录会清空 token 和设备名单。下次使用需要重新扫码授权。是否继续？");
    capture(CONFIRM, "confirm");
    int saved = home_size;
    home_size = 0;
    capture(HOME, "empty");
    home_size = saved;
    test_choice_labels();
    test_cached();
    test_actions();
    test_cleanup();
    test_inbox();
    clear_login();
    free(mj.homes);
    free(mj.devices);
    free(mj.spec);
    free(qr);
    free(qr_temp);
    qr = qr_temp = NULL;
  }
  fprintf(stderr, "UI bounds, touch targets, pagination and control contracts: PASS (480x800, 684x1216)\n");
  return 0;
}
