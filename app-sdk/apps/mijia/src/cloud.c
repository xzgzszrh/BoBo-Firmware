/* Xiaomi Home cloud protocol, verified against ha_xiaomi_home v0.5.0.
 * Credentials never leave state storage except for the documented HTTPS APIs.
 * No wall clock is exposed: refresh only once on HTTP 401.
 */
#include <float.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "mijia.h"

mj_context mj;
static char cache_id[41];
static bool cleanup_pending;
static const char cleanup_error[] = "账号清理未完成，请检查存储卡后点击“重试清理”；请勿继续使用 AI 控制。";
#define CACHE_FILE "devices.bin"
#define CACHE_TEMP "devices.tmp"
#define CACHE_VERSION 3u
#define ROOM_LIMIT 1024
#define PAGE_LIMIT 128
#define BATCH_LIMIT 150
#define TABLE_LIMIT 1800
#define TABLE_SPEC_BUDGET 12

static bool fail(const char* s) {
  /* Storage cleanup warnings must survive outer request/readback error paths. */
  mj_copy(mj.error, sizeof(mj.error), cleanup_pending ? cleanup_error : s);
  return false;
}
static bool oom(void) { return fail("内存不足，请退出后重试。"); }
static bool secret_queries_allowed(void) {
  const uint32_t required = BOBO_CAP_HTTP_LOG_PRIVACY | BOBO_CAP_MCP_LOG_PRIVACY;
  if ((bobo_capabilities() & required) != required)
    return fail("固件缺少 HTTP/MCP 日志隐私保护，请升级固件后重试。已停止所有网络请求。");
  return true;
}
static void wipe(void* p, size_t n) {
  volatile unsigned char* v = p;
  while (n--) *v++ = 0;
}
static void secret_free(char* p) {
  if (p) {
    wipe(p, strlen(p));
    free(p);
  }
}
static bool io_ready(const char* s) {
  if (mj_cancelled()) return false;
  mj_progress(s);
  return !mj_cancelled();
}
const char* mj_region_name(const char* region) {
  if (!region || !strcmp(region, "cn")) return "中国大陆";
  if (!strcmp(region, "de")) return "欧洲（德国）";
  if (!strcmp(region, "i2")) return "印度";
  if (!strcmp(region, "ru")) return "俄罗斯";
  if (!strcmp(region, "sg")) return "新加坡";
  if (!strcmp(region, "us")) return "美国";
  return "未知区域";
}
static bool region_host(const char* r, char* host, size_t cap) {
  if (!strcmp(r, "cn")) {
    mj_copy(host, cap, "ha.api.io.mi.com");
    return true;
  }
  if (strcmp(r, "de") && strcmp(r, "i2") && strcmp(r, "ru") && strcmp(r, "sg") && strcmp(r, "us")) return false;
  snprintf(host, cap, "%s.ha.api.io.mi.com", r);
  return true;
}
static bool stored(const char* key, char* out, size_t cap) {
  out[0] = 0;
  int n = bobo_state_get(key, out, cap);
  if (n < 0) {
    out[0] = 0;
    return true;
  }
  if ((size_t)n >= cap) {
    wipe(out, cap);
    return false;
  }
  out[n] = 0;
  return true;
}
static bool save(const char* key, const char* value) {
  if (!io_ready("正在保存账号设置")) return false;
  if (!bobo_state_set(key, value)) return fail("保存失败，请检查存储卡；账号状态未确认，请重试。");
  return true;
}
static bool token_safe(const char* s) {
  size_t n = strlen(s);
  if (!n || n >= MJ_TOKEN_CAP) return false;
  for (; *s; ++s)
    if ((unsigned char)*s <= 32 || (unsigned char)*s >= 127) return false;
  return true;
}
static bool ident(const mj_json* j, int t, char* out, size_t cap) {
  if (t < 0 || t >= j->count) return false;
  bool ok = j->tokens[t].type == JSMN_STRING ? mj_json_string(j, t, out, cap) : mj_json_raw(j, t, out, cap);
  if (!ok || !out[0]) return false;
  for (const char* s = out; *s; ++s)
    if ((unsigned char)*s < 32 || *s == 127) return false;
  if (j->tokens[t].type != JSMN_STRING) {
    for (const char* s = out; *s; ++s)
      if (*s < '0' || *s > '9') return false;
  }
  return true;
}
static bool object(const mj_json* j, int t) { return t >= 0 && t < j->count && j->tokens[t].type == JSMN_OBJECT; }
static bool array(const mj_json* j, int t) { return t >= 0 && t < j->count && j->tokens[t].type == JSMN_ARRAY; }
static bool integer(const mj_json* j, int t, int* out) {
  char b[32], *end;
  if (t < 0 || j->tokens[t].type != JSMN_PRIMITIVE || !mj_json_raw(j, t, b, sizeof(b))) return false;
  const char* p = b;
  if (*p == '-') ++p;
  if (!*p) return false;
  for (; *p; ++p)
    if (*p < '0' || *p > '9') return false;
  double d = strtod(b, &end);
  if (*end || d < -2147483647.0 || d > 2147483647.0) return false;
  *out = (int)d;
  return true;
}
static bool code_is(const mj_json* j, int t, bool accept_one) {
  if (t < 0 || t >= j->count || j->tokens[t].type != JSMN_PRIMITIVE) return false;
  double code = mj_json_number(j, t, -987654321.0);
  return code == 0 || (accept_one && code == 1);
}
static bool optional_flag(const mj_json* j, int obj, const char* key, bool* out) {
  int t = mj_json_key(j, obj, key);
  *out = false;
  if (t < 0) return true;
  if (j->tokens[t].type != JSMN_PRIMITIVE) return false;
  if (mj_json_equal(j, t, "false")) return true;
  if (mj_json_equal(j, t, "true")) {
    *out = true;
    return true;
  }
  return false;
}
static bool parse_business(const char* text, mj_json* j) {
  if (!mj_json_parse(j, text)) return fail("服务器响应格式错误，请重试。");
  if (!object(j, 0) || !code_is(j, mj_json_key(j, 0, "code"), false)) {
    mj_json_free(j);
    return fail("小米云接口返回错误，请检查区域、权限或重新登录。");
  }
  return true;
}

typedef struct {
  char* s;
  size_t n, cap;
  bool ok;
} builder;
static void put(builder* b, const char* fmt, ...) {
  if (!b->ok) return;
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(b->s + b->n, b->cap - b->n, fmt, ap);
  va_end(ap);
  if (n < 0 || (size_t)n >= b->cap - b->n) {
    b->ok = false;
    return;
  }
  b->n += (size_t)n;
}
static void quoted(builder* b, const char* s) {
  put(b, "\"");
  if (!b->ok) return;
  size_t n = mj_json_escape(s, b->s + b->n, b->cap - b->n);
  if ((!n && s[0]) || n >= b->cap - b->n) {
    b->ok = false;
    return;
  }
  b->n += n;
  put(b, "\"");
}

/* Logs contain a fixed phase and numeric status/timing, never caller-supplied text. */
static int http(const char* url, const char* body, bool auth, char** out) {
  *out = NULL;
  if (!secret_queries_allowed()) return -1;
  if (!io_ready("正在连接小米云服务")) return -1;
  if (!bobo_wifi_connected()) {
    fail("网络未连接，请连接 Wi-Fi 后重试。");
    return -1;
  }
  char *response = malloc(MJ_HTTP_CAP), *bearer = NULL;
  if (!response) {
    oom();
    return -1;
  }
  response[0] = 0;
  bobo_header_t h[4] = {{"X-Client-BizId", "haapi"},
                        {"X-Client-AppId", MJ_CLIENT_ID},
                        {"Content-Type", "application/json"},
                        {"Authorization", NULL}};
  if (auth) {
    if (!mj.logged_in || !token_safe(mj.access_token)) {
      free(response);
      fail("尚未登录，请先扫码登录。");
      return -1;
    }
    bearer = malloc(strlen(mj.access_token) + 7);
    if (!bearer) {
      free(response);
      oom();
      return -1;
    }
    strcpy(bearer, "Bearer");
    strcat(bearer, mj.access_token);
    h[3].value = bearer;
  }
  size_t len = 0;
  uint32_t start = bobo_millis();
  int status = bobo_http(body ? "POST" : "GET", url, h, auth ? 4 : 3, body, body ? strlen(body) : 0, response,
                         MJ_HTTP_CAP, &len);
  bobo_log("cloud HTTP %d %lu ms", status, (unsigned long)(bobo_millis() - start));
  secret_free(bearer);
  if (mj_cancelled()) {
    secret_free(response);
    return -1;
  }
  if (len >= MJ_HTTP_CAP - 1) {
    wipe(response, MJ_HTTP_CAP);
    free(response);
    fail("服务器响应过大，已停止读取以避免截断。请重试。");
    return -1;
  }
  response[len] = 0;
  if (status != 200) {
    secret_free(response);
    if (status == 401)
      fail("登录已失效，正在尝试刷新。");
    else if (status < 0)
      fail("连接失败，请检查 Wi-Fi 或稍后重试。");
    else
      fail("小米云服务暂时不可用，请稍后重试。");
    return status;
  }
  *out = response;
  return status;
}

