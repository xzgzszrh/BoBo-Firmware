/* Host-only synthetic tests, no account, Internet, SD card or hardware.
 * Build with a native C compiler, real src/json.c and SDK include directory:
 * cc -std=c11 -Wall -Wextra -Werror -I../../include tests/spec_test.c \
 *    src/json.c src/third_party/jsmn/jsmn.c -o dist/spec-tests/spec_test
 * spec.c is included to test private wire validation as well as public calls.
 */
#include "../src/spec.c"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

mj_context mj;
static int failures, checks, net_calls, writes, reads, progress_calls, log_calls;
static int cancel_call, cancel_after_net, cancel_after_io, poll_calls, io_calls;
static bool cancelled, net_fail, lang_fail, write_fail, corrupt_write, progress_ready;
static bool cancel_in_translations;
static const char *spec_response, *lang_response;
static unsigned char* disk;
static size_t disk_size;
static char disk_name[64];
static const char test_urn[] = "urn:miot-spec-v2:device:light:0000A001:fixture-lamp:1";
static const char other_urn[] = "urn:miot-spec-v2:device:light:0000A001:fixture-lamp:2";

#define CHECK(expr)                                                   \
  do {                                                                \
    ++checks;                                                         \
    if (!(expr)) {                                                    \
      ++failures;                                                     \
      fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
    }                                                                 \
  } while (0)

static const char fixture[] =
    "{\"type\":\"urn:miot-spec-v2:device:light:0000A001:fixture-lamp:1\",\"description\":\"Fixture "
    "light\",\"services\":["
    "{\"iid\":2,\"type\":\"urn:miot-spec-v2:service:light:00007802:fixture:1\",\"properties\":["
    "{\"iid\":7,\"type\":\"urn:miot-spec-v2:property:on:00000001:fixture:1\",\"format\":\"bool\",\"access\":[\"read\","
    "\"write\",\"notify\"],\"value\":true},"
    "{\"iid\":11,\"type\":\"urn:miot-spec-v2:property:brightness:00000002:fixture:1\",\"format\":\"uint8\",\"access\":["
    "\"read\",\"write\"],\"unit\":\"percentage\",\"value-range\":[1,100,1]},"
    "{\"iid\":13,\"type\":\"urn:miot-spec-v2:property:mode:00000003:fixture:1\",\"format\":\"uint8\",\"access\":["
    "\"read\",\"write\"],\"value-list\":[{\"value\":10,\"description\":\"Auto\"},{\"value\":50,\"description\":"
    "\"Night\"}]},"
    "{\"iid\":14,\"type\":\"urn:miot-spec-v2:property:color-temperature:00000004:fixture:1\",\"format\":\"uint32\","
    "\"access\":[\"read\",\"write\"],\"unit\":\"kelvin\",\"value-range\":[2700,6500,100]}],"
    "\"actions\":[{\"iid\":6,\"type\":\"urn:miot-spec-v2:action:stop:00002801:fixture:1\",\"in\":[],\"out\":[]},"
    "{\"iid\":8,\"type\":\"urn:miot-spec-v2:action:custom:00002802:fixture:1\",\"in\":[11,7],\"out\":[]},"
    "{\"iid\":9,\"type\":\"urn:miot-spec-v2:action:missing-input:00002803:fixture:1\",\"in\":[999]},"
    "{\"iid\":10,\"type\":\"urn:miot-spec-v2:action:bad-input:00002804:fixture:1\",\"in\":null}]},"
    "{\"iid\":3,\"type\":\"urn:miot-spec-v2:service:environment:00007803:fixture:1\",\"properties\":["
    "{\"iid\":1,\"type\":\"urn:miot-spec-v2:property:temperature:00000007:fixture:1\",\"format\":\"float\",\"access\":["
    "\"read\"],\"unit\":\"celsius\",\"value-range\":[-40,125,0.1]}]},"
    "{\"iid\":90,\"type\":\"urn:miot-spec-v2:service:vendor-extra:00007899:fixture:1\",\"properties\":["
    "{\"iid\":1,\"type\":\"urn:miot-spec-v2:property:vendor-flag:00000001:fixture:1\",\"format\":\"bool\",\"access\":["
    "\"write\"]},"
    "{\"iid\":2,\"type\":\"urn:miot-spec-v2:property:vendor-text:00000002:fixture:1\",\"format\":\"string\",\"access\":"
    "[\"read\"],\"description\":\"Vendor text\"},"
    "{\"iid\":3,\"type\":\"urn:miot-spec-v2:property:vendor-only-write:00000003:fixture:1\",\"format\":\"uint8\","
    "\"access\":[\"write\"]},"
    "{\"iid\":4,\"type\":\"urn:miot-spec-v2:property:vendor-read-number:00000004:fixture:1\",\"format\":\"uint32\","
    "\"access\":[\"read\"]},"
    "{\"iid\":5,\"type\":\"urn:miot-spec-v2:property:vendor-notify:00000005:fixture:1\",\"format\":\"bool\",\"access\":"
    "[\"notify\"]}]}]}";
static const char translations[] =
    "{\"code\":0,\"data\":{\"zh_cn\":{"
    "\"service:002\":\"测试灯服务\","
    "\"service:002:property:007\":\"云端开关\","
    "\"service:2:property:11\":\"云端亮度\","
    "\"service:00002:property:013:valuelist:000\":\"自动模式\","
    "\"service:002:property:013:valuelist:001\":\"夜间模式\","
    "\"service:002:property:013:valuelist:010\":\"错误的值索引\","
    "\"service:002:action:006\":\"停止灯光\","
    "\"service:090:property:001\":\"厂商开关\","
    "\"service:090:property:002\":\"\\u4e2d\\u6587文本\","
    "\"service:002:property:014\":null},\"en\":{\"service:2:property:7\":\"Power\"}}}";

