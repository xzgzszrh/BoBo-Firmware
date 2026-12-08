/* Synthetic, host-only tests. No hardware, credentials or network.
 * From this app directory, create dist/cloud-fixes/tmp and set TMPDIR there.
 * gcc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined \
 *   -DMJ_TEST_SAFE_CAPABILITIES=1 -I../../include tests/cloud_test.c \
 *   src/json.c src/util.c src/third_party/jsmn/jsmn.c -o dist/cloud-fixes/cloud-mock
 * Omit MJ_TEST_SAFE_CAPABILITIES for the default-gate/zero-HTTP regression.
 * Includes cloud.c to exercise private parsers and corruption handling.
 */
#include "../src/cloud.c"

#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef MJ_TEST_SAFE_CAPABILITIES
#define MJ_TEST_SAFE_CAPABILITIES 0
#endif
#define SAFE_CAPS (BOBO_CAP_HTTP_LOG_PRIVACY | BOBO_CAP_MCP_LOG_PRIVACY | BOBO_CAP_AUTH_INBOX | BOBO_CAP_RANDOM_BYTES)
static uint32_t mock_capabilities = MJ_TEST_SAFE_CAPABILITIES ? SAFE_CAPS : 0;
static bool random_ok = true;
static int random_calls, token_calls;
static int checks, failures, calls, writes, progress_calls, spec_calls, log_calls;
static bool cancelled, wifi = true, fail_write, corrupt_file, spec_fail;
static int fail_save_at, save_calls, cancel_after_http;
static const char *fail_state_key, *fail_file_name;
static int fail_state_remaining, fail_file_remaining;
static bool fail_clear_only, fail_value_one_only, multi_switch, guard_sync_ram, cancel_cache_write;
static bool fail_state_after_write, fail_file_partial;
static size_t response_override;
static char state[16][4200];
static const char* keys[16] = {"access_token", "refresh_token", "devices",        "cache_id", "nickname",
                               "home_id",      "expires_at",    "expires_in",     "region",   "api_host",
                               "device_id",    "sync_ready",    "cleanup_pending"};
typedef struct {
  unsigned char* data;
  size_t len;
} disk_file;
static disk_file disk[2];
typedef struct {
  const char *path, *response, *contains;
  int status;
} reply;
static reply queue[512];
static int nq, qi;
static char last_body[100000], last_url[43000];
static const char urn[] = "urn:miot-spec-v2:device:light:0000A001:fixture:1";

#define CHECK(x)                                           \
  do {                                                     \
    ++checks;                                              \
    if (!(x)) {                                            \
      ++failures;                                          \
      fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); \
    }                                                      \
  } while (0)