static bool refresh_tokens(void);
bool mj_request(const char* path, const char* body, bool auth, char** out) {
  *out = NULL;
  if (!path || strncmp(path, "/app/", 5) || strchr(path, '?') || strchr(path, '#') || strlen(path) > 160)
    return fail("无效接口地址。");
  char url[256];
  if (!region_host(mj.region, mj.host, sizeof(mj.host))) return fail("服务器区域无效。");
  snprintf(url, sizeof(url), "https://%s%s", mj.host, path);
  for (int attempt = 0; attempt < 2; ++attempt) {
    int status = http(url, body, auth, out);
    if (status == 401 && auth) {
      if (attempt == 0 && refresh_tokens()) continue;
      if (cleanup_pending) return fail(cleanup_error);
      if (mj.logged_in && !mj_logout()) return false;
      if (!secret_queries_allowed()) return false;
      return fail("登录已失效，请重新扫码登录。");
    }
    if (status != 200 || !*out) return false;
    mj_json j;
    if (!parse_business(*out, &j)) {
      secret_free(*out);
      *out = NULL;
      return false;
    }
    mj_json_free(&j);
    mj.error[0] = 0;
    return true;
  }
  return false;
}

bool mj_get_url(const char* url, char** out) {
  *out = NULL;
  /* Public specification requests never carry the account's Authorization. */
  if (!url || (strncmp(url, "https://miot-spec.org/", 22) && strncmp(url, "https://spec.iot.mi.com/", 24)))
    return fail("规格库地址不受支持。");
  if (strchr(url, '#') || strlen(url) > 4096) return fail("规格库地址无效。");
  return http(url, NULL, false, out) == 200 && *out;
}

static bool valid_device_id(const char* s) {
  if (strlen(s) != 39 || strncmp(s, "ha.", 3)) return false;
  for (int i = 3; i < 39; ++i) {
    if (i == 11 || i == 16 || i == 21 || i == 26) {
      if (s[i] != '-') return false;
    } else if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f')))
      return false;
  }
  return true;
}
static void make_state(void) {
  char s[72];
  snprintf(s, sizeof(s), "d=%s", mj.device_id);
  mj_sha1(s, strlen(s), mj.oauth_state);
  wipe(s, sizeof(s));
}
bool mj_prepare_login(char* url, size_t cap) {
  wipe(mj.oauth_state, sizeof(mj.oauth_state));
  if (!url || !cap) return false;
  wipe(url, cap);
  /* Reuse the existing login/retry UI: cleanup precedes even the privacy gate. */
  if (cleanup_pending && !mj_logout()) return false;
  if (!secret_queries_allowed()) return false;
  if (!io_ready("正在准备授权二维码")) return false;
  if (!mj.device_id[0]) {
    if (!(bobo_capabilities() & BOBO_CAP_RANDOM_BYTES)) return fail("固件缺少硬件随机数能力，请升级固件后重试。");
    if (!bobo_wifi_connected()) return fail("请先连接 Wi-Fi，再重试生成登录设备标识。");
    unsigned char bytes[16];
    char hex[33];
    if (!bobo_random_bytes(bytes, sizeof(bytes))) {
      wipe(bytes, sizeof(bytes));
      return fail("硬件随机数不可用，未生成设备标识。请连接 Wi-Fi 后重试。");
    }
    bytes[6] = (bytes[6] & 15) | 0x40;
    bytes[8] = (bytes[8] & 63) | 0x80;
    for (int i = 0; i < 16; ++i) {
      hex[2 * i] = "0123456789abcdef"[bytes[i] >> 4];
      hex[2 * i + 1] = "0123456789abcdef"[bytes[i] & 15];
    }
    hex[32] = 0;
    snprintf(mj.device_id, sizeof(mj.device_id), "ha.%.8s-%.4s-%.4s-%.4s-%.12s", hex, hex + 8, hex + 12, hex + 16,
             hex + 20);
    wipe(bytes, sizeof(bytes));
    wipe(hex, sizeof(hex));
    if (!save("device_id", mj.device_id)) {
      wipe(mj.device_id, sizeof(mj.device_id));
      return false;
    }
  }
  if (!valid_device_id(mj.device_id)) return fail("登录设备标识无效，请检查存储卡。");
  make_state();
  int n = snprintf(url, cap,
                   "https://account.xiaomi.com/oauth2/"
                   "authorize?redirect_uri=http%%3A%%2F%%2Fhomeassistant.local%%3A8123&client_id=" MJ_CLIENT_ID
                   "&response_type=code&device_id=%s&state=%s&skip_confirm=False",
                   mj.device_id, mj.oauth_state);
  if (n < 0 || (size_t)n >= cap) {
    wipe(url, cap);
    wipe(mj.oauth_state, sizeof(mj.oauth_state));
    return fail("授权地址过长。");
  }
  mj.error[0] = 0;
  return true;
}
static int hexval(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}
static bool decode(const char* s, size_t len, char* out, size_t cap) {
  size_t n = 0;
  for (size_t i = 0; i < len; ++i) {
    unsigned char c = (unsigned char)s[i];
    if (c == '%') {
      if (i + 2 >= len || hexval(s[i + 1]) < 0 || hexval(s[i + 2]) < 0) return false;
      c = (unsigned char)(hexval(s[i + 1]) * 16 + hexval(s[i + 2]));
      i += 2;
    } else if (c == '+')
      c = ' ';
    if (c <= 32 || c >= 127 || n + 1 >= cap) return false;
    out[n++] = (char)c;
  }
  out[n] = 0;
  return true;
}
static bool valid_code(const char* s) {
  if (!s) return false;
  size_t n = strlen(s);
  if (!n || n > BOBO_AUTH_CODE_MAX) return false;
  for (; *s; ++s)
    if (!((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || strchr("._~+-/=", *s)))
      return false;
  return true;
}
static bool extract_code(const char* input, char* code, size_t cap) {
  if (!input || !*input || strlen(input) >= BOBO_AUTH_CODE_MAX) return false; /* Reject keyboard truncation. */
  if (strncmp(input, MJ_REDIRECT, strlen(MJ_REDIRECT))) {
    if (!valid_code(input) || strlen(input) >= cap) return false;
    strcpy(code, input);
    return true;
  }
  const char* p = input + strlen(MJ_REDIRECT);
  if (*p == '/') ++p;
  if (*p++ != '?' || !*p || strchr(p, '#')) return false;
  bool got_code = false, got_state = false;
  char key[64], state[41];
  char* value = malloc(BOBO_AUTH_CODE_MAX + 1);
  if (!value) return false;
  bool ok = true;
  while (*p && ok) {
    const char* end = strchr(p, '&');
    if (!end) end = p + strlen(p);
    const char* eq = strchr(p, '=');
    if (!eq || eq >= end || !decode(p, (size_t)(eq - p), key, sizeof(key)) ||
        !decode(eq + 1, (size_t)(end - eq - 1), value, BOBO_AUTH_CODE_MAX + 1)) {
      ok = false;
      break;
    }
    if (!strcmp(key, "code")) {
      if (got_code || !valid_code(value) || strlen(value) >= cap)
        ok = false;
      else {
        strcpy(code, value);
        got_code = true;
      }
    } else if (!strcmp(key, "state")) {
      if (got_state || strlen(value) != 40)
        ok = false;
      else {
        strcpy(state, value);
        got_state = true;
      }
    }
    if (*end && !end[1]) {
      ok = false;
      break;
    }
    p = *end ? end + 1 : end;
  }
  unsigned diff = 0;
  if (got_state)
    for (int i = 0; i < 40; ++i) diff |= (unsigned char)state[i] ^ (unsigned char)mj.oauth_state[i];
  wipe(state, sizeof(state));
  wipe(value, BOBO_AUTH_CODE_MAX + 1);
  free(value);
  return ok && got_code && got_state && !diff;
}

static bool clear_cache(void) {
  if (!io_ready("正在清理设备缓存")) return false;
  bool a = bobo_file_write(CACHE_FILE, "", 0);
  bool b = bobo_file_write(CACHE_TEMP, "", 0);
  return a && b;
}
bool mj_cleanup_pending(void) { return cleanup_pending; }
bool mj_logout(void) {
  wipe(mj.oauth_state, sizeof(mj.oauth_state));
  /* Persist intent where possible, so restart also retries unfinished cleanup. */
  mj_progress("正在退出登录");
  bool ok = bobo_state_set("cleanup_pending", "1");
  /* Hide MCP before clearing credentials. Attempt every removal after errors. */
  const char* keys[] = {"sync_ready", "access_token", "refresh_token", "devices",   "cache_id",
                        "nickname",   "home_id",      "expires_at",    "expires_in"};
  for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i)
    if (!bobo_state_set(keys[i], "")) ok = false;
  wipe(mj.access_token, sizeof(mj.access_token));
  wipe(mj.refresh_token, sizeof(mj.refresh_token));
  mj.logged_in = false;
  mj.cached = false;
  mj.truncated = false;
  mj.home_count = mj.device_count = 0;
  mj.selected_device = -1;
  mj.nickname[0] = mj.home_id[0] = cache_id[0] = 0;
  if (mj.homes) memset(mj.homes, 0, MJ_MAX_HOMES * sizeof(*mj.homes));
  if (mj.devices) memset(mj.devices, 0, MJ_MAX_DEVICES * sizeof(*mj.devices));
  /* Do not free arrays here: an HTTP 401 can invalidate an in-flight operation. */
  if (!clear_cache()) ok = false;
  if (ok && !bobo_state_set("cleanup_pending", "")) ok = false;
  cleanup_pending = !ok;
  bobo_mcp_refresh();
  if (!ok) return fail(cleanup_error);
  mj.error[0] = 0;
  return true;
}
bool mj_set_region(const char* region) {
  char host[48];
  if (!region || !region_host(region, host, sizeof(host))) return fail("不支持此服务器区域。");
  if (!strcmp(region, mj.region)) return true;
  if (!mj_logout()) return false;
  if (!save("region", region) || !save("api_host", host)) return false;
  mj_copy(mj.region, sizeof(mj.region), region);
  mj_copy(mj.host, sizeof(mj.host), host);
  return true;
}