static char* clone_text(const char* s) {
  size_t n = strlen(s) + 1;
  char* p = malloc(n);
  if (p) memcpy(p, s, n);
  return p;
}
void mj_copy(char* out, size_t cap, const char* s) { text_copy(out, cap, s); }
uint32_t mj_hash(const void* data, size_t len) {
  const unsigned char* s = data;
  uint32_t hash = 2166136261u;
  for (size_t i = 0; i < len; ++i) hash = (hash ^ s[i]) * 16777619u;
  return hash;
}
size_t mj_url_encode(const char* text, char* out, size_t cap) {
  static const char hex[] = "0123456789ABCDEF";
  size_t n = 0;
  for (const unsigned char* p = (const unsigned char*)text; *p; ++p) {
    bool plain = ident_char((char)*p) || *p == '~';
    if (n + (plain ? 1u : 3u) >= cap) {
      if (cap) out[0] = 0;
      return 0;
    }
    if (plain)
      out[n++] = (char)*p;
    else {
      out[n++] = '%';
      out[n++] = hex[*p >> 4];
      out[n++] = hex[*p & 15];
    }
  }
  out[n] = 0;
  return n;
}
void mj_progress(const char* s) {
  CHECK(s && *s);
  ++progress_calls;
  progress_ready = true;
}
bool mj_cancelled(void) {
  ++poll_calls;
  if (cancel_call && poll_calls >= cancel_call) cancelled = true;
  return cancelled;
}
bool mj_get_url(const char* url, char** out) {
  CHECK(progress_ready);
  ++net_calls;
  CHECK(!strstr(url, "fixture-lamp:1"));
  CHECK(strstr(url, "urn%3Amiot-spec-v2%3Adevice%3A") != NULL);
  bool lang = strstr(url, "/instance/v2/multiLanguage?urn=") != NULL;
  CHECK(lang || strstr(url, "/miot-spec-v2/instance?type=") != NULL);
  *out = NULL;
  if (cancel_after_net && net_calls >= cancel_after_net) cancelled = true;
  if (net_fail || (lang && lang_fail)) {
    mj_copy(mj.error, sizeof(mj.error), "synthetic network failure");
    return false;
  }
  *out = clone_text(lang ? lang_response : spec_response);
  if (lang && cancel_in_translations) cancel_call = poll_calls + 3;
  return *out != NULL;
}
int bobo_file_read(const char* name, void* buf, size_t size) {
  CHECK(progress_ready);
  ++reads;
  ++io_calls;
  if (cancel_after_io && io_calls >= cancel_after_io) cancelled = true;
  if (!disk || strcmp(name, disk_name)) return -1;
  size_t n = disk_size < size ? disk_size : size;
  memcpy(buf, disk, n);
  return (int)n;
}
bool bobo_file_write(const char* name, const void* data, size_t size) {
  CHECK(progress_ready);
  ++writes;
  ++io_calls;
  CHECK(!strncmp(name, "spec-", 5) && strstr(name, ".bin") && !strchr(name, '/'));
  if (cancel_after_io && io_calls >= cancel_after_io) cancelled = true;
  if (write_fail) return false;
  unsigned char* p = realloc(disk, size + 8);
  if (!p) return false;
  disk = p;
  disk_size = size;
  memcpy(disk, data, size);
  mj_copy(disk_name, sizeof(disk_name), name);
  if (corrupt_write && size) disk[size - 1] ^= 1;
  return true;
}
void bobo_log(const char* fmt, ...) {
  CHECK(!strstr(fmt, "%s"));
  ++log_calls;
}

static void reset(bool clear_disk) {
  if (clear_disk) {
    free(disk);
    disk = NULL;
    disk_size = 0;
    disk_name[0] = 0;
  }
  memset(&mj, 0, sizeof(mj));
  net_calls = writes = reads = progress_calls = log_calls = 0;
  cancel_call = cancel_after_net = cancel_after_io = poll_calls = io_calls = 0;
  cancelled = net_fail = lang_fail = write_fail = corrupt_write = progress_ready = false;
  cancel_in_translations = false;
  spec_response = fixture;
  lang_response = translations;
}
static mj_prop* property(mj_spec* s, int siid, int piid) {
  for (int i = 0; i < s->prop_count; ++i)
    if (s->props[i].siid == siid && s->props[i].piid == piid) return &s->props[i];
  return NULL;
}
static mj_action* action(mj_spec* s, int siid, int aiid) {
  for (int i = 0; i < s->action_count; ++i)
    if (s->actions[i].siid == siid && s->actions[i].aiid == aiid) return &s->actions[i];
  return NULL;
}
static bool bytes_contain(const unsigned char* buf, size_t n, const char* text) {
  size_t size = strlen(text);
  for (size_t i = 0; i + size <= n; ++i)
    if (!memcmp(buf + i, text, size)) return true;
  return false;
}
static void put_at(unsigned char* p, uint32_t n) {
  for (int i = 0; i < 4; ++i) {
    p[i] = (unsigned char)n;
    n >>= 8;
  }
}
static void repair_hash(void) { put_at(disk + 20, mj_hash(disk + SPEC_HEADER, disk_size - SPEC_HEADER)); }