static int key_id(const char* s) {
  for (int i = 0; i < 13; ++i)
    if (!strcmp(s, keys[i])) return i;
  CHECK(false);
  return 15;
}
int bobo_state_get(const char* key, char* out, size_t cap) {
  const char* s = state[key_id(key)];
  size_t n = strlen(s);
  if (!n) {
    if (cap) out[0] = 0;
    return -1;
  }
  if (cap) {
    size_t k = n < cap - 1 ? n : cap - 1;
    memcpy(out, s, k);
    out[k] = 0;
  }
  return (int)n;
}
bool bobo_state_set(const char* key, const char* value) {
  CHECK(progress_calls > 0);
  ++save_calls;
  if (guard_sync_ram)
    CHECK(mj.selected_device == 0 && !strcmp(mj.devices[0].did, "fixture-device") && !strcmp(mj.home_id, "home-1"));
  bool injected = fail_save_at && save_calls == fail_save_at;
  if (fail_state_key && !strcmp(key, fail_state_key) && fail_state_remaining && (!fail_clear_only || !value[0]) &&
      (!fail_value_one_only || !strcmp(value, "1"))) {
    if (fail_state_remaining > 0) --fail_state_remaining;
    injected = true;
  }
  if (injected && !fail_state_after_write) return false;
  CHECK(strlen(value) < sizeof(state[0]));
  if (strlen(value) >= sizeof(state[0])) return false;
  strcpy(state[key_id(key)], value);
  return !injected;
}
int bobo_file_read(const char* name, void* buf, size_t cap) {
  CHECK(progress_calls > 0);
  int i = !strcmp(name, CACHE_FILE) ? 0 : 1;
  if (!disk[i].data) return -1;
  size_t n = disk[i].len < cap ? disk[i].len : cap;
  memcpy(buf, disk[i].data, n);
  return (int)n;
}
bool bobo_file_write(const char* name, const void* buf, size_t len) {
  CHECK(progress_calls > 0);
  ++writes;
  if (fail_write) return false;
  if (guard_sync_ram)
    CHECK(mj.selected_device == 0 && !strcmp(mj.devices[0].did, "fixture-device") && !strcmp(mj.home_id, "home-1"));
  bool injected = fail_file_name && !strcmp(name, fail_file_name) && fail_file_remaining;
  if (injected) {
    if (fail_file_remaining > 0) --fail_file_remaining;
    if (!fail_file_partial) return false;
    len /= 2;
  }
  int i = !strcmp(name, CACHE_FILE) ? 0 : 1;
  free(disk[i].data);
  disk[i].data = malloc(len + 1);
  disk[i].len = len;
  CHECK(disk[i].data != NULL);
  if (!disk[i].data) return false;
  memcpy(disk[i].data, buf, len);
  if (corrupt_file && len) disk[i].data[len - 1] ^= 1;
  if (cancel_cache_write && len && !strcmp(name, CACHE_FILE)) {
    cancelled = true;
    cancel_cache_write = false;
  }
  return !injected;
}
void bobo_mcp_refresh(void) {}
uint32_t bobo_millis(void) { return 123456789u; }
void mj_progress(const char* s) {
  CHECK(s && *s);
  ++progress_calls;
}
bool mj_cancelled(void) { return cancelled; }
bool bobo_wifi_connected(void) { return wifi; }
uint32_t bobo_capabilities(void) { return mock_capabilities; }
bool bobo_random_bytes(void* out, size_t size) {
  CHECK(wifi && (mock_capabilities & BOBO_CAP_RANDOM_BYTES));
  CHECK(size == 16 && progress_calls > 0);
  ++random_calls;
  unsigned char* bytes = out;
  for (size_t i = 0; i < size; ++i) bytes[i] = random_ok ? (unsigned char)i : 0;
  return random_ok && wifi;
}
void bobo_log(const char* fmt, ...) {
  char text[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(text, sizeof(text), fmt, ap);
  va_end(ap);
  CHECK(!strchr(text, '?') && !strstr(text, "FAKE") && !strstr(text, "fixture-device"));
  CHECK(!strcmp(fmt, "cloud HTTP %d %lu ms"));
  CHECK(!strstr(text, "ha.") && (!mj.oauth_state[0] || !strstr(text, mj.oauth_state)));
  ++log_calls;
}
int bobo_http(const char* method, const char* url, const bobo_header_t* headers, size_t nh, const char* body,
              size_t body_len, char* out, size_t cap, size_t* len) {
  CHECK(progress_calls > 0);
  CHECK(wifi);
  CHECK(!cancelled);
  ++calls;
  CHECK((mock_capabilities & (BOBO_CAP_HTTP_LOG_PRIVACY | BOBO_CAP_MCP_LOG_PRIVACY)) ==
        (BOBO_CAP_HTTP_LOG_PRIVACY | BOBO_CAP_MCP_LOG_PRIVACY));
  if (strstr(url, "/ha/oauth/get_token")) ++token_calls;
  if (guard_sync_ram)
    CHECK(mj.selected_device == 0 && !strcmp(mj.devices[0].did, "fixture-device") && !strcmp(mj.home_id, "home-1"));
  CHECK(qi < nq);
  if (qi >= nq) {
    *len = 0;
    out[0] = 0;
    return 500;
  }
  reply* r = &queue[qi++];
  CHECK(strstr(url, r->path) != NULL);
  CHECK(!strncmp(url, "https://", 8));
  CHECK(!strcmp(method, body ? "POST" : "GET"));
  CHECK(body_len == (body ? strlen(body) : 0));
  bool business = strstr(url, "/app/v2/") && !strstr(url, "/ha/oauth/get_token");
  bool auth = false;
  for (size_t i = 0; i < nh; ++i) {
    CHECK(strcmp(headers[i].name, "Host"));
    if (!strcmp(headers[i].name, "Authorization")) {
      auth = true;
      CHECK(!strncmp(headers[i].value, "Bearer", 6));
      CHECK(headers[i].value[6] != ' ');
      CHECK(!strcmp(headers[i].value + 6, mj.access_token));
    }
  }
  CHECK(auth == business);
  snprintf(last_body, sizeof(last_body), "%s", body ? body : "");
  snprintf(last_url, sizeof(last_url), "%s", url);
  if (r->contains) CHECK(strstr(body ? body : url, r->contains) != NULL);
  const char* s = r->response ? r->response : "";
  size_t n = strlen(s);
  CHECK(n < cap);
  memcpy(out, s, n + 1);
  *len = response_override ? response_override : n;
  if (cancel_after_http && calls >= cancel_after_http) cancelled = true;
  return r->status;
}
bool mj_load_spec(const char* u, mj_spec* s) {
  ++spec_calls;
  if (spec_fail) {
    strcpy(mj.error, "optional spec failure");
    return false;
  }
  memset(s, 0, sizeof(*s));
  mj_copy(s->urn, sizeof(s->urn), u);
  strcpy(s->name, "Fixture light");
  s->prop_count = 3;
  s->action_count = 1;
  mj_prop* p = &s->props[0];
  p->siid = 2;
  p->piid = 1;
  p->readable = p->writable = p->is_bool = true;
  strcpy(p->type, "on");
  strcpy(p->format, "bool");
  strcpy(p->name, "开关");
  p = &s->props[1];
  p->siid = 2;
  p->piid = 2;
  p->readable = p->writable = p->numeric = p->has_range = true;
  p->min = 0;
  p->max = 100;
  p->step = 5;
  strcpy(p->format, "uint8");
  strcpy(p->name, "亮度");
  strcpy(p->unit, "percentage");
  p = &s->props[2];
  p->siid = 2;
  p->piid = 3;
  p->readable = p->writable = p->numeric = true;
  p->choice_count = 2;
  strcpy(p->format, "uint8");
  strcpy(p->name, "模式");
  strcpy(p->choices[0].value, "1");
  strcpy(p->choices[0].label, "自动");
  strcpy(p->choices[1].value, "3");
  strcpy(p->choices[1].label, "夜间");
  s->actions[0].siid = 2;
  s->actions[0].aiid = 1;
  strcpy(s->actions[0].name, "停止");
  if (multi_switch) {
    s->props[1] = s->props[0];
    s->props[1].piid = 2;
    strcpy(s->props[1].name, "辅助开关");
    s->prop_count = 2;
    s->action_count = 0;
  }
  return true;
}
void mj_spec_summary(mj_device* d, const mj_spec* s) {
  d->main_valid = false;
  d->main_bool = false;
  d->summary[0] = 0;
  if (!s || !s->prop_count) return;
  const mj_prop* p = s->props;
  d->main_siid = p->siid;
  d->main_piid = p->piid;
  d->main_bool = p->is_bool && p->writable && p->readable;
  d->main_valid = d->online && p->valid;
  d->main_on = d->main_valid && !strcmp(p->value, "true");
  strcpy(d->summary, d->main_valid ? (d->main_on ? "开" : "关") : "待刷新");
}
static void enqueue(const char* path, int status, const char* text, const char* contains) {
  CHECK(nq < 512);
  queue[nq++] = (reply){path, text, contains, status};
}
static void reset(bool storage) {
  mj_free();
  calls = writes = progress_calls = spec_calls = log_calls = save_calls = random_calls = token_calls = 0;
  random_ok = true;
  mock_capabilities = MJ_TEST_SAFE_CAPABILITIES ? SAFE_CAPS : 0;
  cancelled = fail_write = corrupt_file = spec_fail = false;
  wifi = true;
  fail_save_at = cancel_after_http = 0;
  response_override = 0;
  nq = qi = 0;
  last_body[0] = last_url[0] = 0;
  fail_state_key = fail_file_name = NULL;
  fail_state_remaining = fail_file_remaining = 0;
  fail_clear_only = fail_value_one_only = multi_switch = guard_sync_ram = cancel_cache_write = false;
  fail_state_after_write = fail_file_partial = false;
  if (storage) {
    memset(state, 0, sizeof(state));
    for (int i = 0; i < 2; ++i) {
      free(disk[i].data);
      disk[i].data = NULL;
      disk[i].len = 0;
    }
  }
  CHECK(mj_init());
}
static void signed_in(void) {
  char url[1536];
  CHECK(mj_prepare_login(url, sizeof(url)));
  strcpy(mj.access_token, "FAKE_ACCESS");
  strcpy(mj.refresh_token, "FAKE_REFRESH");
  mj.logged_in = true;
  memset(cache_id, 'a', 40);
  cache_id[40] = 0;
  CHECK(save("access_token", mj.access_token));
  CHECK(save("refresh_token", mj.refresh_token));
  CHECK(save("cache_id", cache_id));
}
static void device_fixture(void) {
  signed_in();
  mj.device_count = 1;
  mj.home_count = 1;
  mj.selected_device = 0;
  strcpy(mj.homes[0].id, "home-1");
  strcpy(mj.homes[0].name, "Fixture home");
  strcpy(mj.home_id, "home-1");
  mj_device* d = mj.devices;
  strcpy(d->did, "fixture-device");
  strcpy(d->name, "灯");
  strcpy(d->home_id, "home-1");
  strcpy(d->room, "客厅");
  strcpy(d->urn, urn);
  d->online = true;
  CHECK(mj_load_spec(urn, mj.spec));
}
static const char props_true[] =
    "{\"code\":0,\"result\":[{\"did\":\"fixture-device\",\"siid\":2,\"piid\":3,\"code\":0,\"value\":1},{\"did\":"
    "\"fixture-device\",\"siid\":2,\"piid\":1,\"value\":true},{\"did\":\"fixture-device\",\"siid\":2,\"piid\":2,"
    "\"code\":0,\"value\":50}]}";
static const char props_false[] =
    "{\"code\":0,\"result\":[{\"did\":\"fixture-device\",\"siid\":2,\"piid\":1,\"code\":0,\"value\":false}]}";
static void test_oauth(void) {
  reset(true);
  char url[1536], id[64], code[BOBO_AUTH_CODE_MAX + 1], callback[BOBO_AUTH_CODE_MAX + 1];
  CHECK(mj_prepare_login(url, sizeof(url)));
  strcpy(id, mj.device_id);
  CHECK(valid_device_id(id));
  CHECK(strstr(url, "client_id=2882303761520251711"));
  CHECK(strstr(url, "skip_confirm=False"));
  CHECK(mj_prepare_login(url, sizeof(url)));
  CHECK(!strcmp(id, mj.device_id));
  CHECK(extract_code("FAKE_code-1.x+/=", code, sizeof(code)));
  CHECK(!extract_code("https://evil.example/?code=FAKE", code, sizeof(code)));
  snprintf(callback, sizeof(callback), MJ_REDIRECT "/?code=FAKE%%2Bcode&state=%s", mj.oauth_state);
  CHECK(extract_code(callback, code, sizeof(code)));
  CHECK(!strcmp(code, "FAKE+code"));
  const char* bad[] = {MJ_REDIRECT ".evil/?code=FAKE",
                       MJ_REDIRECT "@evil/?code=FAKE",
                       MJ_REDIRECT "/other?code=FAKE",
                       MJ_REDIRECT "/?code=FAKE",
                       MJ_REDIRECT "/?code=FAKE&state=wrong",
                       "FAKE%xx",
                       "FAKE code",
                       "code=foo&state=x"};
  for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) CHECK(!extract_code(bad[i], code, sizeof(code)));
  snprintf(callback, sizeof(callback), MJ_REDIRECT "/?code=FAKE&code=FAKE&state=%s", mj.oauth_state);
  CHECK(!extract_code(callback, code, sizeof(code)));
  snprintf(callback, sizeof(callback), MJ_REDIRECT "/?code=FAKE&%%63ode=FAKE&state=%s", mj.oauth_state);
  CHECK(!extract_code(callback, code, sizeof(code)));
  snprintf(callback, sizeof(callback), MJ_REDIRECT "/?code=FAKE&state=%s&state=%s", mj.oauth_state, mj.oauth_state);
  CHECK(!extract_code(callback, code, sizeof(code)));
  snprintf(callback, sizeof(callback), MJ_REDIRECT "/?code=FAKE%%00x&state=%s", mj.oauth_state);
  CHECK(!extract_code(callback, code, sizeof(code)));
  snprintf(callback, sizeof(callback), MJ_REDIRECT "/?code=FAKE&state=%s#fragment", mj.oauth_state);
  CHECK(!extract_code(callback, code, sizeof(code)));
  memset(callback, 'x', 1023);
  callback[1023] = 0;
  CHECK(!extract_code(callback, code, sizeof(code)));
  enqueue("/ha/oauth/get_token", 200,
          "{\"code\":0,\"result\":{\"access_token\":\"FAKE_ACCESS_NEW\",\"refresh_token\":\"FAKE_REFRESH_NEW\","
          "\"expires_in\":7200}}",
          "%22client_id%22%3A2882303761520251711");
  enqueue("/user/profile", 200, "{\"code\":0,\"data\":{\"miliaoNick\":\"测试用户\"}}", NULL);
  CHECK(mj_login("FAKE_code"));
  CHECK(mj.logged_in);
  CHECK(!strcmp(mj.nickname, "测试用户"));
  CHECK(!strcmp(state[0], "FAKE_ACCESS_NEW"));
  CHECK(qi == nq);
  CHECK(!strcmp(state[2], ""));
  CHECK(!strstr(state[3], "FAKE"));
  reset(false);
  CHECK(mj.logged_in);
  CHECK(!strcmp(id, mj.device_id));
  CHECK(mj_set_region("de"));
  CHECK(!mj.logged_in && !strcmp(mj.host, "de.ha.api.io.mi.com"));
  CHECK(!state[0][0] && !state[1][0]);
  CHECK(!mj_set_region("evil"));
}
static void test_auth(void) {
  reset(true);
  signed_in();
  char* text = NULL;
  enqueue("/miotspec/prop/get", 401, "", NULL);
  enqueue(
      "/ha/oauth/get_token", 200,
      "{\"code\":0,\"result\":{\"access_token\":\"FAKE_NEW\",\"refresh_token\":\"FAKE_ROTATED\",\"expires_in\":3600}}",
      "%22refresh_token%22%3A%22FAKE_REFRESH%22");
  enqueue("/miotspec/prop/get", 200, "{\"code\":0,\"result\":[]}", NULL);
  CHECK(mj_request("/app/v2/miotspec/prop/get", "{}", true, &text));
  free(text);
  CHECK(calls == 3 && mj.logged_in && !strcmp(mj.access_token, "FAKE_NEW"));
  CHECK(!strcmp(state[1], "FAKE_ROTATED"));
  CHECK(!strcmp(state[3], cache_id));
  reset(true);
  signed_in();
  enqueue("/miotspec/prop/get", 401, "", NULL);
  enqueue("/ha/oauth/get_token", 500, "", NULL);
  CHECK(!mj_request("/app/v2/miotspec/prop/get", "{}", true, &text));
  CHECK(calls == 2 && !mj.logged_in && !state[0][0] && !state[1][0]);
  reset(true);
  signed_in();
  enqueue("/miotspec/prop/set", 401, "", NULL);
  enqueue(
      "/ha/oauth/get_token", 200,
      "{\"code\":0,\"result\":{\"access_token\":\"FAKE_NEW\",\"refresh_token\":\"FAKE_ROTATED\",\"expires_in\":3600}}",
      NULL);
  enqueue("/miotspec/prop/set", 401, "", NULL);
  CHECK(!mj_request("/app/v2/miotspec/prop/set", "{}", true, &text));
  CHECK(calls == 3 && !mj.logged_in);
  const char* bad[] = {
      "{}",         "{\"code\":false}", "{\"code\":\"0\"}", "{\"code\":null}", "{\"code\":-1}", "{\"result\":{}}",
      "{unfinished"};
  for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
    reset(true);
    signed_in();
    enqueue("/miotspec/prop/get", 200, bad[i], NULL);
    CHECK(!mj_request("/app/v2/miotspec/prop/get", "{}", true, &text));
    CHECK(calls == 1 && !text);
  }
  reset(true);
  signed_in();
  enqueue("/miotspec/prop/get", 200, "{\"code\":0}", NULL);
  response_override = MJ_HTTP_CAP - 1;
  CHECK(!mj_request("/app/v2/miotspec/prop/get", "{}", true, &text));
  reset(true);
  signed_in();
  wifi = false;
  CHECK(!mj_request("/app/v2/miotspec/prop/get", "{}", true, &text));
  CHECK(!calls);
  wifi = true;
  cancelled = true;
  CHECK(!mj_request("/app/v2/miotspec/prop/get", "{}", true, &text));
  CHECK(!calls);
  reset(true);
  signed_in();
  enqueue("/miotspec/prop/get", 200, "{\"code\":0}", NULL);
  cancel_after_http = 1;
  CHECK(!mj_request("/app/v2/miotspec/prop/get", "{}", true, &text));
  CHECK(!text);
  reset(true);
  enqueue("/miot-spec-v2/instance", 200, "{\"type\":\"fixture\"}", NULL);
  CHECK(mj_get_url("https://miot-spec.org/miot-spec-v2/instance?type=fixture", &text));
  free(text);
  CHECK(!mj_get_url("https://miot-spec.org.evil/", &text));
  CHECK(!mj_get_url("http://miot-spec.org/", &text));
}
static void test_storage_fail(void) {
  const char* token =
      "{\"code\":0,\"result\":{\"access_token\":\"FAKE_ACCESS_NEW\",\"refresh_token\":\"FAKE_REFRESH_NEW\",\"expires_"
      "in\":7200}}";
  for (int step = 1; step <= 8; ++step) {
    reset(true);
    signed_in();
    save_calls = 0;
    fail_save_at = step;
    enqueue("/ha/oauth/get_token", 200, token, NULL);
    CHECK(!exchange(NULL, true));
    CHECK(!mj.logged_in && !state[0][0] && !state[1][0]);
  }
  reset(true);
  signed_in();
  save_calls = 0;
  fail_save_at = 2;
  CHECK(!mj_logout());
  CHECK(!mj.logged_in && !state[0][0]);
  reset(true);
  signed_in();
  memset(state[0], 'x', MJ_TOKEN_CAP);
  state[0][MJ_TOKEN_CAP] = 0;
  mj_free();
  CHECK(!mj_init());
  CHECK(!mj.logged_in && !state[0][0]);
}
static void test_sync(void) {
  reset(true);
  signed_in();
  enqueue("/homeroom/gethome", 200,
          "{\"code\":0,\"result\":{\"homelist\":[{\"id\":123,\"name\":\"我的家\",\"dids\":[\"d1\"],\"roomlist\":[{"
          "\"id\":7,\"name\":\"客厅\",\"dids\":[\"d1\"]}]}],\"share_home_list\":[{\"id\":\"456\",\"name\":\"共享家\","
          "\"dids\":[\"d3\"],\"roomlist\":[]}],\"has_more\":true,\"max_id\":\"cursor1\"}}",
          "\"fetch_share_dev\":true");
  enqueue("/homeroom/get_dev_room_page", 200,
          "{\"code\":0,\"result\":{\"info\":[{\"id\":\"123\",\"dids\":[\"d2\"],\"roomlist\":[{\"id\":\"7\",\"dids\":["
          "\"d2\"]}]}],\"has_more\":false}}",
          "\"start_id\":\"cursor1\"");
  enqueue("/home/device_list_page", 200,
          "{\"code\":0,\"result\":{\"list\":[{\"did\":\"d1\",\"name\":\"Z灯\",\"spec_type\":\"urn:miot-spec-v2:device:"
          "light:0000A001:fixture:1\",\"isOnline\":true}],\"has_more\":true,\"next_start_did\":\"d1\"}}",
          "\"dids\":[\"d1\",\"d3\",\"d2\"]");
  enqueue("/home/device_list_page", 200,
          "{\"code\":0,\"result\":{\"list\":[{\"did\":\"d2\",\"name\":\"A灯\",\"spec_type\":\"urn:miot-spec-v2:device:"
          "light:0000A001:fixture:1\",\"isOnline\":false},{\"did\":\"d3\",\"name\":\"共享灯\",\"isOnline\":true}],"
          "\"has_more\":false}}",
          "\"start_did\":\"d1\"");
  enqueue("/home/device_list_page", 200,
          "{\"code\":0,\"result\":{\"list\":[{\"did\":\"d1\",\"name\":\"duplicate\"},{\"did\":\"d4\",\"name\":"
          "\"独立共享\",\"isOnline\":true,\"owner\":{\"userid\":99,\"nickname\":\"朋友\"}}],\"has_more\":false}}",
          "\"dids\":[]");
  CHECK(mj_sync());
  CHECK(qi == nq && mj.device_count == 4 && mj.home_count == 3);
  CHECK(!strcmp(mj.devices[0].did, "d2"));
  CHECK(!strcmp(mj.devices[0].room, "客厅"));
  CHECK(!strcmp(mj.devices[1].home_id, "123"));
  CHECK(!strcmp(mj.devices[2].home_id, "456"));
  CHECK(!strncmp(mj.devices[3].home_id, "shared-", 7));
  CHECK(!strcmp(state[5], "123"));
  CHECK(strlen(state[2]) <= 1800 && strstr(state[2], "did=d2") && strstr(state[2], "action=2.1 in=[]"));
  CHECK(disk[0].len > 0 && disk[1].len == disk[0].len);
  CHECK(mj_select_home(1));
  CHECK(!strcmp(state[5], "456"));
  reset(false);
  CHECK(mj.cached && mj.device_count == 4 && mj.home_count == 3);
  CHECK(!strcmp(mj.home_id, "456"));
  CHECK(!mj.devices[1].online && !mj.devices[1].main_valid);
  CHECK(mj_open_device(0));
  CHECK(!calls);
  disk[0].data[disk[0].len - 1] ^= 1;
  reset(false);
  CHECK(!mj.cached && !mj.device_count);
  reset(true);
  signed_in();
  enqueue("/homeroom/gethome", 200, "{\"code\":0,\"result\":{\"homelist\":[],\"has_more\":true,\"max_id\":\"same\"}}",
          NULL);
  enqueue("/homeroom/get_dev_room_page", 200,
          "{\"code\":0,\"result\":{\"info\":[],\"has_more\":true,\"max_id\":\"same\"}}", NULL);
  CHECK(!mj_sync());
  CHECK(calls == 2 && !mj.device_count);
}
static void test_cache(void) {
  reset(true);
  device_fixture();
  CHECK(save_cache(mj.homes, mj.home_count, mj.devices, mj.device_count, mj.truncated));
  size_t n = disk[0].len;
  unsigned char* good = malloc(n + 1);
  CHECK(good);
  if (!good) return;
  memcpy(good, disk[0].data, n);
  CHECK(cache_valid(good, (int)n));
  CHECK(!cache_valid(good, (int)n - 1));
  CHECK(!cache_valid(good, (int)n + 1));
  for (int i = 0; i < 6; ++i) {
    memcpy(disk[0].data, good, n);
    cache_header* h = (cache_header*)disk[0].data;
    if (i == 0) h->magic[0] ^= 1;
    if (i == 1) h->version++;
    if (i == 2) h->home_count = MJ_MAX_HOMES + 1;
    if (i == 3) h->device_count = MJ_MAX_DEVICES + 1;
    if (i == 4) strcpy(h->region, "de");
    if (i == 5) h->account[0] = 'b';
    h->header_hash = header_hash(h);
    CHECK(!cache_valid(h, (int)n));
  }
  memcpy(disk[0].data, good, n);
  CHECK(!strstr((char*)good, "FAKE_ACCESS"));
  free(good);
  corrupt_file = true;
  CHECK(!save_cache(mj.homes, mj.home_count, mj.devices, mj.device_count, mj.truncated));
  corrupt_file = false;
  CHECK(mj_logout());
  CHECK(!disk[0].len && !disk[1].len && !state[2][0] && !mj.device_count);
}
static void test_properties(void) {
  reset(true);
  device_fixture();
  enqueue("/miotspec/prop/get", 200, props_true, "\"datasource\":1");
  CHECK(mj_refresh_device());
  CHECK(mj.spec->props[0].valid && mj.devices[0].main_on);
  CHECK(!strcmp(mj.spec->props[1].value, "50"));
  enqueue("/miotspec/prop/set", 200,
          "{\"code\":0,\"result\":[{\"did\":\"fixture-device\",\"siid\":2,\"piid\":1,\"code\":1}]}", "\"value\":false");
  enqueue("/miotspec/prop/get", 200, props_false, NULL);
  CHECK(mj_set_property(0, "false"));
  CHECK(!mj.devices[0].main_on);
  enqueue("/miotspec/prop/set", 200, "{\"code\":0,\"result\":[{\"code\":0}]}", NULL);
  enqueue("/miotspec/prop/get", 200, props_true, NULL);
  CHECK(!mj_set_property(0, "false"));
  CHECK(mj.devices[0].main_on); /* Actual readback, never optimistic. */
  int before = calls;
  CHECK(!mj_set_property(0, "0"));
  CHECK(!mj_set_property(0, "\"true\""));
  CHECK(!mj_set_property(1, "101"));
  CHECK(!mj_set_property(1, "51"));
  CHECK(!mj_set_property(1, "1.5"));
  CHECK(!mj_set_property(1, "NaN"));
  CHECK(!mj_set_property(1, "1e999"));
  CHECK(!mj_set_property(2, "2"));
  CHECK(calls == before);
  const char* bad[] = {
      "{\"code\":0,\"result\":[{\"did\":\"fixture-device\",\"siid\":2,\"piid\":1,\"code\":0}]}",
      "{\"code\":0,\"result\":[{\"did\":\"fixture-device\",\"siid\":2,\"piid\":1,\"code\":false,\"value\":true}]}",
      "{\"code\":0,\"result\":[{\"did\":\"other\",\"siid\":2,\"piid\":1,\"code\":0,\"value\":true}]}",
      "{\"code\":0,\"result\":[{\"did\":\"fixture-device\",\"siid\":2,\"piid\":1,\"code\":\"0\",\"value\":true}]}",
      "{\"code\":0,\"result\":[{\"did\":\"fixture-device\",\"siid\":2,\"piid\":1,\"value\":true},{\"did\":\"fixture-"
      "device\",\"siid\":2,\"piid\":1,\"value\":false}]}"};
  for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
    enqueue("/miotspec/prop/get", 200, bad[i], NULL);
    CHECK(!mj_refresh_device());
    CHECK(!mj.spec->props[0].valid && !mj.devices[0].main_valid);
  }
  const char* acks[] = {"{\"code\":0,\"result\":[{}]}", "{\"code\":0,\"result\":[{\"code\":false}]}",
                        "{\"code\":0,\"result\":[{\"code\":\"0\"}]}", "{\"code\":0,\"result\":[{\"code\":2}]}"};
  for (unsigned i = 0; i < sizeof(acks) / sizeof(acks[0]); ++i) {
    enqueue("/miotspec/prop/set", 200, acks[i], NULL);
    before = calls;
    CHECK(!mj_set_property(0, "true"));
    CHECK(calls == before + 1);
  }
  mj.devices[0].online = false;
  before = calls;
  CHECK(!mj_set_property(0, "true"));
  CHECK(!mj_run_action(0));
  CHECK(!mj_toggle_device(0));
  CHECK(calls == before);
  mj.devices[0].online = true;
  enqueue("/miotspec/action", 200, "{\"code\":0,\"result\":{\"code\":1,\"out\":[]}}", "\"in\":[]");
  enqueue("/miotspec/prop/get", 200, props_true, NULL);
  CHECK(mj_run_action(0));
  mj.spec->actions[0].input_count = 1;
  before = calls;
  CHECK(!mj_run_action(0));
  CHECK(calls == before);
  mj.spec->actions[0].input_count = 0;
  enqueue("/miotspec/action", 200, "{\"code\":0,\"result\":{\"out\":[]}}", NULL);
  CHECK(!mj_run_action(0));
  mj.devices[0].main_bool = mj.devices[0].main_valid = true;
  mj.devices[0].main_siid = 2;
  mj.devices[0].main_piid = 1;
  enqueue("/miotspec/prop/get", 200, props_true, NULL);
  enqueue("/miotspec/prop/set", 200, "{\"code\":0,\"result\":[{\"code\":0}]}", "\"value\":false");
  enqueue("/miotspec/prop/get", 200, props_false, NULL);
  CHECK(mj_toggle_device(0));
  CHECK(qi == nq);
}
static void test_table_bounds(void) {
  reset(true);
  device_fixture();
  mj.device_count = 100;
  for (int i = 1; i < mj.device_count; ++i) {
    mj.devices[i] = mj.devices[0];
    snprintf(mj.devices[i].did, sizeof(mj.devices[i].did), "fixture-%d", i);
  }
  spec_calls = 0;
  mj_build_device_table();
  CHECK(spec_calls <= TABLE_SPEC_BUDGET);
  CHECK(strlen(state[2]) <= TABLE_LIMIT);
  CHECK(!state[2][0] || state[2][strlen(state[2]) - 1] == '\n');
  CHECK(strstr(state[2], "\"开关\"=2.1(format=bool,unit=\"none\",读写)"));
  spec_fail = true;
  mj_build_device_table();
  CHECK(!mj.error[0]);
  CHECK(!state[2][0]);
}
static void test_boundaries(void) {
  reset(true);
  device_fixture();
  mj_prop* p = &mj.spec->props[1];
  strcpy(p->format, "uint64");
  p->has_range = false;
  CHECK(value_valid(p, "18446744073709551615", true));
  CHECK(!value_valid(p, "18446744073709551616", true));
  CHECK(!value_valid(p, "-1", true));
  CHECK(!values_equal(p, "18446744073709551614", "18446744073709551615"));
  strcpy(p->format, "int64");
  CHECK(value_valid(p, "-9223372036854775808", true));
  CHECK(value_valid(p, "9223372036854775807", true));
  CHECK(!value_valid(p, "9223372036854775808", true));
  CHECK(!value_valid(p, "-9223372036854775809", true));
  strcpy(p->format, "float");
  CHECK(!value_valid(p, "1e100", true));
  CHECK(value_valid(p, "0.125", true));
  spec_fail = true;
  strcpy(mj.error, "old stale error");
  CHECK(mj_refresh_overview(0, 1));
  CHECK(!mj.error[0] && !mj.devices[0].main_valid);
  spec_fail = false;
  CHECK(!mj_refresh_overview(-1, 1));
  CHECK(!mj_refresh_overview(0, 2));
  sync_job* s = calloc(1, sizeof(*s));
  CHECK(s);
  if (!s) return;
  char id[40];
  for (int i = 0; i < MJ_MAX_HOMES + 2; ++i) {
    snprintf(id, sizeof(id), "%d", i);
    int n = home_index(s, id, "家");
    CHECK(i < MJ_MAX_HOMES ? n >= 0 : n == -1);
  }
  CHECK(s->nh == MJ_MAX_HOMES && s->truncated);
  s->truncated = false;
  for (int i = 0; i < MJ_MAX_DEVICES + 2; ++i) {
    snprintf(id, sizeof(id), "d%d", i);
    int n = map_index(s, id);
    CHECK(i < MJ_MAX_DEVICES ? n >= 0 : n == -1);
  }
  CHECK(s->nm == MJ_MAX_DEVICES && s->truncated);
  s->truncated = false;
  mj_json j;
  CHECK(mj_json_parse(&j, "{\"did\":\"overflow-device\",\"name\":\"Fixture\",\"isOnline\":true}"));
  s->nd = MJ_MAX_DEVICES;
  parse_device(s, &j, 0);
  CHECK(s->nd == MJ_MAX_DEVICES && s->truncated);
  mj_json_free(&j);
  s->nc = 0;
  CHECK(cursor_new(s, "a"));
  CHECK(cursor_new(s, "b"));
  CHECK(!cursor_new(s, "a"));
  free(s);
  reset(true);
  signed_in();
  char* text = NULL;
  enqueue("/miotspec/prop/get", 200, "{\"code\":0.0,\"result\":[]}", NULL);
  CHECK(mj_request("/app/v2/miotspec/prop/get", "{}", true, &text));
  free(text);
  reset(true);
  device_fixture();
  enqueue("/miotspec/prop/set", 200, "{\"code\":0,\"result\":[{\"siid\":999,\"code\":0}]}", NULL);
  CHECK(!mj_set_property(0, "true"));
  CHECK(!mj.devices[0].main_valid);
  enqueue("/miotspec/action", 200, "{\"code\":0,\"result\":{\"did\":\"other\",\"code\":0}}", NULL);
  CHECK(!mj_run_action(0));
  reset(true);
  device_fixture();
  enqueue("/homeroom/gethome", 500, "", NULL);
  CHECK(!mj_sync());
  CHECK(mj.device_count == 1 && !strcmp(mj.devices[0].did, "fixture-device"));
  reset(true);
  signed_in();
  enqueue("/homeroom/gethome", 200, "{\"code\":0,\"result\":{\"homelist\":[],\"has_more\":\"true\"}}", NULL);
  CHECK(!mj_sync());
  CHECK(!mj.device_count);
  reset(true);
  signed_in();
  enqueue("/homeroom/gethome", 200, "{\"code\":0,\"result\":{\"homelist\":[]}}", NULL);
  enqueue("/home/device_list_page", 200,
          "{\"code\":0,\"result\":{\"list\":[],\"has_more\":true,\"next_start_did\":\"loop\"}}", NULL);
  enqueue("/home/device_list_page", 200,
          "{\"code\":0,\"result\":{\"list\":[],\"has_more\":true,\"next_start_did\":\"loop\"}}", NULL);
  CHECK(!mj_sync());
  CHECK(calls == 3);
}
/* Review regressions: each failure must leave the displayed identity intact. */
static void test_toggle_identity(void) {
  reset(true);
  multi_switch = true;
  device_fixture();
  mj.devices[0].main_siid = 2;
  mj.devices[0].main_piid = 1;
  mj.devices[0].main_bool = mj.devices[0].main_valid = true;
  enqueue("/miotspec/prop/get", 200,
          "{\"code\":0,\"result\":[{\"did\":\"fixture-device\",\"siid\":2,\"piid\":2,\"value\":true}]}", NULL);
  CHECK(!mj_toggle_device(0));
  CHECK(calls == 1 && qi == nq);
  CHECK(!mj.spec->props[0].valid && mj.spec->props[1].valid);
  CHECK(strstr(mj.error, "取消切换"));
  reset(true);
  multi_switch = true;
  device_fixture();
  mj.devices[0].main_siid = 2;
  mj.devices[0].main_piid = 2;
  mj.devices[0].main_bool = mj.devices[0].main_valid = true;
  enqueue("/miotspec/prop/get", 200,
          "{\"code\":0,\"result\":[{\"did\":\"fixture-device\",\"siid\":2,\"piid\":1,\"value\":true},{\"did\":"
          "\"fixture-device\",\"siid\":2,\"piid\":2,\"value\":true}]}",
          NULL);
  enqueue("/miotspec/prop/set", 200,
          "{\"code\":0,\"result\":[{\"did\":\"fixture-device\",\"siid\":2,\"piid\":2,\"code\":0}]}",
          "\"piid\":2,\"value\":false");
  enqueue("/miotspec/prop/get", 200,
          "{\"code\":0,\"result\":[{\"did\":\"fixture-device\",\"siid\":2,\"piid\":2,\"value\":false}]}", NULL);
  CHECK(mj_toggle_device(0));
  CHECK(calls == 3 && qi == nq);
  CHECK(!strcmp(mj.spec->props[1].value, "false"));
  mj.devices[0].main_valid = false;
  CHECK(!mj_toggle_device(0));
  CHECK(calls == 3);
}
static void queue_new_sync(void) {
  enqueue(
      "/homeroom/gethome", 200,
      "{\"code\":0,\"result\":{\"homelist\":[{\"id\":\"new-home\",\"name\":\"New home\",\"dids\":[\"new-device\"]}]}}",
      NULL);
  enqueue("/home/device_list_page", 200,
          "{\"code\":0,\"result\":{\"list\":[{\"did\":\"new-device\",\"name\":\"New "
          "device\",\"spec_type\":\"urn:miot-spec-v2:device:light:0000A001:fixture:1\",\"isOnline\":true}]}}",
          NULL);
  enqueue("/home/device_list_page", 200, "{\"code\":0,\"result\":{\"list\":[]}}", NULL);
}
static void test_sync_transaction(void) {
  /* Barrier, home, temporary/final cache, AI table, commit marker, EXIT,
   * failed rollback with successful invalidation, failed invalidation. */
  for (int after = 0; after < 2; ++after)
    for (int phase = 0; phase < 9; ++phase) {
      reset(true);
      device_fixture();
      mj.cached = mj.truncated = true;
      mj.spec->props[0].valid = true;
      strcpy(mj.spec->props[0].value, "false");
      CHECK(save("home_id", mj.home_id));
      CHECK(save_cache(mj.homes, mj.home_count, mj.devices, mj.device_count, mj.truncated));
      mj_build_device_table();
      CHECK(save("sync_ready", "1"));
      mj_home old_home = mj.homes[0];
      mj_device old_device = mj.devices[0];
      mj_spec* old_spec = malloc(sizeof(*old_spec));
      CHECK(old_spec);
      if (!old_spec) return;
      memcpy(old_spec, mj.spec, sizeof(*old_spec));
      char old_table[4097];
      strcpy(old_table, state[2]);
      size_t old_len = disk[0].len;
      unsigned char* old_cache = malloc(old_len);
      CHECK(old_cache);
      if (!old_cache) {
        free(old_spec);
        return;
      }
      memcpy(old_cache, disk[0].data, old_len);
      queue_new_sync();
      save_calls = 0;
      fail_state_after_write = fail_file_partial = after != 0;
      if (phase == 0) fail_save_at = 1;
      if (phase == 1) {
        fail_state_key = "home_id";
        fail_state_remaining = 1;
      }
      if (phase == 2) {
        fail_file_name = CACHE_TEMP;
        fail_file_remaining = 1;
      }
      if (phase == 3) {
        fail_file_name = CACHE_FILE;
        fail_file_remaining = 1;
      }
      if (phase == 4) {
        fail_state_key = "devices";
        fail_state_remaining = 1;
      }
      if (phase == 5) {
        fail_state_key = "sync_ready";
        fail_state_remaining = 1;
        fail_value_one_only = true;
      }
      if (phase == 6) cancel_cache_write = true;
      if (phase >= 7) {
        fail_file_name = CACHE_FILE;
        fail_file_remaining = phase == 7 ? 2 : -1;
      }
      guard_sync_ram = true;
      CHECK(!mj_sync());
      guard_sync_ram = false;
      CHECK(qi == nq);
      CHECK(mj.home_count == 1 && mj.device_count == 1 && mj.selected_device == 0 && mj.cached && mj.truncated);
      CHECK(!strcmp(mj.home_id, "home-1"));
      CHECK(!memcmp(&old_home, mj.homes, sizeof(old_home)));
      CHECK(!memcmp(&old_device, mj.devices, sizeof(old_device)));
      CHECK(!memcmp(old_spec, mj.spec, sizeof(*old_spec)));
      if (phase < 7) {
        CHECK(!strcmp(state[5], "home-1"));
        CHECK(!strcmp(state[2], old_table));
        CHECK(!strcmp(state[11], "1"));
        CHECK(disk[0].len == old_len && !memcmp(disk[0].data, old_cache, old_len));
        if (phase > 0) CHECK(strstr(mj.error, "已恢复"));
      } else {
        CHECK(!state[11][0] && !state[2][0] && !state[5][0]);
        CHECK(strstr(mj.error, "持久化"));
        if (phase == 7)
          CHECK(!disk[0].len && !disk[1].len && strstr(mj.error, "已禁用 AI"));
        else
          CHECK((after || disk[0].len == old_len) && strstr(mj.error, "清理未完成"));
        reset(false);
        CHECK(mj.logged_in && !mj.cached && !mj.device_count); /* Residual cache is not activated. */
      }
      free(old_cache);
      free(old_spec);
    }
  reset(true);
  device_fixture();
  queue_new_sync();
  guard_sync_ram = true;
  CHECK(mj_sync());
  guard_sync_ram = false;
  CHECK(!strcmp(mj.devices[0].did, "new-device") && !strcmp(mj.home_id, "new-home"));
  CHECK(mj.selected_device == -1 && !mj.spec->prop_count && !mj.cached);
  CHECK(!strcmp(state[11], "1"));
  CHECK(strstr(state[2], "new-device") && !strstr(state[2], "fixture-device"));
  reset(false);
  CHECK(mj.cached && mj.device_count == 1 && !strcmp(mj.devices[0].did, "new-device"));
}
static void test_cleanup_retry(void) {
  reset(true);
  device_fixture();
  CHECK(save("sync_ready", "1"));
  fail_state_key = "access_token";
  fail_state_remaining = -1;
  fail_clear_only = true;
  enqueue("/miotspec/prop/get", 401, "", NULL);
  enqueue("/ha/oauth/get_token", 500, "", NULL);
  CHECK(!mj_refresh_device());
  CHECK(calls == 2 && qi == nq && !mj.logged_in);
  CHECK(mj_cleanup_pending() && !strcmp(state[0], "FAKE_ACCESS") && !state[1][0] && !state[11][0] &&
        !strcmp(state[12], "1"));
  CHECK(strstr(mj.error, "清理未完成") && strstr(mj.error, "存储"));
  CHECK(!fail("ordinary login error"));
  CHECK(strstr(mj.error, "清理未完成"));
  char url[1536];
  CHECK(!mj_prepare_login(url, sizeof(url)));
  CHECK(calls == 2 && mj_cleanup_pending());
  CHECK(!mj_login("FAKE_CODE"));
  CHECK(calls == 2 && mj_cleanup_pending());
  mj_free();
  CHECK(!mj_init());
  CHECK(mj_cleanup_pending() && !mj.logged_in && strstr(mj.error, "清理未完成"));
  fail_state_remaining = 0;
  CHECK(mj_logout());
  CHECK(!mj_cleanup_pending() && !state[0][0] && !state[1][0] && !state[12][0]);
  CHECK(mj_prepare_login(url, sizeof(url)));
  CHECK(calls == 2 && url[0]);
  /* Interrupted cleanup is retried on restart before account state is loaded. */
  strcpy(state[12], "1");
  strcpy(state[0], "FAKE_RESIDUAL");
  mj_free();
  CHECK(!mj_init());
  CHECK(!mj_cleanup_pending() && !mj.logged_in && !state[0][0] && !state[12][0]);
  CHECK(strstr(mj.error, "清理已完成"));
  /* A valid refresh keeps the selected detail resources alive. */
  reset(true);
  device_fixture();
  enqueue("/miotspec/prop/get", 401, "", NULL);
  enqueue(
      "/ha/oauth/get_token", 200,
      "{\"code\":0,\"result\":{\"access_token\":\"FAKE_NEW\",\"refresh_token\":\"FAKE_ROTATED\",\"expires_in\":3600}}",
      NULL);
  enqueue("/miotspec/prop/get", 200, props_true, NULL);
  CHECK(mj_refresh_device());
  CHECK(calls == 3 && mj.logged_in && mj.selected_device == 0 && mj.spec->props[0].valid);
}
static void test_owned_priority(void) {
  reset(true);
  signed_in();
  enqueue("/homeroom/gethome", 200,
          "{\"code\":0,\"result\":{\"homelist\":[{\"id\":\"owned\",\"name\":\"Owned\",\"dids\":[]}],\"share_home_"
          "list\":[{\"id\":\"shared\",\"name\":\"Shared\",\"roomlist\":[{\"id\":\"shared-room\",\"name\":\"Shared "
          "room\",\"dids\":[\"same-device\",\"no-room-device\"]}]}],\"has_more\":true,\"max_id\":\"next-page\"}}",
          NULL);
  enqueue("/homeroom/get_dev_room_page", 200,
          "{\"code\":0,\"result\":{\"info\":[{\"id\":\"owned\",\"dids\":[\"same-device\",\"no-room-device\"],"
          "\"roomlist\":[{\"id\":\"owned-room\",\"name\":\"Owner "
          "room\",\"dids\":[\"same-device\"]}]},{\"id\":\"shared\",\"roomlist\":[{\"id\":\"stale-room\",\"name\":"
          "\"Stale shared room\",\"dids\":[\"same-device\",\"no-room-device\"]}]}],\"has_more\":false}}",
          "\"start_id\":\"next-page\"");
  enqueue("/home/device_list_page", 200,
          "{\"code\":0,\"result\":{\"list\":[{\"did\":\"same-device\",\"name\":\"One\"},{\"did\":\"no-room-device\","
          "\"name\":\"Two\"}]}}",
          NULL);
  enqueue("/home/device_list_page", 200, "{\"code\":0,\"result\":{\"list\":[]}}", NULL);
  CHECK(mj_sync());
  CHECK(qi == nq && mj.device_count == 2);
  for (int i = 0; i < mj.device_count; ++i) {
    mj_device* d = &mj.devices[i];
    CHECK(!strcmp(d->home_id, "owned"));
    if (!strcmp(d->did, "same-device"))
      CHECK(!strcmp(d->room_id, "owned-room") && !strcmp(d->room, "Owner room"));
    else
      CHECK(!d->room_id[0] && !d->room[0]);
  }
}
static void test_table_semantics(void) {
  reset(true);
  device_fixture();
  mj.device_count = 2;
  strcpy(mj.homes[0].name, "HOME_UNIQUE");
  strcpy(mj.devices[0].room, "ROOM_ONE");
  mj.devices[1] = mj.devices[0];
  strcpy(mj.devices[1].did, "second-device");
  strcpy(mj.devices[1].room, "ROOM_TWO");
  mj_build_device_table();
  CHECK(strlen(state[2]) <= 1800);
  CHECK(strstr(state[2], "家庭=\"HOME_UNIQUE\" 房间=\"ROOM_ONE\" 设备=\"灯\" did=fixture-device"));
  CHECK(strstr(state[2], "家庭=\"HOME_UNIQUE\" 房间=\"ROOM_TWO\" 设备=\"灯\" did=second-device"));
  CHECK(strstr(state[2], "format=bool,unit=\"none\""));
  CHECK(strstr(state[2], "format=uint8,unit=\"percentage\",range=0..100,step=5"));
  CHECK(strstr(state[2], "format=uint8,unit=\"none\",enum:1:\"自动\",3:\"夜间\""));
  mj.home_count = 2;
  strcpy(mj.homes[1].id, "home-2");
  strcpy(mj.homes[1].name, "HOME_TWO");
  strcpy(mj.devices[1].home_id, "home-2");
  mj_build_device_table();
  CHECK(strstr(state[2], "家庭=\"HOME_TWO\" 房间=\"ROOM_TWO\" 设备=\"灯\" did=second-device"));
  /* Every retained line is a complete atomic record, not a cut UTF-8 tail. */
  const char* line = state[2];
  int records = 0;
  while (*line) {
    const char* end = strchr(line, '\n');
    CHECK(end && end > line && end[-1] == ';');
    if (!end) break;
    ++records;
    line = end + 1;
  }
  CHECK(records == 2);
  mj_prop p = mj.spec->props[1];
  strcpy(p.format, "float");
  strcpy(p.unit, "celsius");
  p.min = -20;
  p.max = 100;
  p.step = 0.5;
  char item[512] = "";
  builder b = {item, 0, sizeof(item), true};
  table_prop(&b, &p);
  CHECK(b.ok && strstr(item, "format=float,unit=\"celsius\",range=-20..100,step=0.5"));
}
static bool all_zero(const void* p, size_t n) {
  const unsigned char* s = p;
  for (size_t i = 0; i < n; ++i)
    if (s[i]) return false;
  return true;
}
static void test_random(void) {
  reset(true);
  char url[1536], id[64], expected[41];
  int saves = save_calls;
  mock_capabilities &= ~BOBO_CAP_RANDOM_BYTES;
  CHECK(!mj_prepare_login(url, sizeof(url)));
  CHECK(!random_calls && save_calls == saves && !mj.device_id[0] && !state[10][0]);
  CHECK(!url[0] && strstr(mj.error, "升级固件"));
  mock_capabilities |= BOBO_CAP_RANDOM_BYTES;
  wifi = false;
  CHECK(!mj_prepare_login(url, sizeof(url)));
  CHECK(!random_calls && save_calls == saves && !mj.device_id[0] && !state[10][0]);
  wifi = true;
  random_ok = false;
  CHECK(!mj_prepare_login(url, sizeof(url)));
  CHECK(random_calls == 1 && save_calls == saves && !mj.device_id[0] && !state[10][0]);
  CHECK(all_zero(mj.oauth_state, sizeof(mj.oauth_state)) && !url[0] && !calls && !log_calls);
  random_ok = true;
  CHECK(mj_prepare_login(url, sizeof(url)));
  CHECK(random_calls == 2 && save_calls == saves + 1);
  CHECK(!strcmp(mj.device_id, "ha.00010203-0405-4607-8809-0a0b0c0d0e0f"));
  CHECK(!strcmp(mj.device_id, state[10]));
  strcpy(id, mj.device_id);
  char input[72];
  snprintf(input, sizeof(input), "d=%s", id);
  mj_sha1(input, strlen(input), expected);
  CHECK(!strcmp(expected, mj.oauth_state) && strstr(url, expected));
  random_ok = false;
  wifi = false;
  mock_capabilities &= ~BOBO_CAP_RANDOM_BYTES;
  CHECK(mj_prepare_login(url, sizeof(url))); /* Valid existing IDs never regenerate. */
  CHECK(random_calls == 2 && save_calls == saves + 1 && !strcmp(id, mj.device_id));
  reset(false);
  random_ok = false;
  CHECK(mj_prepare_login(url, sizeof(url)));
  CHECK(!random_calls && !strcmp(id, mj.device_id));
  CHECK(!mj_prepare_login(url, 12));
  CHECK(all_zero(mj.oauth_state, sizeof(mj.oauth_state)) && all_zero(url, 12));
  reset(true);
  fail_state_key = "device_id";
  fail_state_remaining = -1;
  CHECK(!mj_prepare_login(url, sizeof(url)));
  CHECK(!mj.device_id[0] && !state[10][0] && !url[0] && !calls && !log_calls);
  reset(true);
  strcpy(state[10], "ha.invalid");
  mj_free();
  CHECK(!mj_init());
  CHECK(!random_calls && !strcmp(state[10], "ha.invalid"));
}
static void test_raw_code_limits(void) {
  const char* token =
      "{\"code\":0,\"result\":{\"access_token\":\"FAKE_NEW\",\"refresh_token\":\"FAKE_REFRESH\",\"expires_in\":3600}}";
  reset(true);
  char url[1536], raw[BOBO_AUTH_CODE_MAX + 2], callback[2048], decoded[BOBO_AUTH_CODE_MAX + 1];
  CHECK(mj_prepare_login(url, sizeof(url)));
  memset(raw, 'x', BOBO_AUTH_CODE_MAX);
  raw[BOBO_AUTH_CODE_MAX] = 0;
  CHECK(valid_code(raw));
  CHECK(!extract_code(raw, decoded, sizeof(decoded))); /* Keyboard buffer is ambiguous at its limit. */
  CHECK(!mj_login(raw) && !calls);
  enqueue("/ha/oauth/get_token", 200, token, NULL);
  enqueue("/user/profile", 200, "{\"code\":0,\"data\":{}}", NULL);
  CHECK(mj_login_code(raw));
  CHECK(token_calls == 1 && calls == 2 && qi == nq);
  CHECK(all_zero(mj.oauth_state, sizeof(mj.oauth_state)));
  int before = calls;
  raw[BOBO_AUTH_CODE_MAX] = 'x';
  raw[BOBO_AUTH_CODE_MAX + 1] = 0;
  CHECK(!valid_code(raw) && !mj_login_code(raw) && calls == before);
  const char* bad[] = {NULL, "", "x?code=y", MJ_REDIRECT "?code=FAKE", "FAKE%2b", "FAKE\n", "FAKE&state=x", "\xc3\xa9"};
  for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
    CHECK(!mj_login_code(bad[i]));
    CHECK(calls == before && token_calls == 1);
  }
  CHECK(mj_prepare_login(url, sizeof(url)));
  raw[BOBO_AUTH_CODE_MAX - 1] = 0;
  CHECK(extract_code(raw, decoded, sizeof(decoded)));
  snprintf(callback, sizeof(callback), MJ_REDIRECT "?code=%s&state=%s", raw, mj.oauth_state);
  CHECK(!mj_login(callback) && calls == before); /* Full callbacks never inherit raw-code relaxation. */
  CHECK(mj_prepare_login(url, sizeof(url)));
  snprintf(callback, sizeof(callback), MJ_REDIRECT "?code=FAKE&state=%s", mj.oauth_state);
  callback[strlen(callback) - 1] ^= 1;
  CHECK(!mj_login(callback) && calls == before);
  CHECK(mj_prepare_login(url, sizeof(url)));
  snprintf(callback, sizeof(callback), MJ_REDIRECT "?code=FAKE&state=%s&%%73tate=%s", mj.oauth_state, mj.oauth_state);
  CHECK(!mj_login(callback) && calls == before);
  CHECK(mj_prepare_login(url, sizeof(url)));
  snprintf(callback, sizeof(callback), MJ_REDIRECT "?code=FAKE&state=%s", mj.oauth_state);
  size_t prefix = strlen(callback);
  memset(callback + prefix, 'x', BOBO_AUTH_CODE_MAX - prefix);
  callback[BOBO_AUTH_CODE_MAX] = 0;
  CHECK(!mj_login(callback) && calls == before); /* Saturated callback cannot be accepted as a prefix. */
  CHECK(all_zero(mj.oauth_state, sizeof(mj.oauth_state)));
}
static void test_partial_capabilities(void) {
  const uint32_t masks[] = {0, BOBO_CAP_HTTP_LOG_PRIVACY, BOBO_CAP_MCP_LOG_PRIVACY,
                            SAFE_CAPS & ~BOBO_CAP_HTTP_LOG_PRIVACY, SAFE_CAPS & ~BOBO_CAP_MCP_LOG_PRIVACY};
  for (unsigned i = 0; i < sizeof(masks) / sizeof(masks[0]); ++i) {
    reset(true);
    mock_capabilities = masks[i];
    char url[1536];
    char* out = NULL;
    CHECK(!mj_prepare_login(url, sizeof(url)));
    CHECK(!mj_login_code("FAKE_CODE"));
    CHECK(!mj_login("FAKE_CODE"));
    mj.logged_in = true;
    strcpy(mj.access_token, "FAKE_ACCESS");
    strcpy(mj.refresh_token, "FAKE_REFRESH");
    CHECK(!mj_request("/app/v2/miotspec/prop/get", "{}", true, &out));
    CHECK(!mj_get_url("https://miot-spec.org/miot-spec-v2/instance?type=fixture", &out));
    CHECK(!exchange("FAKE_CODE", false) && !refresh_tokens());
    profile();
    CHECK(!calls && !random_calls && !log_calls && !out && strstr(mj.error, "升级固件"));
    mj.device_count = 1;
    mj.devices[0].online = true;
    strcpy(mj.devices[0].urn, urn);
    spec_fail = true;
    CHECK(!mj_refresh_overview(0, 1));
    CHECK(!calls && !spec_calls && strstr(mj.error, "升级固件"));
  }
}
static void test_default_gate(void) {
  reset(true);
  char url[1536];
  CHECK(!mj_prepare_login(url, sizeof(url)));
  CHECK(!url[0]);
  CHECK(!calls);
  CHECK(!mj_login("FAKE_CODE"));
  CHECK(!calls);
  strcpy(mj.access_token, "FAKE_ACCESS");
  strcpy(mj.refresh_token, "FAKE_REFRESH");
  CHECK(!exchange("FAKE_CODE", false));
  CHECK(!exchange(NULL, true));
  CHECK(!refresh_tokens());
  profile();
  CHECK(!calls && !state[0][0]);
  CHECK(strstr(mj.error, "升级固件") != NULL);
  cleanup_pending = true;
  strcpy(state[12], "1");
  strcpy(state[0], "FAKE_RESIDUAL");
  fail_state_key = "access_token";
  fail_state_remaining = -1;
  fail_clear_only = true;
  CHECK(!mj_prepare_login(url, sizeof(url)));
  CHECK(!mj_login("FAKE_CODE"));
  CHECK(!calls);
  CHECK(mj_cleanup_pending() && strstr(mj.error, "清理未完成") && !strcmp(state[0], "FAKE_RESIDUAL"));
  CHECK(!refresh_tokens());
  profile();
  CHECK(!calls && strstr(mj.error, "清理未完成"));
  fail_state_remaining = 0;
  CHECK(!mj_prepare_login(url, sizeof(url)));
  CHECK(!mj_cleanup_pending() && !state[0][0] && !state[12][0] && !calls && strstr(mj.error, "升级固件"));
}
int main(void) {
  test_partial_capabilities();
  if (!MJ_TEST_SAFE_CAPABILITIES) {
    test_default_gate();
    mj_free();
    for (int i = 0; i < 2; ++i) free(disk[i].data);
    printf("MIjIA default credential gate: %d checks, %d failures, %d HTTP calls\n", checks, failures, calls);
    return failures ? 1 : 0;
  }
  test_random();
  test_raw_code_limits();
  reset(true);
  signed_in();
  char* log_response = NULL;
  enqueue("/app/v2/FAKE_SECRET_PATH", -1, "", NULL);
  CHECK(!mj_request("/app/v2/FAKE_SECRET_PATH", "{\"value\":\"FAKE_TOOL_VALUE\"}", true, &log_response));
  CHECK(calls == 1 && log_calls == 1 && !log_response);
  test_oauth();
  test_auth();
  test_sync();
  test_cache();
  test_properties();
  test_table_bounds();
  test_boundaries();
  /* Failure injection tests separately: state length is deliberately invalid. */
  test_storage_fail();
  test_toggle_identity();
  test_sync_transaction();
  test_cleanup_retry();
  test_owned_priority();
  test_table_semantics();
  mj_free();
  for (int i = 0; i < 2; ++i) free(disk[i].data);
  printf("MIjIA cloud: %d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}