static bool exchange(const char* code, bool refresh) {
  if (!secret_queries_allowed()) return false;
  char *data = calloc(1, 14000), *url = malloc(43000), *text = NULL;
  char *access = calloc(1, MJ_TOKEN_CAP), *renew = calloc(1, MJ_TOKEN_CAP);
  if (!data || !url || !access || !renew) {
    free(data);
    free(url);
    free(access);
    free(renew);
    return oom();
  }
  builder b = {data, 0, 14000, true};
  put(&b, "{\"client_id\":" MJ_CLIENT_ID ",\"redirect_uri\":\"" MJ_REDIRECT "\",");
  if (refresh) {
    put(&b, "\"refresh_token\":");
    quoted(&b, mj.refresh_token);
  } else {
    put(&b, "\"code\":");
    quoted(&b, code);
    put(&b, ",\"device_id\":");
    quoted(&b, mj.device_id);
  }
  put(&b, "}");
  bool ok = b.ok;
  int prefix = snprintf(url, 43000, "https://%s/app/v2/ha/oauth/get_token?data=", mj.host);
  if (!ok || prefix < 0 || !mj_url_encode(data, url + prefix, 43000 - (size_t)prefix)) ok = false;
  if (ok) ok = http(url, NULL, false, &text) == 200 && text;
  mj_json j;
  memset(&j, 0, sizeof(j));
  int seconds = 0;
  if (ok) ok = parse_business(text, &j);
  if (ok) {
    int result = mj_json_key(&j, 0, "result");
    ok = object(&j, result) && mj_json_string(&j, mj_json_key(&j, result, "access_token"), access, MJ_TOKEN_CAP) &&
         mj_json_string(&j, mj_json_key(&j, result, "refresh_token"), renew, MJ_TOKEN_CAP) &&
         integer(&j, mj_json_key(&j, result, "expires_in"), &seconds) && seconds > 0 && token_safe(access) &&
         token_safe(renew);
    if (!ok) fail("授权响应不完整，请重新扫码登录。");
  }
  if (ok) {
    char expires[32];
    snprintf(expires, sizeof(expires), "%d", seconds);
    if (!refresh)
      mj_sha1(access, strlen(access), cache_id); /* Account-session scope; never reusable by a later login. */
    /* Access token is the commit marker. A torn multi-key update fails closed. */
    ok = save("access_token", "") && save("refresh_token", renew) && save("api_host", mj.host) &&
         save("region", mj.region) && save("cache_id", cache_id) && save("expires_at", "") &&
         save("expires_in", expires) && save("access_token", access);
    if (ok) {
      mj_copy(mj.access_token, sizeof(mj.access_token), access);
      mj_copy(mj.refresh_token, sizeof(mj.refresh_token), renew);
      mj.logged_in = true;
      mj.error[0] = 0;
      bobo_mcp_refresh();
    } else {
      /* Never retain mixed credentials, and never hide a failed cleanup. */
      char error[256];
      mj_copy(error, sizeof(error), mj.error);
      if (mj_logout()) mj_copy(mj.error, sizeof(mj.error), error);
    }
  }
  mj_json_free(&j);
  secret_free(text);
  secret_free(data);
  secret_free(url);
  wipe(access, MJ_TOKEN_CAP);
  free(access);
  wipe(renew, MJ_TOKEN_CAP);
  free(renew);
  return ok;
}
static bool refresh_tokens(void) {
  if (!secret_queries_allowed()) return false;
  if (mj_cancelled()) return false;
  if (!token_safe(mj.refresh_token) || !exchange(NULL, true)) {
    if (cleanup_pending) return fail(cleanup_error);
    if ((mj.logged_in || mj.access_token[0] || mj.refresh_token[0]) && !mj_logout()) return false;
    return fail("登录已失效，刷新失败，请重新扫码登录。");
  }
  return true;
}
static void profile(void) {
  if (!secret_queries_allowed()) return;
  char *url = malloc(3 * MJ_TOKEN_CAP + 256), *text = NULL;
  if (!url) return;
  int n = snprintf(url, 3 * MJ_TOKEN_CAP + 256,
                   "https://open.account.xiaomi.com/user/profile?clientId=" MJ_CLIENT_ID "&token=");
  size_t enc = mj_url_encode(mj.access_token, url + n, 3 * MJ_TOKEN_CAP + 256 - (size_t)n);
  if (enc && enc < 3 * MJ_TOKEN_CAP + 256 - (size_t)n && http(url, NULL, false, &text) == 200 && text) {
    mj_json j;
    if (parse_business(text, &j)) {
      int data = mj_json_key(&j, 0, "data");
      if (mj_json_string(&j, mj_json_key(&j, data, "miliaoNick"), mj.nickname, sizeof(mj.nickname)))
        save("nickname", mj.nickname);
      mj_json_free(&j);
    }
  }
  secret_free(url);
  secret_free(text);
  mj.error[0] = 0; /* Nickname is optional, never a login prerequisite. */
}
bool mj_login_code(const char* code) {
  wipe(mj.oauth_state, sizeof(mj.oauth_state));
  if (cleanup_pending && !mj_logout()) return false;
  if (!secret_queries_allowed()) return false;
  if (!valid_device_id(mj.device_id)) return fail("请先生成授权二维码，再输入授权码。");
  if (!valid_code(code)) return fail("授权码无效，请重新扫码或手工输入。");
  if (!mj_logout()) return false;
  bool ok = exchange(code, false);
  if (ok && !mj_cancelled()) profile();
  return ok;
}
bool mj_login(const char* input) {
  wipe(mj.oauth_state, sizeof(mj.oauth_state));
  if (cleanup_pending && !mj_logout()) return false;
  if (!secret_queries_allowed()) return false;
  if (!valid_device_id(mj.device_id)) return fail("请先生成授权二维码，再输入授权码。");
  /* Keep the keyboard's whole-input truncation guard separate from raw inbox codes. */
  char* code = calloc(1, BOBO_AUTH_CODE_MAX + 1); /* >1 KiB must not live on the app task stack. */
  if (!code) return oom();
  make_state();
  bool valid = extract_code(input, code, BOBO_AUTH_CODE_MAX + 1);
  wipe(mj.oauth_state, sizeof(mj.oauth_state));
  bool ok = valid ? mj_login_code(code) : fail("授权码或回跳链接无效。链接须来自本次授权，地址和 state 必须匹配。");
  wipe(code, BOBO_AUTH_CODE_MAX + 1);
  free(code);
  return ok;
}