static void test_parse_cache(mj_spec* s) {
  reset(true);
  CHECK(mj_load_spec(test_urn, s));
  CHECK(net_calls == 2 && writes == 1 && reads == 2);
  CHECK(s->prop_count == 8 && s->action_count == 2 && s->truncated);
  CHECK(!strcmp(s->name, "灯") && !strcmp(s->urn, test_urn));
  CHECK(s->props[0].siid == 2 && s->props[0].piid == 7);
  mj_prop* p = property(s, 2, 7);
  CHECK(p && p->is_bool && p->readable && p->writable && !p->valid && !p->value[0]);
  CHECK(p && !strcmp(p->name, "云端开关"));
  p = property(s, 2, 11);
  CHECK(p && !strcmp(p->format, "uint8") && !strcmp(p->unit, "percentage") && p->numeric);
  CHECK(p && p->has_range && p->min == 1 && p->max == 100 && p->step == 1);
  CHECK(p && !strcmp(p->name, "云端亮度"));
  p = property(s, 2, 13);
  CHECK(p && p->choice_count == 2 && !strcmp(p->choices[0].value, "10") && !strcmp(p->choices[1].value, "50"));
  CHECK(p && !strcmp(p->choices[0].label, "自动模式") && !strcmp(p->choices[1].label, "夜间模式"));
  CHECK(property(s, 90, 1) && property(s, 90, 1)->writable && !property(s, 90, 1)->readable);
  CHECK(property(s, 90, 2) && !strcmp(property(s, 90, 2)->name, "中文文本"));
  CHECK(property(s, 90, 4) && !property(s, 90, 3) && !property(s, 90, 5));
  CHECK(action(s, 2, 6) && action(s, 2, 6)->input_count == 0 && !strcmp(action(s, 2, 6)->name, "停止灯光"));
  CHECK(action(s, 2, 8) && action(s, 2, 8)->input_count == 2);
  CHECK(!action(s, 2, 9) && !action(s, 2, 10));
  CHECK(property(s, 2, 14) && !strcmp(property(s, 2, 14)->name, "色温"));
  CHECK(disk_size > SPEC_HEADER && disk_size < sizeof(mj_spec) / 4);
  p = property(s, 90, 2);
  if (p) {
    p->valid = true;
    mj_copy(p->value, sizeof(p->value), "\"PRIVATE_LIVE_STATE\"");
  }
  progress_ready = true;
  write_cache(disk_name, s);
  CHECK(!bytes_contain(disk, disk_size, "PRIVATE_LIVE_STATE"));
  reset(false);
  net_fail = true;
  CHECK(mj_load_spec(test_urn, s));
  CHECK(net_calls == 0 && reads == 2 && writes == 0 && !mj.error[0]);
  for (int i = 0; i < s->prop_count; ++i) CHECK(!s->props[i].valid && !s->props[i].value[0]);
  CHECK(mj_load_spec(s->urn, s)); /* Aliased input/out URN. */
  CHECK(!strcmp(s->urn, test_urn));
}
static void test_fallbacks(mj_spec* s) {
  reset(true);
  lang_fail = true;
  CHECK(mj_load_spec(test_urn, s));
  CHECK(!mj.error[0] && property(s, 2, 7) && !strcmp(property(s, 2, 7)->name, "开关"));
  reset(true);
  lang_response = "{\"data\":{\"zh_cn\":null,\"en\":{}}}";
  CHECK(mj_load_spec(test_urn, s));
  CHECK(property(s, 2, 11) && !strcmp(property(s, 2, 11)->name, "亮度"));
  reset(true);
  lang_response = "{unfinished";
  CHECK(mj_load_spec(test_urn, s) && !mj.error[0]);
  reset(true);
  write_fail = true;
  CHECK(mj_load_spec(test_urn, s) && writes == 1 && !disk);
  reset(true);
  corrupt_write = true;
  CHECK(mj_load_spec(test_urn, s) && log_calls == 1);
  reset(false);
  CHECK(mj_load_spec(test_urn, s) && net_calls == 2);
}
static void test_corrupt_cache(mj_spec* s) {
  reset(true);
  CHECK(mj_load_spec(test_urn, s));
  size_t good_size = disk_size;
  unsigned char* good = malloc(good_size + 8);
  CHECK(good != NULL);
  if (!good) return;
  memcpy(good, disk, good_size);
  for (int kind = 0; kind < 12; ++kind) {
    reset(false);
    memcpy(disk, good, good_size);
    disk_size = good_size;
    switch (kind) {
      case 0:
        disk[0] ^= 1;
        break;
      case 1:
        put_at(disk + 8, SPEC_VERSION + 1);
        break;
      case 2:
        put_at(disk + 12, SPEC_CACHE_MAX + 1);
        break;
      case 3:
        disk[SPEC_HEADER + 2] ^= 1;
        repair_hash();
        break; /* URN collision guard */
      case 4:
        disk[disk_size - 1] ^= 1;
        break;
      case 5:
        disk_size--;
        break;
      case 6:
        disk[disk_size++] = 0;
        break;
      case 7:
        put_at(disk + 16, header_uint(disk + 16) ^ 1);
        break;
      case 8:
        disk[SPEC_HEADER] = 255;
        disk[SPEC_HEADER + 1] = 255;
        repair_hash();
        break;
      default: {
        spec_wire w = {disk, SPEC_HEADER, disk_size, true};
        char u[192], name[96];
        get_string(&w, u, sizeof(u));
        get_string(&w, name, sizeof(name));
        if (kind == 9) disk[w.pos] = 2; /* invalid bool */
        if (kind == 10) {
          disk[w.pos + 1] = 255;
          disk[w.pos + 2] = 255;
        } /* property count */
        if (kind == 11) put_at(disk + w.pos + 5, 0); /* invalid first siid */
        repair_hash();
      }
    }
    CHECK(mj_load_spec(test_urn, s));
    CHECK(net_calls == 2 && writes == 1 && s->prop_count == 8);
  }
  /* Every possible torn-write boundary must trigger refetch, not an index read. */
  for (size_t n = 0; n < good_size; n += 17) {
    reset(false);
    memcpy(disk, good, good_size);
    disk_size = n;
    CHECK(mj_load_spec(test_urn, s) && net_calls == 2);
  }
  reset(false);
  memcpy(disk, good, good_size);
  disk_size = good_size;
  net_fail = true;
  disk[0] ^= 1;
  CHECK(!mj_load_spec(test_urn, s) && s->prop_count == 0 && !s->urn[0]);
  free(good);
}
static void test_invalid(mj_spec* s) {
  reset(true);
  CHECK(!mj_load_spec(NULL, s) && net_calls == 0);
  CHECK(!mj_load_spec("https://evil.example/spec", s) && net_calls == 0);
  CHECK(!mj_load_spec("urn:miot-spec-v2:device:light:001:foo&token=secret:1", s) && net_calls == 0);
  CHECK(!mj_load_spec(test_urn, NULL));
  CHECK(!mj_load_spec(other_urn, s) && !s->prop_count && !writes);
  reset(true);
  spec_response = "{\"type\":";
  CHECK(!mj_load_spec(test_urn, s) && !s->prop_count && !writes);
  reset(true);
  spec_response = "{\"type\":\"urn:miot-spec-v2:device:light:0000A001:fixture-lamp:1\",\"services\":null}";
  CHECK(!mj_load_spec(test_urn, s) && !writes);
  reset(true);
  spec_response =
      "{\"type\":\"urn:miot-spec-v2:device:light:0000A001:fixture-lamp:1\",\"services\":[{\"iid\":2},{\"iid\":2}]}";
  CHECK(!mj_load_spec(test_urn, s) && !writes);
  reset(true);
  spec_response = "{\"type\":\"urn:miot-spec-v2:device:light:0000A001:fixture-lamp:1\",\"services\":[]}";
  CHECK(mj_load_spec(test_urn, s) && s->prop_count == 0 && s->action_count == 0);
  double n;
  CHECK(!number_text("nan", &n) && !number_text("inf", &n) && !number_text("1e999", &n));
  CHECK(!number_text("+1", &n) && !number_text("01", &n) && !number_text("1.", &n));
  CHECK(number_text("-1.25e+2", &n) && n == -125);
}
static void test_cancel(mj_spec* s) {
  reset(true);
  cancelled = true;
  CHECK(!mj_load_spec(test_urn, s) && !net_calls && !reads && !writes);
  reset(true);
  cancel_after_net = 1;
  CHECK(!mj_load_spec(test_urn, s) && net_calls == 1 && !writes && !s->prop_count);
  reset(true);
  cancel_after_net = 2;
  CHECK(!mj_load_spec(test_urn, s) && net_calls == 2 && !writes && !s->prop_count);
  reset(true);
  cancel_after_io = 1;
  CHECK(!mj_load_spec(test_urn, s) && !net_calls && !writes);
  /* Cancellation at every poll during parse/selection/encoding/readback. */
  reset(true);
  CHECK(mj_load_spec(test_urn, s));
  int total_polls = poll_calls;
  for (int i = 1; i <= total_polls; ++i) {
    reset(true);
    cancel_call = i;
    bool ok = mj_load_spec(test_urn, s);
    CHECK(!ok && !s->urn[0] && s->prop_count == 0);
  }
}
static char* make_large(void) {
  size_t cap = 100000, used = 0;
  char* b = calloc(1, cap);
  if (!b) return NULL;
#define ADD(...)                                           \
  do {                                                     \
    int len = snprintf(b + used, cap - used, __VA_ARGS__); \
    if (len < 0 || (size_t)len >= cap - used) {            \
      free(b);                                             \
      return NULL;                                         \
    }                                                      \
    used += (size_t)len;                                   \
  } while (0)
  ADD("{\"type\":\"%s\",\"services\":[{\"iid\":90,\"type\":\"urn:miot-spec-v2:service:vendor-extra:1:fixture:1\","
      "\"properties\":[",
      test_urn);
  for (int i = 1; i <= 65; ++i)
    ADD("%s{\"iid\":%d,\"type\":\"urn:miot-spec-v2:property:vendor-%d:1:fixture:1\",\"format\":\"uint8\",\"access\":["
        "\"read\"]}",
        i == 1 ? "" : ",", i, i);
  ADD("]},{\"iid\":2,\"type\":\"urn:miot-spec-v2:service:light:1:fixture:1\",\"properties\":[{\"iid\":9,\"type\":\"urn:"
      "miot-spec-v2:property:on:1:fixture:1\",\"format\":\"bool\",\"access\":[\"read\",\"write\"]},{\"iid\":10,"
      "\"type\":\"urn:miot-spec-v2:property:mode:1:fixture:1\",\"format\":\"uint8\",\"access\":[\"read\",\"write\"],"
      "\"value-list\":[");
  for (int i = 0; i < 30; ++i) ADD("%s{\"value\":%d,\"description\":\"choice %d\"}", i ? "," : "", i * 2, i);
  ADD("]}],\"actions\":[");
  for (int i = 1; i <= 30; ++i)
    ADD("%s{\"iid\":%d,\"type\":\"urn:miot-spec-v2:action:%s:1:fixture:1\",\"in\":[]}", i == 1 ? "" : ",", i,
        i == 30 ? "stop" : "vendor-action");
  ADD("]}]}");
#undef ADD
  return b;
}
static void test_truncation(mj_spec* s) {
  char* large = make_large();
  CHECK(large != NULL);
  if (!large) return;
  reset(true);
  spec_response = large;
  lang_response = "{}";
  CHECK(mj_load_spec(test_urn, s));
  CHECK(s->truncated && s->prop_count == MJ_MAX_PROPS && s->action_count == MJ_MAX_ACTIONS);
  CHECK(property(s, 2, 9) && s->props[0].siid == 2 && s->props[0].piid == 9);
  CHECK(property(s, 2, 10) && property(s, 2, 10)->choice_count == MJ_MAX_CHOICES);
  CHECK(action(s, 2, 30) && s->actions[0].aiid == 30);
  CHECK(property(s, 90, 1) && !property(s, 90, 65));
  reset(false);
  net_fail = true;
  CHECK(mj_load_spec(test_urn, s) && s->truncated && net_calls == 0);
  free(large);
  char small[8];
  CHECK(!text_copy(small, sizeof(small), "中文名字") && !strcmp(small, "中文"));
  CHECK(text_valid((const unsigned char*)small, strlen(small)));
  CHECK(!text_valid((const unsigned char*)"\xc0\xaf", 2));
  CHECK(!text_valid((const unsigned char*)"\xed\xa0\x80", 3));
}
static void test_edge_schema(mj_spec* s) {
  static const char services[] =
      "[{\"iid\":1,\"type\":\"urn:miot-spec-v2:service:device-information:1:fixture:1\",\"properties\":["
      "{\"iid\":1,\"type\":\"urn:miot-spec-v2:property:serial-number:1:fixture:1\",\"format\":\"string\",\"access\":["
      "\"read\"]}]},"
      "{\"iid\":2,\"type\":\"urn:miot-spec-v2:service:environment:1:fixture:1\",\"properties\":["
      "{\"iid\":1,\"type\":\"urn:miot-spec-v2:property:temperature:1:fixture:1\",\"format\":\"float\",\"access\":["
      "\"read\"],\"value-range\":[-5.5,40,0.5]},"
      "{\"iid\":2,\"type\":\"urn:miot-spec-v2:property:bad-range:1:fixture:1\",\"format\":\"uint8\",\"access\":["
      "\"read\",\"write\"],\"value-range\":[-1,300,1]},"
      "{\"iid\":3,\"type\":\"urn:miot-spec-v2:property:zero-step:1:fixture:1\",\"format\":\"float\",\"access\":["
      "\"read\",\"write\"],\"value-range\":[0,100,0]},"
      "{\"iid\":4,\"type\":\"urn:miot-spec-v2:property:wide-step:1:fixture:1\",\"format\":\"uint64\",\"access\":["
      "\"read\",\"write\"],\"value-range\":[0,18446744073709551615,1]},"
      "{\"iid\":5,\"type\":\"urn:miot-spec-v2:property:mode:1:fixture:1\",\"format\":\"uint8\",\"access\":[\"read\"],"
      "\"value-list\":[{\"value\":1,\"description\":\"One\"},{\"value\":1.0,\"description\":\"Duplicate\"},{\"value\":"
      "true},{\"value\":\"wrong type\"}]},"
      "{\"iid\":6,\"type\":\"urn:miot-spec-v2:property:wide-enum:1:fixture:1\",\"format\":\"uint64\",\"access\":["
      "\"read\"],\"value-list\":[{\"value\":18446744073709551614},{\"value\":18446744073709551615}]},"
      "{\"iid\":7,\"type\":\"urn:miot-spec-v2:property:flag:1:fixture:1\",\"format\":\"bool\",\"access\":[\"read\"]},"
      "{\"iid\":8,\"type\":\"urn:miot-spec-v2:property:binary:1:fixture:1\",\"format\":\"vendor-blob\",\"access\":["
      "\"read\"]},"
      "{\"iid\":9,\"type\":\"urn:miot-spec-v2:property:bad-access:1:fixture:1\",\"format\":\"bool\",\"access\":"
      "\"read\"},"
      "{\"iid\":1.5,\"type\":\"urn:miot-spec-v2:property:bad-iid:1:fixture:1\",\"format\":\"bool\",\"access\":["
      "\"read\"]}]}]";
  size_t n = strlen(services) + strlen(test_urn) + 40;
  char* body = malloc(n);
  CHECK(body != NULL);
  if (!body) return;
  snprintf(body, n, "{\"type\":\"%s\",\"services\":%s}", test_urn, services);
  reset(true);
  spec_response = body;
  lang_response = "{}";
  CHECK(mj_load_spec(test_urn, s) && s->truncated && s->prop_count == 8);
  CHECK(!property(s, 1, 1) && !property(s, 2, 9));
  CHECK(property(s, 2, 1) && property(s, 2, 1)->has_range && property(s, 2, 1)->min == -5.5);
  for (int id = 2; id <= 4; ++id) CHECK(property(s, 2, id) && !property(s, 2, id)->has_range);
  CHECK(property(s, 2, 5) && property(s, 2, 5)->choice_count == 1);
  CHECK(property(s, 2, 6) && property(s, 2, 6)->choice_count == 2);
  CHECK(property(s, 2, 8) && property(s, 2, 8)->readable && !property(s, 2, 8)->numeric);
  mj_device* d = calloc(1, sizeof(*d));
  CHECK(d != NULL);
  if (d) {
    mj_copy(d->urn, sizeof(d->urn), test_urn);
    d->online = true;
    mj_prop* p = property(s, 2, 7);
    if (p) {
      p->valid = true;
      mj_copy(p->value, sizeof(p->value), "true");
    }
    mj_spec_summary(d, s);
    CHECK(d->main_valid && !d->main_bool && d->main_siid == 2 && d->main_piid == 7);
    free(d);
  }
  free(body);
  reset(false);
  net_fail = true;
  CHECK(mj_load_spec(test_urn, s) && property(s, 2, 6) && property(s, 2, 6)->choice_count == 2);
}
static void test_long_label(mj_spec* s) {
  char* lang = calloc(1, 1024);
  CHECK(lang != NULL);
  if (!lang) return;
  strcpy(lang, "{\"data\":{\"zh_cn\":{\"service:2:property:7\":\"");
  for (int i = 0; i < 80; ++i) strcat(lang, "长");
  strcat(lang, "\"}}}");
  reset(true);
  lang_response = lang;
  CHECK(mj_load_spec(test_urn, s));
  mj_prop* p = property(s, 2, 7);
  CHECK(p && s->truncated && strlen(p->name) == 93 && text_valid((const unsigned char*)p->name, strlen(p->name)));
  reset(false);
  net_fail = true;
  CHECK(mj_load_spec(test_urn, s) && net_calls == 0);
  free(lang);
}
static void test_wire_mutations(mj_spec* s) {
  reset(true);
  CHECK(mj_load_spec(test_urn, s));
  size_t n = disk_size;
  unsigned char* copy = malloc(n);
  CHECK(copy != NULL);
  if (!copy) return;
  memcpy(copy, disk, n);
  uint32_t rng = 1234567;
  for (int i = 0; i < 1000; ++i) {
    memcpy(disk, copy, n);
    rng = rng * 1664525u + 1013904223u;
    size_t pos = SPEC_HEADER + (rng % (n - SPEC_HEADER));
    disk[pos] ^= (unsigned char)((rng >> 16) | 1);
    repair_hash(); /* Exercise semantic validation, not just checksum rejection. */
    memset(s, 0, sizeof(*s));
    bool ok = decode_cache(disk, n, test_urn, s);
    if (ok) {
      CHECK(s->prop_count <= MJ_MAX_PROPS && s->action_count <= MJ_MAX_ACTIONS);
      for (int j = 0; j < s->prop_count; ++j)
        CHECK(!s->props[j].valid && !s->props[j].value[0] && s->props[j].siid > 0 && s->props[j].piid > 0);
    }
  }
  free(copy);
}
static void test_summary(mj_spec* s) {
  reset(true);
  CHECK(mj_load_spec(test_urn, s));
  /* State rendering on a complete schema; truncation disables shortcuts below. */
  s->truncated = false;
  mj_device* d = calloc(1, sizeof(*d));
  CHECK(d != NULL);
  if (!d) return;
  mj_copy(d->urn, sizeof(d->urn), test_urn);
  d->online = true;
  mj_spec_summary(d, s);
  CHECK(!d->main_valid && d->main_bool && !d->main_on && !strcmp(d->summary, "待刷新"));
  CHECK(d->main_siid == 2 && d->main_piid == 7);
  mj_prop* p = property(s, 2, 7);
  if (p) {
    p->valid = true;
    mj_copy(p->value, sizeof(p->value), "true");
  }
  mj_spec_summary(d, s);
  CHECK(d->main_valid && d->main_on && !strcmp(d->summary, "开"));
  if (p) mj_copy(p->value, sizeof(p->value), "false");
  mj_spec_summary(d, s);
  CHECK(d->main_valid && !d->main_on && !strcmp(d->summary, "关"));
  if (p) mj_copy(p->value, sizeof(p->value), "1");
  mj_spec_summary(d, s);
  CHECK(!d->main_valid && !strcmp(d->summary, "待刷新"));
  mj_prop* temp = property(s, 3, 1);
  if (temp) {
    temp->valid = true;
    mj_copy(temp->value, sizeof(temp->value), "23.5");
  }
  mj_spec_summary(d, s);
  CHECK(!d->main_valid && strstr(d->summary, "23.5") && strstr(d->summary, "℃"));
  d->online = false;
  mj_spec_summary(d, s);
  CHECK(!d->main_valid && !d->main_on && !strcmp(d->summary, "离线"));
  d->online = true;
  mj_copy(d->urn, sizeof(d->urn), other_urn);
  mj_spec_summary(d, s);
  CHECK(!d->main_valid && !d->main_siid && !d->main_piid);
  mj_spec_summary(d, NULL);
  CHECK(!strcmp(d->summary, "待刷新"));
  mj_spec_summary(NULL, s);
  free(d);
}
static void init_test_spec(mj_spec* s, const char* type) {
  memset(s, 0, sizeof(*s));
  snprintf(s->urn, sizeof(s->urn), "urn:miot-spec-v2:device:%s:1:fixture:1", type);
  mj_copy(s->name, sizeof(s->name), "测试设备");
}
static mj_prop* add_power(mj_spec* s, int siid, int piid, const char* service) {
  mj_prop* p = &s->props[s->prop_count++];
  p->siid = siid;
  p->piid = piid;
  mj_copy(p->service, sizeof(p->service), service);
  mj_copy(p->type, sizeof(p->type), "on");
  mj_copy(p->name, sizeof(p->name), "开关");
  mj_copy(p->format, sizeof(p->format), "bool");
  p->is_bool = p->readable = p->writable = p->valid = true;
  mj_copy(p->value, sizeof(p->value), "true");
  return p;
}
static void roundtrip_spec(mj_spec* s) {
  char urn[192], name[32];
  mj_copy(urn, sizeof(urn), s->urn);
  snprintf(name, sizeof(name), "spec-%08x.bin", (unsigned)mj_hash(urn, strlen(urn)));
  progress_ready = true;
  write_cache(name, s);
  reset(false);
  net_fail = true;
  CHECK(mj_load_spec(urn, s) && net_calls == 0);
}
static void test_primary_service(mj_spec* s) {
  reset(true);
  mj_device* d = calloc(1, sizeof(*d));
  CHECK(d != NULL);
  if (!d) return;
  d->online = true;
  init_test_spec(s, "fan");
  mj_prop* lamp = add_power(s, 2, 7, "light");
  mj_copy(lamp->value, sizeof(lamp->value), "false");
  add_power(s, 3, 1, "fan");
  mj_copy(d->urn, sizeof(d->urn), s->urn);
  mj_spec_summary(d, s);
  CHECK(d->main_bool && d->main_valid && d->main_on && d->main_siid == 3 && d->main_piid == 1);
  roundtrip_spec(s);
  mj_spec_summary(d, s);
  CHECK(d->main_bool && !d->main_valid && d->main_siid == 3 && d->main_piid == 1);
  s->truncated = true;
  mj_spec_summary(d, s);
  CHECK(!d->main_bool);
  roundtrip_spec(s);
  mj_spec_summary(d, s);
  CHECK(!d->main_bool);

  init_test_spec(s, "vendor-unknown");
  add_power(s, 2, 1, "light");
  add_power(s, 3, 1, "fan");
  mj_copy(d->urn, sizeof(d->urn), s->urn);
  mj_spec_summary(d, s);
  CHECK(!d->main_bool && s->props[0].writable && s->props[1].writable);
  roundtrip_spec(s);
  mj_spec_summary(d, s);
  CHECK(!d->main_bool);

  init_test_spec(s, "fan");
  add_power(s, 2, 1, "light");
  add_power(s, 3, 1, "fan");
  add_power(s, 4, 1, "fan");
  mj_copy(d->urn, sizeof(d->urn), s->urn);
  mj_spec_summary(d, s);
  CHECK(!d->main_bool);
  roundtrip_spec(s);
  mj_spec_summary(d, s);
  CHECK(!d->main_bool);
  init_test_spec(s, "fan");
  add_power(s, 3, 1, "fan");
  add_power(s, 3, 2, "fan");
  mj_spec_summary(d, s);
  CHECK(!d->main_bool);
  roundtrip_spec(s);
  mj_spec_summary(d, s);
  CHECK(!d->main_bool);

  init_test_spec(s, "fan");
  add_power(s, 2, 1, "light");
  mj_spec_summary(d, s);
  CHECK(!d->main_bool);
  mj_prop* fan = add_power(s, 3, 1, "fan");
  fan->writable = false;
  mj_spec_summary(d, s);
  CHECK(!d->main_bool);
  fan->writable = true;
  fan->readable = false;
  mj_spec_summary(d, s);
  CHECK(!d->main_bool);
  fan->readable = true;
  mj_spec_summary(d, s);
  CHECK(d->main_bool && d->main_siid == 3);
  /* Multiple primary-service instances are ambiguous even if one has no on. */
  mj_prop* aux = add_power(s, 4, 1, "fan");
  mj_copy(aux->type, sizeof(aux->type), "child-lock");
  mj_spec_summary(d, s);
  CHECK(!d->main_bool);

  static const char* const known[] = {"light", "outlet",       "switch",    "air-conditioner", "thermostat", "curtain",
                                      "fan",   "air-purifier", "air-fresh", "heater",          "humidifier"};
  for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); ++i) {
    init_test_spec(s, known[i]);
    add_power(s, 5, 7, known[i]);
    mj_copy(d->urn, sizeof(d->urn), s->urn);
    mj_spec_summary(d, s);
    CHECK(d->main_bool && d->main_valid && d->main_siid == 5 && d->main_piid == 7);
  }
  free(d);
}
static char* enum_fixture(const char* format, const char* items) {
  size_t cap = strlen(items) + strlen(format) + strlen(test_urn) + 512;
  char* body = malloc(cap);
  if (body)
    snprintf(body, cap,
             "{\"type\":\"%s\",\"services\":[{\"iid\":2,\"type\":\"urn:miot-spec-v2:service:environment:1:fixture:1\","
             "\"properties\":[{\"iid\":1,\"type\":\"urn:miot-spec-v2:property:mode:1:fixture:1\",\"format\":\"%s\","
             "\"access\":[\"read\",\"write\"],\"value-list\":%s}]}]}",
             test_urn, format, items);
  return body;
}
static void test_enum_numeric_bounds(mj_spec* s) {
  static const struct {
    const char *format, *value;
    bool valid;
  } cases[] = {{"uint8", "0", true},
               {"uint8", "255", true},
               {"uint8", "-1", false},
               {"uint8", "256", false},
               {"uint8", "1.5", false},
               {"uint8", "1.0", true},
               {"uint8", "1e2", true},
               {"uint8", "1e-1", false},
               {"uint8", "-0.0", true},
               {"int8", "-128", true},
               {"int8", "127", true},
               {"int8", "-129", false},
               {"int8", "128", false},
               {"uint16", "65535", true},
               {"uint16", "65536", false},
               {"int16", "-32768", true},
               {"int16", "32767", true},
               {"int16", "-32769", false},
               {"int16", "32768", false},
               {"uint32", "4294967295", true},
               {"uint32", "4294967296", false},
               {"int32", "-2147483648", true},
               {"int32", "2147483647", true},
               {"int32", "2147483648", false},
               {"int", "-2147483649", false},
               {"int64", "9223372036854775807", true},
               {"int64", "-9223372036854775808", true},
               {"int64", "9223372036854775808", false},
               {"int64", "-9223372036854775809", false},
               {"int64", "9223372036854775807.1", false},
               {"int64", "-9.223372036854775808e18", true},
               {"uint64", "18446744073709551615", true},
               {"uint64", "18446744073709551616", false},
               {"uint64", "-1", false},
               {"uint64", "18446744073709551615.0", true},
               {"uint64", "184467440737095516150e-1", true},
               {"uint64", "1.8446744073709551615e19", true},
               {"uint64", "1.8446744073709551616e19", false},
               {"uint64", "0.0001e6", true},
               {"uint64", "1e20", false},
               {"uint64", "1e-999", false},
               {"uint64", "0e99999", true},
               {"float", "3.4028234663852886e38", true},
               {"float", "3.4028236e38", false},
               {"float", "-1e39", false},
               {"float", "1e39", false},
               {"float", "1.5", true},
               {"double", "1e308", true},
               {"double", "1e309", false}};
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
    char items[160];
    snprintf(items, sizeof(items), "[{\"value\":%s,\"description\":\"选项\"}]", cases[i].value);
    char* body = enum_fixture(cases[i].format, items);
    CHECK(body != NULL);
    if (!body) continue;
    CHECK(numeric_value(cases[i].format, cases[i].value) == cases[i].valid);
    reset(true);
    spec_response = body;
    lang_response = "{}";
    CHECK(mj_load_spec(test_urn, s));
    mj_prop* p = property(s, 2, 1);
    CHECK(p && p->choice_count == (cases[i].valid ? 1 : 0));
    if (!p) {
      free(body);
      continue;
    }
    CHECK(s->truncated == !cases[i].valid);
    if (cases[i].valid) CHECK(!strcmp(p->choices[0].value, cases[i].value));
    reset(false);
    net_fail = true;
    CHECK(mj_load_spec(test_urn, s) && net_calls == 0);
    p = property(s, 2, 1);
    CHECK(p && p->choice_count == (cases[i].valid ? 1 : 0));
    if (!cases[i].valid && p) {
      /* A valid checksum does not legitimize an out-of-format cached value. */
      p->choice_count = 1;
      mj_copy(p->choices[0].value, sizeof(p->choices[0].value), cases[i].value);
      mj_copy(p->choices[0].label, sizeof(p->choices[0].label), "错误值");
      write_cache(disk_name, s);
      reset(false);
      spec_response = body;
      lang_response = "{}";
      CHECK(mj_load_spec(test_urn, s) && net_calls == 2);
      p = property(s, 2, 1);
      CHECK(p && p->choice_count == 0);
    }
    free(body);
  }
  CHECK(!numeric_value("uint8", "01") && !numeric_value("uint8", "+1"));
  CHECK(!numeric_value("uint64", "1e") && !numeric_value("int64", "--1"));
  mj_prop* p = &s->props[0];
  memset(p, 0, sizeof(*p));
  mj_copy(p->format, sizeof(p->format), "uint64");
  derive_format(p);
  CHECK(!same_value(p, "9007199254740992", "9007199254740993"));
  CHECK(same_value(p, "18446744073709551615", "1.8446744073709551615e19"));
  CHECK(!same_value(p, "18446744073709551615", "18446744073709551616"));
}
static void test_enum_string_semantics(mj_spec* s) {
  static const char items[] =
      "[{\"value\":\"\\u0061uto\",\"description\":\"自动模式\"},"
      "{\"value\":\"auto\",\"description\":\"重复项\"},"
      "{\"value\":\"manual\",\"description\":\"手动模式\"},"
      "{\"value\":\"\\u0000\",\"description\":\"空字符\"},"
      "{\"value\":\"auto\\u0000\",\"description\":\"不允许前缀混淆\"}]";
  char* body = enum_fixture("string", items);
  mj_device* d = calloc(1, sizeof(*d));
  CHECK(body && d);
  if (!body || !d) {
    free(body);
    free(d);
    return;
  }
  reset(true);
  spec_response = body;
  lang_response = "{}";
  CHECK(mj_load_spec(test_urn, s));
  mj_prop* p = property(s, 2, 1);
  CHECK(p && p->choice_count == 2 && s->truncated);
  CHECK(p && !strcmp(p->choices[0].value, "\"\\u0061uto\""));
  CHECK(p && same_value(p, "\"auto\"", "\"\\u0061uto\""));
  CHECK(p && same_value(p, "\"\\ud83d\\ude00\"", "\"😀\""));
  CHECK(p && !same_value(p, "\"auto\\u0000\"", "\"auto\""));
  CHECK(p && !same_value(p, "\"a\\u0000b\"", "\"a\\u0000b\""));
  CHECK(p && !choice_valid(p, "\"\\u0000\""));
  reset(false);
  net_fail = true;
  CHECK(mj_load_spec(test_urn, s) && net_calls == 0);
  p = property(s, 2, 1);
  CHECK(p && p->choice_count == 2 && !strcmp(p->choices[0].value, "\"\\u0061uto\""));
  mj_copy(d->urn, sizeof(d->urn), test_urn);
  d->online = true;
  if (p) {
    p->valid = true;
    mj_copy(p->value, sizeof(p->value), "\"auto\"");
    mj_spec_summary(d, s);
    CHECK(strstr(d->summary, "自动模式") != NULL);
    mj_copy(p->value, sizeof(p->value), "\"\\u0061uto\"");
    mj_spec_summary(d, s);
    CHECK(strstr(d->summary, "自动模式") != NULL);
    mj_copy(p->choices[1].value, sizeof(p->choices[1].value), "\"auto\"");
    write_cache(disk_name, s);
    reset(false);
    spec_response = body;
    lang_response = "{}";
    CHECK(mj_load_spec(test_urn, s) && net_calls == 2); /* Semantic cached duplicate. */
    p = property(s, 2, 1);
    if (p) {
      mj_copy(p->choices[0].value, sizeof(p->choices[0].value), "\"a\\u0000b\"");
      write_cache(disk_name, s);
      reset(false);
      spec_response = body;
      lang_response = "{}";
      CHECK(mj_load_spec(test_urn, s) && net_calls == 2); /* Cached escaped NUL. */
    }
  }
  free(body);
  free(d);
  char* raw = malloc(160);
  CHECK(raw != NULL);
  if (!raw) return;
  raw[0] = '"';
  memset(raw + 1, 'a', 128);
  raw[129] = '"';
  raw[130] = 0;
  p = property(s, 2, 1);
  CHECK(p && !same_value(p, raw, raw)); /* Decoded live-value capacity, no prefix equality. */
  for (int count = 45; count <= 46; ++count) {
    raw[0] = '"';
    memset(raw + 1, 'a', (size_t)count);
    raw[count + 1] = '"';
    raw[count + 2] = 0;
    char list[160];
    snprintf(list, sizeof(list), "[{\"value\":%s,\"description\":\"边界\"}]", raw);
    body = enum_fixture("str", list);
    CHECK(body != NULL);
    if (!body) continue;
    reset(true);
    spec_response = body;
    lang_response = "{}";
    CHECK(mj_load_spec(test_urn, s));
    p = property(s, 2, 1);
    CHECK(p && p->choice_count == (count == 45 ? 1 : 0));
    reset(false);
    net_fail = true;
    CHECK(mj_load_spec(test_urn, s) && net_calls == 0);
    p = property(s, 2, 1);
    CHECK(p && p->choice_count == (count == 45 ? 1 : 0));
    free(body);
  }
  free(raw);
}
static void test_translation_exit(mj_spec* s) {
  char* lang = calloc(1, 64000);
  spec_work* w = calloc(1, sizeof(*w));
  CHECK(lang && w);
  if (!lang || !w) {
    free(lang);
    free(w);
    return;
  }
  size_t used = (size_t)snprintf(lang, 64000, "{\"data\":{\"zh_cn\":{");
  for (int i = 1; i <= 1000; ++i)
    used += (size_t)snprintf(lang + used, 64000 - used, "%s\"service:2:property:%d\":\"名称\"", i == 1 ? "" : ",", i);
  snprintf(lang + used, 64000 - used, "}}}");
  for (int at = 1; at <= 2; ++at) {
    reset(true);
    cancel_call = at;
    CHECK(mj_json_parse(&w->lang, lang));
    index_translations(w);
    CHECK(cancelled && poll_calls == at && w->translation_count == at * 32);
    mj_json_free(&w->lang);
    free(w->translations);
    memset(w, 0, sizeof(*w));
  }
  reset(true);
  lang_response = lang;
  cancel_in_translations = true;
  CHECK(!mj_load_spec(test_urn, s) && cancelled && net_calls == 2 && writes == 0);
  CHECK(!s->urn[0] && s->prop_count == 0);
  reset(true);
  lang_response = lang;
  CHECK(mj_load_spec(test_urn, s) && !cancelled);
  free(w);
  free(lang);
}
int main(void) {
  mj_spec* s = calloc(1, sizeof(*s));
  if (!s) return 2;
  test_parse_cache(s);
  test_fallbacks(s);
  test_corrupt_cache(s);
  test_invalid(s);
  test_cancel(s);
  test_truncation(s);
  test_edge_schema(s);
  test_long_label(s);
  test_wire_mutations(s);
  test_summary(s);
  test_primary_service(s);
  test_enum_numeric_bounds(s);
  test_enum_string_semantics(s);
  test_translation_exit(s);
  free(s);
  free(disk);
  printf("MIoT spec tests: %d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}