typedef struct {
  char magic[8];
  uint32_t version, home_count, device_count, payload_hash, header_hash;
  char region[4], account[41];
  uint8_t truncated;
  uint8_t reserved[2];
} cache_header;
static uint32_t header_hash(cache_header* h) {
  uint32_t old = h->header_hash;
  h->header_hash = 0;
  uint32_t hash = mj_hash(h, sizeof(*h));
  h->header_hash = old;
  return hash;
}
static bool terminated(const char* s, size_t cap) {
  for (size_t i = 0; i < cap; ++i)
    if (!s[i]) return true;
  return false;
}
static bool cache_valid(void* buf, int len) {
  if (len < (int)sizeof(cache_header)) return false;
  cache_header* h = buf;
  if (memcmp(h->magic, "MJCACHE3", 8) || h->version != CACHE_VERSION || h->home_count > MJ_MAX_HOMES ||
      h->device_count > MJ_MAX_DEVICES || !terminated(h->region, sizeof(h->region)) ||
      !terminated(h->account, sizeof(h->account)) || strcmp(h->region, mj.region) || !cache_id[0] ||
      strcmp(h->account, cache_id) || h->header_hash != header_hash(h))
    return false;
  size_t payload = h->home_count * sizeof(mj_home) + h->device_count * sizeof(mj_device);
  if ((size_t)len != sizeof(*h) + payload || mj_hash((char*)buf + sizeof(*h), payload) != h->payload_hash) return false;
  mj_home* homes = (mj_home*)(h + 1);
  mj_device* devices = (mj_device*)(homes + h->home_count);
  for (unsigned i = 0; i < h->home_count; ++i)
    if (!terminated(homes[i].id, sizeof(homes[i].id)) || !homes[i].id[0] ||
        !terminated(homes[i].name, sizeof(homes[i].name)))
      return false;
  for (unsigned i = 0; i < h->device_count; ++i) {
    mj_device* d = devices + i;
    if (!terminated(d->did, sizeof(d->did)) || !d->did[0] || !terminated(d->name, sizeof(d->name)) ||
        !terminated(d->urn, sizeof(d->urn)) || !terminated(d->model, sizeof(d->model)) ||
        !terminated(d->home_id, sizeof(d->home_id)) || !terminated(d->room_id, sizeof(d->room_id)) ||
        !terminated(d->room, sizeof(d->room)) || !terminated(d->summary, sizeof(d->summary)))
      return false;
  }
  return true;
}
static void load_cache(void) {
  if (!cache_id[0] || !io_ready("正在读取设备缓存")) return;
  size_t cap = sizeof(cache_header) + MJ_MAX_HOMES * sizeof(mj_home) + MJ_MAX_DEVICES * sizeof(mj_device) + 1;
  void* buf = malloc(cap);
  if (!buf) return;
  int len = bobo_file_read(CACHE_FILE, buf, cap);
  if (cache_valid(buf, len)) {
    cache_header* h = buf;
    mj.home_count = (int)h->home_count;
    mj.device_count = (int)h->device_count;
    memcpy(mj.homes, h + 1, h->home_count * sizeof(mj_home));
    memcpy(mj.devices, (char*)(h + 1) + h->home_count * sizeof(mj_home), h->device_count * sizeof(mj_device));
    mj.truncated = h->truncated != 0;
    mj.cached = true;
    /* Cached cloud values are not live observations. Offline until refresh. */
    for (int i = 0; i < mj.device_count; ++i) {
      mj.devices[i].online = false;
      mj.devices[i].main_valid = false;
      mj.devices[i].main_on = false;
      mj.devices[i].summary[0] = 0;
    }
  }
  free(buf);
}
static bool save_cache(const mj_home* homes, int nh, const mj_device* devices, int nd, bool truncated) {
  if (!io_ready("正在保存设备缓存")) return false;
  size_t len = sizeof(cache_header) + nh * sizeof(mj_home) + nd * sizeof(mj_device);
  char *buf = calloc(1, len), *verify = malloc(len + 1);
  if (!buf || !verify) {
    free(buf);
    free(verify);
    return oom();
  }
  cache_header* h = (cache_header*)buf;
  memcpy(h->magic, "MJCACHE3", 8);
  h->version = CACHE_VERSION;
  h->home_count = (uint32_t)nh;
  h->device_count = (uint32_t)nd;
  mj_copy(h->region, sizeof(h->region), mj.region);
  mj_copy(h->account, sizeof(h->account), cache_id);
  h->truncated = truncated;
  memcpy(h + 1, homes, nh * sizeof(mj_home));
  memcpy((char*)(h + 1) + nh * sizeof(mj_home), devices, nd * sizeof(mj_device));
  h->payload_hash = mj_hash(h + 1, len - sizeof(*h));
  h->header_hash = header_hash(h);
  bool ok = bobo_file_write(CACHE_TEMP, buf, len);
  if (ok && !mj_cancelled())
    ok = cache_valid(verify, bobo_file_read(CACHE_TEMP, verify, len + 1));
  else
    ok = false;
  if (ok && !mj_cancelled())
    ok = bobo_file_write(CACHE_FILE, buf, len);
  else
    ok = false;
  if (ok && !mj_cancelled())
    ok = cache_valid(verify, bobo_file_read(CACHE_FILE, verify, len + 1));
  else
    ok = false;
  free(buf);
  free(verify);
  return ok || fail("设备缓存保存失败，请检查存储卡后重试。");
}
bool mj_init(void) {
  memset(&mj, 0, sizeof(mj));
  cache_id[0] = 0;
  cleanup_pending = false;
  mj.selected_device = -1;
  mj.homes = calloc(MJ_MAX_HOMES, sizeof(mj_home));
  mj.devices = calloc(MJ_MAX_DEVICES, sizeof(mj_device));
  mj.spec = calloc(1, sizeof(mj_spec));
  if (!mj.homes || !mj.devices || !mj.spec) return oom();
  if (!io_ready("正在读取账号设置")) return false;
  if (!stored("region", mj.region, sizeof(mj.region))) return fail("区域设置损坏，请重新选择服务器。");
  if (!mj.region[0]) strcpy(mj.region, "cn");
  if (!region_host(mj.region, mj.host, sizeof(mj.host))) {
    strcpy(mj.region, "cn");
    region_host(mj.region, mj.host, sizeof(mj.host));
    return fail("区域设置无效，请重新选择服务器。");
  }
  if (!stored("device_id", mj.device_id, sizeof(mj.device_id)) || (mj.device_id[0] && !valid_device_id(mj.device_id)))
    return fail("登录设备标识损坏，请检查存储卡。");
  if (mj.device_id[0]) make_state();
  char pending[8], ready[8];
  if (!stored("cleanup_pending", pending, sizeof(pending)) || pending[0]) {
    cleanup_pending = true;
    if (!mj_logout()) return false;
    return fail("上次账号清理已完成，请重新扫码登录。");
  }
  bool valid = stored("access_token", mj.access_token, sizeof(mj.access_token)) &&
               stored("refresh_token", mj.refresh_token, sizeof(mj.refresh_token)) &&
               stored("cache_id", cache_id, sizeof(cache_id)) && stored("home_id", mj.home_id, sizeof(mj.home_id)) &&
               stored("nickname", mj.nickname, sizeof(mj.nickname));
  if (!valid || (mj.access_token[0] && (!token_safe(mj.access_token) || !token_safe(mj.refresh_token) ||
                                        strlen(cache_id) != 40 || !mj.device_id[0]))) {
    if (!mj_logout()) return false;
    return fail("账号设置损坏或不完整，请重新扫码登录。");
  }
  mj.logged_in = mj.access_token[0] != 0;
  if (!save("api_host", mj.host)) {
    mj.logged_in = false;
    return false;
  }
  /* Missing/cleared marker means an interrupted or never-completed sync. */
  if (mj.logged_in && stored("sync_ready", ready, sizeof(ready)) && !strcmp(ready, "1")) load_cache();
  bool found = false;
  for (int i = 0; i < mj.home_count; ++i)
    if (!strcmp(mj.home_id, mj.homes[i].id)) found = true;
  if (!found && mj.home_count) mj_copy(mj.home_id, sizeof(mj.home_id), mj.homes[0].id);
  return true;
}
void mj_free(void) {
  free(mj.homes);
  free(mj.devices);
  free(mj.spec);
  wipe(&mj, sizeof(mj));
  wipe(cache_id, sizeof(cache_id));
  cleanup_pending = false;
}

/* A bounded transient DID/home/room index; cloud updates commit only on success. */
typedef struct {
  char did[80], home[40], room_id[40], room[96];
  bool owned;
} membership;
typedef struct {
  char home[40], id[40], name[96];
} room_entry;
typedef struct {
  mj_home homes[MJ_MAX_HOMES];
  mj_device devices[MJ_MAX_DEVICES];
  bool home_owned[MJ_MAX_HOMES];
  membership map[MJ_MAX_DEVICES];
  room_entry rooms[ROOM_LIMIT];
  int nh, nd, nm, nr;
  bool truncated;
  uint32_t cursors[PAGE_LIMIT];
  int nc;
} sync_job;
static int home_index(sync_job* s, const char* id, const char* name) {
  for (int i = 0; i < s->nh; ++i)
    if (!strcmp(s->homes[i].id, id)) return i;
  if (s->nh >= MJ_MAX_HOMES) {
    s->truncated = true;
    return -1;
  }
  int i = s->nh++;
  mj_copy(s->homes[i].id, sizeof(s->homes[i].id), id);
  mj_copy(s->homes[i].name, sizeof(s->homes[i].name), name && *name ? name : "未命名家庭");
  return i;
}
static int map_index(sync_job* s, const char* did) {
  for (int i = 0; i < s->nm; ++i)
    if (!strcmp(s->map[i].did, did)) return i;
  if (s->nm >= MJ_MAX_DEVICES) {
    s->truncated = true;
    return -1;
  }
  int i = s->nm++;
  mj_copy(s->map[i].did, sizeof(s->map[i].did), did);
  return i;
}
static void map_dids(sync_job* s, const mj_json* j, int arr, const char* home, const char* room, const char* name,
                     bool owned) {
  if (!array(j, arr)) return;
  int t = arr + 1, end = mj_json_skip(j, arr);
  while (t < end) {
    char did[80];
    if (ident(j, t, did, sizeof(did))) {
      int n = map_index(s, did);
      if (n >= 0) {
        membership* m = s->map + n;
        /* Priority is explicit and survives get_dev_room_page: an owned DID
         * arriving later replaces shared membership, including the old room. */
        if (!m->home[0] || (owned && !m->owned) || !strcmp(m->home, home)) {
          if (strcmp(m->home, home) || (owned && !m->owned)) m->room_id[0] = m->room[0] = 0;
          mj_copy(m->home, sizeof(m->home), home);
          m->owned = m->owned || owned;
          if (room && *room) {
            mj_copy(m->room_id, sizeof(m->room_id), room);
            mj_copy(m->room, sizeof(m->room), name);
          }
        }
      }
    } else
      s->truncated = true;
    t = mj_json_skip(j, t);
  }
}
static void parse_home(sync_job* s, const mj_json* j, int t, bool page, bool owned) {
  char id[40], name[96];
  if (!object(j, t) || !ident(j, mj_json_key(j, t, "id"), id, sizeof(id))) {
    s->truncated = true;
    return;
  }
  name[0] = 0;
  mj_json_string(j, mj_json_key(j, t, "name"), name, sizeof(name));
  int hi = -1;
  for (int i = 0; i < s->nh; ++i)
    if (!strcmp(s->homes[i].id, id)) hi = i;
  if (hi < 0 && !page) hi = home_index(s, id, name);
  if (hi < 0) {
    s->truncated = true;
    return;
  }
  if (!page && owned) s->home_owned[hi] = true;
  owned = s->home_owned[hi];
  map_dids(s, j, mj_json_key(j, t, "dids"), id, NULL, NULL, owned);
  int rooms = mj_json_key(j, t, "roomlist");
  if (!array(j, rooms)) return;
  int r = rooms + 1, end = mj_json_skip(j, rooms);
  while (r < end) {
    char rid[40], rname[96];
    rname[0] = 0;
    if (object(j, r) && ident(j, mj_json_key(j, r, "id"), rid, sizeof(rid))) {
      mj_json_string(j, mj_json_key(j, r, "name"), rname, sizeof(rname));
      int ri = -1;
      for (int k = 0; k < s->nr; ++k)
        if (!strcmp(s->rooms[k].id, rid) && !strcmp(s->rooms[k].home, id)) {
          ri = k;
          break;
        }
      if (ri >= 0 && !rname[0]) mj_copy(rname, sizeof(rname), s->rooms[ri].name);
      if (ri < 0 && s->nr < ROOM_LIMIT) {
        room_entry* e = &s->rooms[s->nr++];
        mj_copy(e->home, sizeof(e->home), id);
        mj_copy(e->id, sizeof(e->id), rid);
        mj_copy(e->name, sizeof(e->name), rname);
      } else if (ri < 0)
        s->truncated = true;
      map_dids(s, j, mj_json_key(j, r, "dids"), id, rid, rname, owned);
    } else
      s->truncated = true;
    r = mj_json_skip(j, r);
  }
}
static void home_array(sync_job* s, const mj_json* j, int arr, bool page, bool owned) {
  if (!array(j, arr)) return;
  for (int t = arr + 1, end = mj_json_skip(j, arr); t < end; t = mj_json_skip(j, t)) parse_home(s, j, t, page, owned);
}
static bool cursor_new(sync_job* s, const char* cursor) {
  if (!cursor[0] || s->nc >= PAGE_LIMIT) return fail("云端分页游标异常，已停止同步。请重试。");
  uint32_t h = mj_hash(cursor, strlen(cursor));
  for (int i = 0; i < s->nc; ++i)
    if (s->cursors[i] == h) return fail("云端返回重复分页游标，已停止同步。");
  s->cursors[s->nc++] = h;
  return true;
}
static bool sync_homes(sync_job* s) {
  char cursor[80] = "", body[256];
  bool more = true, first = true;
  s->nc = 0;
  while (more && !mj_cancelled()) {
    const char* path = first ? "/app/v2/homeroom/gethome" : "/app/v2/homeroom/get_dev_room_page";
    if (first)
      strcpy(body, "{\"limit\":150,\"fetch_share\":true,\"fetch_share_dev\":true,\"plat_form\":0,\"app_ver\":9}");
    else {
      builder b = {body, 0, sizeof(body), true};
      put(&b, "{\"start_id\":");
      quoted(&b, cursor);
      put(&b, ",\"limit\":150}");
      if (!b.ok) return false;
    }
    char* text = NULL;
    if (!mj_request(path, body, true, &text)) return false;
    mj_json j;
    if (!mj_json_parse(&j, text)) {
      free(text);
      return fail("家庭列表解析失败。");
    }
    int result = mj_json_key(&j, 0, "result");
    bool ok = object(&j, result);
    if (ok) {
      if (first) {
        int list = mj_json_key(&j, result, "homelist"), shares = mj_json_key(&j, result, "share_home_list");
        ok = array(&j, list);
        if (ok) {
          home_array(s, &j, list, false, true);
          home_array(s, &j, shares, false, false);
        }
      } else {
        int list = mj_json_key(&j, result, "info");
        ok = array(&j, list);
        if (ok) home_array(s, &j, list, true, false);
      }
      if (!optional_flag(&j, result, "has_more", &more)) ok = false;
      if (ok && more)
        ok = ident(&j, mj_json_key(&j, result, "max_id"), cursor, sizeof(cursor)) && cursor_new(s, cursor);
    }
    mj_json_free(&j);
    free(text);
    if (!ok) return fail("家庭列表或分页数据无效，请重试。");
    first = false;
  }
  return !mj_cancelled();
}
static void parse_device(sync_job* s, const mj_json* j, int t) {
  char did[80];
  if (!object(j, t) || !ident(j, mj_json_key(j, t, "did"), did, sizeof(did))) {
    s->truncated = true;
    return;
  }
  for (int i = 0; i < s->nd; ++i)
    if (!strcmp(s->devices[i].did, did)) return;
  if (s->nd >= MJ_MAX_DEVICES) {
    s->truncated = true;
    return;
  }
  mj_device* d = &s->devices[s->nd];
  memset(d, 0, sizeof(*d));
  mj_copy(d->did, sizeof(d->did), did);
  if (!mj_json_string(j, mj_json_key(j, t, "name"), d->name, sizeof(d->name)))
    mj_copy(d->name, sizeof(d->name), "未命名设备");
  if (!mj_json_string(j, mj_json_key(j, t, "spec_type"), d->urn, sizeof(d->urn))) d->urn[0] = 0;
  mj_json_string(j, mj_json_key(j, t, "model"), d->model, sizeof(d->model));
  d->online = mj_json_bool(j, mj_json_key(j, t, "isOnline"), false);
  for (int i = 0; i < s->nm; ++i)
    if (!strcmp(s->map[i].did, did)) {
      mj_copy(d->home_id, sizeof(d->home_id), s->map[i].home);
      mj_copy(d->room_id, sizeof(d->room_id), s->map[i].room_id);
      mj_copy(d->room, sizeof(d->room), s->map[i].room);
      break;
    }
  if (!d->home_id[0]) {
    int owner = mj_json_key(j, t, "owner");
    char uid[80] = "", name[96] = "共享设备", hid[40];
    ident(j, mj_json_key(j, owner, "userid"), uid, sizeof(uid));
    if (uid[0]) {
      char nick[72];
      if (mj_json_string(j, mj_json_key(j, owner, "nickname"), nick, sizeof(nick)))
        snprintf(name, sizeof(name), "共享 · %s", nick);
      snprintf(hid, sizeof(hid), "shared-%08lx", (unsigned long)mj_hash(uid, strlen(uid)));
    } else
      strcpy(hid, "shared-independent");
    if (home_index(s, hid, name) < 0) return;
    mj_copy(d->home_id, sizeof(d->home_id), hid);
  }
  ++s->nd;
}
static bool sync_device_batch(sync_job* s, int start, int count) {
  char* body = malloc(100000);
  if (!body) return oom();
  char cursor[80] = "";
  bool more = true, ok = true;
  s->nc = 0;
  while (more && ok && !mj_cancelled()) {
    builder b = {body, 0, 100000, true};
    put(&b, "{\"limit\":200,\"get_split_device\":true,\"get_third_device\":true,\"dids\":[");
    for (int i = 0; i < count; ++i) {
      if (i) put(&b, ",");
      quoted(&b, s->map[start + i].did);
    }
    put(&b, "]");
    if (cursor[0]) {
      put(&b, ",\"start_did\":");
      quoted(&b, cursor);
    }
    put(&b, "}");
    char* text = NULL;
    ok = b.ok && mj_request("/app/v2/home/device_list_page", body, true, &text);
    if (!ok) break;
    mj_json j;
    if (!mj_json_parse(&j, text)) {
      free(text);
      ok = fail("设备列表解析失败。");
      break;
    }
    int result = mj_json_key(&j, 0, "result"), list = mj_json_key(&j, result, "list");
    ok = object(&j, result) && array(&j, list);
    if (ok) {
      for (int t = list + 1, end = mj_json_skip(&j, list); t < end; t = mj_json_skip(&j, t)) parse_device(s, &j, t);
      if (!optional_flag(&j, result, "has_more", &more)) ok = false;
      if (more)
        ok = ident(&j, mj_json_key(&j, result, "next_start_did"), cursor, sizeof(cursor)) && cursor_new(s, cursor);
    }
    mj_json_free(&j);
    free(text);
    if (!ok) fail("设备列表或分页数据无效，请重试。");
  }
  free(body);
  return ok && !mj_cancelled();
}
static int device_compare(const void* a, const void* b) {
  const mj_device *x = a, *y = b;
  int n = strcmp(x->home_id, y->home_id);
  if (n) return n;
  n = strcmp(x->room, y->room);
  if (n) return n;
  n = strcmp(x->room_id, y->room_id);
  if (n) return n;
  n = strcmp(x->name, y->name);
  return n ? n : strcmp(x->did, y->did);
}
static char* build_device_table(const mj_home* homes, int nh, const mj_device* devices, int nd);
typedef struct {
  char home_id[40], table[4097], ready[8];
  unsigned char* cache;
  size_t cache_len;
} sync_snapshot;
static sync_snapshot* snapshot_sync(void) {
  if (!io_ready("正在准备同步事务")) return NULL;
  sync_snapshot* old = calloc(1, sizeof(*old));
  if (!old) {
    oom();
    return NULL;
  }
  if (!stored("home_id", old->home_id, sizeof(old->home_id)) || !stored("devices", old->table, sizeof(old->table)) ||
      !stored("sync_ready", old->ready, sizeof(old->ready))) {
    free(old);
    fail("原有设备状态损坏，未修改当前列表；请先退出登录清理。");
    return NULL;
  }
  size_t cap = sizeof(cache_header) + MJ_MAX_HOMES * sizeof(mj_home) + MJ_MAX_DEVICES * sizeof(mj_device) + 1;
  old->cache = malloc(cap);
  if (!old->cache) {
    free(old);
    oom();
    return NULL;
  }
  int len = bobo_file_read(CACHE_FILE, old->cache, cap);
  if (cache_valid(old->cache, len))
    old->cache_len = (size_t)len;
  else
    old->ready[0] = 0; /* Do not reactivate a previously invalid cache. */
  return old;
}
static bool rollback_sync(const sync_snapshot* old) {
  /* Bounded cleanup is deliberately not skipped after EXIT. No further HTTP.
   * Even if a state write reported failure after writing, hide MCP first. */
  mj_progress("正在恢复同步前的设备状态");
  bool ok = bobo_state_set("sync_ready", "");
  bool cache_ok = bobo_file_write(CACHE_FILE, old->cache, old->cache_len);
  unsigned char* verify = malloc(old->cache_len + 1);
  if (!verify)
    cache_ok = false;
  else {
    int n = bobo_file_read(CACHE_FILE, verify, old->cache_len + 1);
    if (n < 0 || (size_t)n != old->cache_len || memcmp(verify, old->cache, old->cache_len)) cache_ok = false;
    free(verify);
  }
  if (!cache_ok) ok = false;
  if (!bobo_file_write(CACHE_TEMP, "", 0)) ok = false;
  if (!bobo_state_set("home_id", old->home_id)) ok = false;
  if (!bobo_state_set("devices", old->table)) ok = false;
  if (ok && !bobo_state_set("sync_ready", old->ready)) ok = false;
  if (!ok) {
    /* Do not serve any partially restored snapshot after a failed rollback.
     * Missing sync_ready also makes mj_init ignore residual cache bytes. */
    bool invalidated = bobo_state_set("sync_ready", "");
    if (!bobo_state_set("devices", "")) invalidated = false;
    if (!bobo_state_set("home_id", "")) invalidated = false;
    if (!bobo_file_write(CACHE_FILE, "", 0)) invalidated = false;
    if (!bobo_file_write(CACHE_TEMP, "", 0)) invalidated = false;
    if (invalidated)
      fail("同步未提交，旧列表已保留；持久化恢复失败，已禁用 AI 并作废缓存，请重新同步。");
    else
      fail("同步未提交，旧列表已保留，但持久化清理未完成；请检查存储卡后重试同步，请勿使用 AI 控制。");
  }
  bobo_mcp_refresh();
  return ok;
}
static bool commit_sync(sync_job* s) {
  char home_id[40];
  mj_copy(home_id, sizeof(home_id), mj.home_id);
  bool found = false;
  for (int i = 0; i < s->nh; ++i)
    if (!strcmp(home_id, s->homes[i].id)) found = true;
  if (!found) mj_copy(home_id, sizeof(home_id), s->nh ? s->homes[0].id : "");
  char* table = build_device_table(s->homes, s->nh, s->devices, s->nd);
  if (!table) return false;
  sync_snapshot* old = snapshot_sync();
  if (!old) {
    free(table);
    return false;
  }
  bool ok = save("sync_ready", "");
  if (ok) {
    bobo_mcp_refresh();
    ok = save("home_id", home_id) && save_cache(s->homes, s->nh, s->devices, s->nd, s->truncated) &&
         save("devices", table) && save("sync_ready", "1");
  }
  /* A failed barrier write can itself have taken effect. Restore even then. */
  if (!ok && rollback_sync(old)) fail("同步未提交，旧列表、家庭、缓存和 AI 摘要已恢复；请检查存储卡后重试。");
  if (ok) {
    /* THE COMMIT POINT: all durable artifacts and the marker have succeeded.
     * Until here the UI's arrays, selection and spec are byte-for-byte intact.
     * No I/O/cancellation check is allowed between commit and the RAM swap. */
    memcpy(mj.homes, s->homes, s->nh * sizeof(mj_home));
    memcpy(mj.devices, s->devices, s->nd * sizeof(mj_device));
    mj.home_count = s->nh;
    mj.device_count = s->nd;
    mj.truncated = s->truncated;
    mj_copy(mj.home_id, sizeof(mj.home_id), home_id);
    mj.cached = false;
    mj.selected_device = -1;
    memset(mj.spec, 0, sizeof(*mj.spec));
    mj.error[0] = 0;
    bobo_mcp_refresh();
  }
  free(old->cache);
  free(old);
  free(table);
  return ok;
}
bool mj_sync(void) {
  if (!mj.logged_in) return fail("请先扫码登录。");
  if (!io_ready("正在同步家庭、房间与设备")) return false;
  sync_job* s = calloc(1, sizeof(*s));
  if (!s) return oom();
  bool ok = sync_homes(s);
  for (int start = 0; ok && start < s->nm; start += BATCH_LIMIT) {
    int n = s->nm - start;
    if (n > BATCH_LIMIT) n = BATCH_LIMIT;
    ok = sync_device_batch(s, start, n);
  }
  /* Empty dids also discovers independently shared devices not in a home. */
  if (ok) ok = sync_device_batch(s, 0, 0);
  if (ok && !mj_cancelled()) {
    qsort(s->devices, (size_t)s->nd, sizeof(mj_device), device_compare);
    ok = commit_sync(s);
  } else
    ok = false;
  free(s);
  return ok;
}
bool mj_select_home(int index) {
  if (index < 0 || index >= mj.home_count) return fail("家庭不存在，请重新同步。");
  if (!save("home_id", mj.homes[index].id)) return false;
  mj_copy(mj.home_id, sizeof(mj.home_id), mj.homes[index].id);
  return true;
}

static double magnitude(double n) { return n < 0 ? -n : n; }
static bool number_literal(const char* text, double* value) {
  char* end;
  *value = strtod(text, &end);
  return end != text && !*end && *value == *value && *value <= DBL_MAX && *value >= -DBL_MAX;
}
static bool numeric_format(const mj_prop* p, double v) {
  if (!strcmp(p->format, "float")) return v >= -FLT_MAX && v <= FLT_MAX;
  if (!strcmp(p->format, "double")) return true;
  double min = -2147483648.0, max = 2147483647.0;
  if (!strcmp(p->format, "uint8")) {
    min = 0;
    max = 255;
  } else if (!strcmp(p->format, "uint16")) {
    min = 0;
    max = 65535;
  } else if (!strcmp(p->format, "uint32")) {
    min = 0;
    max = 4294967295.0;
  } else if (!strcmp(p->format, "int8")) {
    min = -128;
    max = 127;
  } else if (!strcmp(p->format, "int16")) {
    min = -32768;
    max = 32767;
  } else if (strcmp(p->format, "int32") && strcmp(p->format, "int"))
    return false;
  return v >= min && v <= max && v == (double)(int64_t)v;
}
static bool wide_integer(const mj_prop* p, const char* text) {
  bool negative = *text == '-';
  if (!strcmp(p->format, "uint64") && negative) return false;
  if (negative) ++text;
  size_t n = strlen(text);
  if (!n) return false;
  for (size_t i = 0; i < n; ++i)
    if (text[i] < '0' || text[i] > '9') return false;
  const char* limit = !strcmp(p->format, "uint64") ? "18446744073709551615"
                      : negative                   ? "9223372036854775808"
                                                   : "9223372036854775807";
  return n < strlen(limit) || (n == strlen(limit) && strcmp(text, limit) <= 0);
}
static bool values_equal(const mj_prop* p, const char* a, const char* b) {
  if (!strcmp(p->format, "int64") || !strcmp(p->format, "uint64")) return !strcmp(a, b);
  if (p->numeric) {
    double x, y;
    if (!number_literal(a, &x) || !number_literal(b, &y)) return false;
    double tolerance = (!strcmp(p->format, "float") || !strcmp(p->format, "double")) ? 0.000001 : 0;
    return magnitude(x - y) <= tolerance;
  }
  if (!strcmp(a, b)) return true;
  if (!strcmp(p->format, "string") || !strcmp(p->format, "str")) {
    mj_json ja, jb;
    memset(&ja, 0, sizeof(ja));
    memset(&jb, 0, sizeof(jb));
    char x[128], y[128];
    bool eq = mj_json_parse(&ja, a) && mj_json_parse(&jb, b) && mj_json_string(&ja, 0, x, sizeof(x)) &&
              mj_json_string(&jb, 0, y, sizeof(y)) && !strcmp(x, y);
    mj_json_free(&ja);
    mj_json_free(&jb);
    return eq;
  }
  return false;
}
static bool value_valid(const mj_prop* p, const char* text, bool writing) {
  if (!text || !*text || strlen(text) >= sizeof(p->value)) return false;
  mj_json j;
  if (!mj_json_parse(&j, text)) return false;
  bool ok = j.count == 1;
  double v = 0;
  if (p->is_bool)
    ok = ok && j.tokens[0].type == JSMN_PRIMITIVE && (!strcmp(text, "true") || !strcmp(text, "false"));
  else if (p->numeric) {
    bool wide = !strcmp(p->format, "int64") || !strcmp(p->format, "uint64");
    ok = ok && j.tokens[0].type == JSMN_PRIMITIVE && number_literal(text, &v) &&
         (wide ? wide_integer(p, text) : numeric_format(p, v));
    if (ok && wide && writing && p->has_range && magnitude(v) > 9007199254740991.0) ok = false;
  } else if (!strcmp(p->format, "string") || !strcmp(p->format, "str"))
    ok = ok && j.tokens[0].type == JSMN_STRING;
  else
    ok = false;
  mj_json_free(&j);
  if (!ok || !writing) return ok;
  if (p->has_range) {
    if (!p->numeric || !(p->min >= -DBL_MAX && p->min <= DBL_MAX) || !(p->max >= -DBL_MAX && p->max <= DBL_MAX) ||
        !(p->step > 0 && p->step <= DBL_MAX) || p->min > p->max || v < p->min || v > p->max)
      return false;
    double steps = (v - p->min) / p->step;
    if (steps != steps || steps < 0 || steps > 9000000000000000.0) return false;
    double rounded = (double)(int64_t)(steps + 0.5);
    if (magnitude(steps - rounded) > 0.00001) return false;
  }
  if (p->choice_count) {
    for (int i = 0; i < p->choice_count; ++i)
      if (values_equal(p, text, p->choices[i].value)) return true;
    return false;
  }
  return true;
}
static bool item_matches(const mj_json* j, int item, const mj_device* d, int siid, int piid) {
  char did[80];
  int si, pi;
  return object(j, item) && ident(j, mj_json_key(j, item, "did"), did, sizeof(did)) && !strcmp(did, d->did) &&
         integer(j, mj_json_key(j, item, "siid"), &si) && si == siid && integer(j, mj_json_key(j, item, "piid"), &pi) &&
         pi == piid;
}
/* Set when read_props got an answer but no usable value (not a network or auth error). */
static bool props_unreadable;
static bool read_props(mj_device* d, mj_spec* spec) {
  props_unreadable = false;
  for (int i = 0; i < spec->prop_count; ++i) {
    spec->props[i].valid = false;
    spec->props[i].value[0] = 0;
  }
  d->main_valid = false;
  d->summary[0] = 0;
  if (!d->online) return fail("设备离线，暂时无法读取或控制。请重新同步在线状态。");
  char* body = malloc(24000);
  if (!body) return oom();
  builder b = {body, 0, 24000, true};
  put(&b, "{\"datasource\":1,\"params\":[");
  int total = 0;
  for (int i = 0; i < spec->prop_count; ++i) {
    mj_prop* p = spec->props + i;
    if (!p->readable) continue;
    if (total++) put(&b, ",");
    put(&b, "{\"did\":");
    quoted(&b, d->did);
    put(&b, ",\"siid\":%d,\"piid\":%d}", p->siid, p->piid);
  }
  put(&b, "]}");
  if (!total) {
    free(body);
    mj_spec_summary(d, spec);
    return true;
  }
  char* text = NULL;
  bool ok = b.ok && mj_request("/app/v2/miotspec/prop/get", body, true, &text);
  free(body);
  if (!ok) return false;
  mj_json j;
  if (!mj_json_parse(&j, text)) {
    free(text);
    return fail("设备状态解析失败。");
  }
  int result = mj_json_key(&j, 0, "result"), valid = 0;
  if (array(&j, result)) {
    for (int i = 0; i < spec->prop_count; ++i) {
      mj_prop* p = spec->props + i;
      if (!p->readable) continue;
      bool found = false, duplicate = false;
      for (int t = result + 1, end = mj_json_skip(&j, result); t < end; t = mj_json_skip(&j, t)) {
        if (!item_matches(&j, t, d, p->siid, p->piid)) continue;
        if (found) {
          duplicate = true;
          break;
        }
        found = true;
        int code = mj_json_key(&j, t, "code");
        if (code >= 0 && !code_is(&j, code, false)) continue;
        if (mj_json_raw(&j, mj_json_key(&j, t, "value"), p->value, sizeof(p->value)) && value_valid(p, p->value, false))
          p->valid = true;
      }
      if (duplicate) p->valid = false;
      if (p->valid)
        ++valid;
      else
        p->value[0] = 0;
    }
  }
  mj_json_free(&j);
  free(text);
  mj_spec_summary(d, spec);
  if (!valid) props_unreadable = true;
  return valid > 0 || fail("未读到有效设备状态，请刷新或检查设备是否在线。");
}
bool mj_open_device(int index) {
  if (index < 0 || index >= mj.device_count) return fail("设备不存在，请重新同步。");
  mj_device* d = &mj.devices[index];
  if (!d->urn[0]) return fail("此设备没有 MIoT 规格，暂不支持操作。");
  if (!io_ready("正在加载设备规格")) return false;
  if (!mj_load_spec(d->urn, mj.spec)) return false;
  mj.selected_device = index;
  if (!d->online) {
    mj_spec_summary(d, mj.spec);
    mj.error[0] = 0;
    return true;
  }
  return mj_refresh_device();
}
bool mj_refresh_device(void) {
  if (mj.selected_device < 0 || mj.selected_device >= mj.device_count || !mj.spec) return fail("请先打开设备。");
  return read_props(&mj.devices[mj.selected_device], mj.spec);
}
bool mj_refresh_overview(int start, int count) {
  if (start < 0 || count < 0 || start > mj.device_count || count > mj.device_count - start)
    return fail("设备页范围无效。");
  if (!count) return true;
  if (mj.cached) return fail("当前为离线缓存，点击设置中的重新同步设备以更新在线状态。");
  /* Do not let optional-spec fallback hide the mandatory firmware-upgrade prompt. */
  if (!secret_queries_allowed()) return false;
  if (!io_ready("正在读取本页设备状态")) return false;
  mj_spec* spec = malloc(sizeof(*spec));
  if (!spec) return oom();
  bool ok = true;
  char first_error[256] = "";
  /* UI pages contain at most a handful of rows; bound external callers too. */
  int end = start + count;
  if (count > 12) {
    end = start + 12;
    mj.truncated = true;
  }
  for (int i = start; i < end && !mj_cancelled(); ++i) {
    mj_device* d = &mj.devices[i];
    d->main_valid = false;
    d->summary[0] = 0;
    if (!d->online || !d->urn[0]) continue;
    if (!mj_load_spec(d->urn, spec)) {
      /* One unavailable model/optional metadata must not discard the page. */
      mj_copy(d->summary, sizeof(d->summary), "规格暂不可用");
      mj.error[0] = 0;
      continue;
    }
    if (!read_props(d, spec)) {
      if (props_unreadable && mj.logged_in) {
        /* Like a missing spec: mark this row and keep the rest of the page. */
        mj_copy(d->summary, sizeof(d->summary), "状态暂不可读");
        mj.error[0] = 0;
        continue;
      }
      ok = false;
      if (!first_error[0]) mj_copy(first_error, sizeof(first_error), mj.error);
      if (!mj.logged_in) break;
    }
  }
  if (ok)
    mj.error[0] = 0;
  else
    mj_copy(mj.error, sizeof(mj.error), first_error);
  free(spec);
  return ok && !mj_cancelled();
}
static void invalidate_live(mj_device* d, mj_spec* s) {
  d->main_valid = false;
  d->main_on = false;
  d->summary[0] = 0;
  for (int i = 0; i < s->prop_count; ++i) {
    s->props[i].valid = false;
    s->props[i].value[0] = 0;
  }
}
static bool ack_identity(const mj_json* j, int item, const mj_device* d, int siid, int iid, bool action) {
  int t = mj_json_key(j, item, "did");
  char did[80];
  int v;
  if (t >= 0 && (!ident(j, t, did, sizeof(did)) || strcmp(did, d->did))) return false;
  t = mj_json_key(j, item, "siid");
  if (t >= 0 && (!integer(j, t, &v) || v != siid)) return false;
  t = mj_json_key(j, item, action ? "aiid" : "piid");
  return t < 0 || (integer(j, t, &v) && v == iid);
}
bool mj_set_property(int index, const char* json_value) {
  if (!mj.spec || mj.selected_device < 0 || mj.selected_device >= mj.device_count || index < 0 ||
      index >= mj.spec->prop_count)
    return fail("属性不存在，请重新打开设备。");
  mj_device* d = &mj.devices[mj.selected_device];
  mj_prop* p = &mj.spec->props[index];
  if (!d->online) return fail("设备离线，暂不可控制。");
  if (!p->writable || !p->readable) return fail("此属性无法写入或不能读回确认，暂不支持控制。");
  if (!value_valid(p, json_value, true)) return fail("属性值类型、范围、步长或枚举不符，已取消操作。");
  char desired[128];
  mj_copy(desired, sizeof(desired), json_value);
  char* body = malloc(1024);
  if (!body) return oom();
  builder b = {body, 0, 1024, true};
  put(&b, "{\"params\":[{\"did\":");
  quoted(&b, d->did);
  put(&b, ",\"siid\":%d,\"piid\":%d,\"value\":%s}]}", p->siid, p->piid, desired);
  invalidate_live(d, mj.spec);
  char* text = NULL;
  bool ok = b.ok && mj_request("/app/v2/miotspec/prop/set", body, true, &text);
  free(body);
  if (!ok) {
    p->valid = false;
    d->main_valid = false;
    d->summary[0] = 0;
    return false;
  }
  mj_json j;
  if (!mj_json_parse(&j, text)) {
    free(text);
    p->valid = false;
    return fail("控制响应解析失败，请刷新确认，勿重复提交。");
  }
  int result = mj_json_key(&j, 0, "result"), item = mj_json_at(&j, result, 0);
  ok = array(&j, result) && object(&j, item) && code_is(&j, mj_json_key(&j, item, "code"), true);
  if (ok) ok = ack_identity(&j, item, d, p->siid, p->piid, false);
  mj_json_free(&j);
  free(text);
  if (!ok) {
    p->valid = false;
    d->main_valid = false;
    d->summary[0] = 0;
    return fail("设备未接受控制，请刷新确认；不会自动重复操作。");
  }
  if (!mj_refresh_device()) return fail("控制请求已接受，但未能读回确认。请刷新状态，勿重复提交。");
  if (!p->valid || !values_equal(p, desired, p->value))
    return fail("控制请求已接受，但读回状态与目标不一致。请刷新确认。");
  return true;
}
bool mj_run_action(int index) {
  if (!mj.spec || mj.selected_device < 0 || mj.selected_device >= mj.device_count || index < 0 ||
      index >= mj.spec->action_count)
    return fail("操作不存在，请重新打开设备。");
  mj_device* d = &mj.devices[mj.selected_device];
  mj_action* a = &mj.spec->actions[index];
  if (!d->online) return fail("设备离线，暂不可控制。");
  if (a->input_count) return fail("此操作需要参数，暂不支持触摸执行。");
  char* body = malloc(1024);
  if (!body) return oom();
  builder b = {body, 0, 1024, true};
  put(&b, "{\"params\":{\"did\":");
  quoted(&b, d->did);
  put(&b, ",\"siid\":%d,\"aiid\":%d,\"in\":[]}}", a->siid, a->aiid);
  invalidate_live(d, mj.spec);
  char* text = NULL;
  bool ok = b.ok && mj_request("/app/v2/miotspec/action", body, true, &text);
  free(body);
  if (!ok) return false;
  mj_json j;
  if (!mj_json_parse(&j, text)) {
    free(text);
    return fail("操作响应解析失败，请刷新状态，勿重复执行。");
  }
  int result = mj_json_key(&j, 0, "result");
  ok = object(&j, result) && code_is(&j, mj_json_key(&j, result, "code"), true) &&
       ack_identity(&j, result, d, a->siid, a->aiid, true);
  mj_json_free(&j);
  free(text);
  if (!ok) return fail("设备未接受操作，请刷新状态；不会自动重试。");
  int readable = 0;
  for (int i = 0; i < mj.spec->prop_count; ++i) readable += mj.spec->props[i].readable;
  if (!readable || !mj_refresh_device())
    return fail("操作请求已接受，但无有效状态可读回确认。请在米家 App 中确认，勿重复执行。");
  /* This confirms a fresh read, not that an action reached a particular target. */
  return true;
}
bool mj_toggle_device(int index) {
  if (index < 0 || index >= mj.device_count || !mj.devices[index].online) return fail("设备离线或不存在，暂不可控制。");
  const mj_device* d = &mj.devices[index];
  /* Bind the gesture to the switch actually rendered on HOME, not whichever
   * on-property happens to be readable after this refresh. */
  int siid = d->main_siid, piid = d->main_piid;
  if (!d->main_bool || !d->main_valid || siid <= 0 || piid <= 0)
    return fail("首页开关状态未知，请先刷新或进入详情操作。");
  if (!mj_open_device(index)) return false;
  for (int i = 0; i < mj.spec->prop_count; ++i) {
    mj_prop* p = &mj.spec->props[i];
    if (p->siid != siid || p->piid != piid) continue;
    if (p->is_bool && p->writable && p->readable && p->valid)
      return mj_set_property(i, !strcmp(p->value, "true") ? "false" : "true");
    break;
  }
  return fail("首页所示开关未能读回确认，已取消切换；请进入详情操作。");
}

static bool likely_control(const mj_device* d) {
  const char* words[] = {
      ":light:", ":switch:", ":outlet:", ":air-conditioner:", ":thermostat:", ":curtain:", ":fan:", ":air-purifier:"};
  for (unsigned i = 0; i < sizeof(words) / sizeof(words[0]); ++i)
    if (strstr(d->urn, words[i])) return true;
  return false;
}
static void table_prop(builder* b, const mj_prop* p) {
  put(b, " ");
  quoted(b, p->name);
  put(b, "=%d.%d(format=%s,unit=", p->siid, p->piid, p->format);
  quoted(b, p->unit[0] ? p->unit : "none");
  if (p->choice_count) {
    put(b, ",enum:");
    for (int k = 0; k < p->choice_count; ++k) {
      put(b, "%s%s:", k ? "," : "", p->choices[k].value);
      quoted(b, p->choices[k].label);
    }
  }
  if (p->has_range) put(b, ",range=%.9g..%.9g,step=%.9g", p->min, p->max, p->step);
  put(b, p->writable ? ",读写)" : ",只读)");
}
/* Pure with respect to account/device state. Spec-cache I/O is allowed; neither
 * a failed spec nor an uncommitted sync can change the active UI's arrays. */
static char* build_device_table(const mj_home* homes, int nh, const mj_device* devices, int nd) {
  if (!io_ready("正在生成有限的 AI 设备摘要")) return NULL;
  char *table = calloc(1, TABLE_LIMIT + 1), *record = malloc(TABLE_LIMIT + 1);
  mj_spec* spec = malloc(sizeof(*spec));
  if (!table || !record || !spec) {
    free(table);
    free(record);
    free(spec);
    oom();
    return NULL;
  }
  builder out = {table, 0, TABLE_LIMIT + 1, true};
  int budget = TABLE_SPEC_BUDGET;
  for (int pass = 0; pass < 2 && budget > 0 && !mj_cancelled(); ++pass) {
    for (int i = 0; i < nd && budget > 0 && !mj_cancelled(); ++i) {
      const mj_device* d = &devices[i];
      if (!d->urn[0] || likely_control(d) != (pass == 0)) continue;
      --budget;
      if (!mj_load_spec(d->urn, spec)) {
        if (!cleanup_pending) mj.error[0] = 0;
        continue;
      }
      const char* home = d->home_id[0] ? d->home_id : "未分配家庭";
      for (int k = 0; k < nh; ++k)
        if (!strcmp(homes[k].id, d->home_id)) {
          home = homes[k].name;
          break;
        }
      builder r = {record, 0, TABLE_LIMIT + 1, true};
      put(&r, "家庭=");
      quoted(&r, home);
      put(&r, " 房间=");
      quoted(&r, d->room[0] ? d->room : "未分配房间");
      put(&r, " 设备=");
      quoted(&r, d->name);
      put(&r, " did=%s", d->did);
      int props = 0;
      for (int phase = 0; phase < 2; ++phase) {
        for (int k = 0; k < spec->prop_count && props < 6; ++k) {
          mj_prop* p = &spec->props[k];
          if (!p->readable || p->writable != (phase == 0)) continue;
          if (!p->is_bool && !p->numeric && strcmp(p->format, "string") && strcmp(p->format, "str")) continue;
          table_prop(&r, p);
          ++props;
        }
      }
      int actions = 0;
      for (int k = 0; k < spec->action_count && actions < 3; ++k) {
        mj_action* a = &spec->actions[k];
        if (a->input_count) continue; /* Header has no input schemas: never guess them. */
        put(&r, " ");
        quoted(&r, a->name);
        put(&r, " action=%d.%d in=[]", a->siid, a->aiid);
        ++actions;
      }
      put(&r, ";\n");
      if (r.ok && (props || actions) && r.n + out.n <= TABLE_LIMIT) put(&out, "%s", record);
      /* Whole records only, including location, format and unit. */
    }
  }
  free(record);
  free(spec);
  if (mj_cancelled() || cleanup_pending) {
    free(table);
    return NULL;
  }
  mj.error[0] = 0;
  return table;
}
void mj_build_device_table(void) {
  if (!mj.logged_in || mj_cancelled()) return;
  char* table = build_device_table(mj.homes, mj.home_count, mj.devices, mj.device_count);
  if (!table) return;
  if (save("devices", table)) {
    mj.error[0] = 0;
    bobo_mcp_refresh();
  }
  free(table);
}
