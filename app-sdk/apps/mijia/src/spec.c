/* Public MIoT metadata only; never persist did, credentials, or live values.
 * Protocol reference (consulted 2026-10-17):
 * https://github.com/XiaoMi/ha_xiaomi_home/blob/75b3acb6325a3a8d295688b13904737d6738a6a5/custom_components/xiaomi_home/miot/miot_spec.py
 * Instance: https://miot-spec.org/miot-spec-v2/instance?type=<encoded URN>
 * Chinese:  https://miot-spec.org/instance/v2/multiLanguage?urn=<encoded URN>
 * data.zh_cn keys: service:002:property:001[:valuelist:000]. The last
 * number is the LIST POSITION, not the property's enum value.
 */
#include <float.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "mijia.h"

#define SPEC_VERSION 1u
#define SPEC_HEADER 24u
#define SPEC_CACHE_MAX (128u * 1024u)
#define SPEC_MAX_INPUTS 65535
static const unsigned char spec_magic[8] = {'M', 'J', 'S', 'P', 'B', 'I', 'N', 0};

typedef struct {
  const char *type, *label;
} spec_label;
static const spec_label labels[] = {{"light", "灯"},
                                    {"outlet", "插座"},
                                    {"switch", "开关"},
                                    {"air-conditioner", "空调"},
                                    {"thermostat", "温控器"},
                                    {"curtain", "窗帘"},
                                    {"fan", "风扇"},
                                    {"air-purifier", "空气净化器"},
                                    {"air-fresh", "新风机"},
                                    {"heater", "暖气"},
                                    {"humidifier", "加湿器"},
                                    {"environment", "环境"},
                                    {"temperature-humidity-sensor", "温湿度传感器"},
                                    {"temperature-sensor", "温度传感器"},
                                    {"humidity-sensor", "湿度传感器"},
                                    {"motion-sensor", "人体传感器"},
                                    {"illumination-sensor", "光照传感器"},
                                    {"battery", "电池"},
                                    {"device-information", "设备信息"},
                                    {"on", "开关"},
                                    {"brightness", "亮度"},
                                    {"color-temperature", "色温"},
                                    {"color", "颜色"},
                                    {"mode", "模式"},
                                    {"status", "状态"},
                                    {"fault", "故障"},
                                    {"target-temperature", "目标温度"},
                                    {"temperature", "温度"},
                                    {"indoor-temperature", "室内温度"},
                                    {"relative-humidity", "相对湿度"},
                                    {"humidity", "湿度"},
                                    {"target-humidity", "目标湿度"},
                                    {"fan-level", "风速"},
                                    {"speed-level", "档位"},
                                    {"fan-speed", "风速"},
                                    {"horizontal-swing", "左右摆风"},
                                    {"vertical-swing", "上下摆风"},
                                    {"swing-mode", "摆风模式"},
                                    {"motor-control", "窗帘控制"},
                                    {"current-position", "当前位置"},
                                    {"target-position", "目标位置"},
                                    {"battery-level", "电量"},
                                    {"charging-state", "充电状态"},
                                    {"pm2.5-density", "PM2.5"},
                                    {"pm10-density", "PM10"},
                                    {"co2-density", "二氧化碳"},
                                    {"air-quality", "空气质量"},
                                    {"illumination", "光照"},
                                    {"motion-state", "人体感应"},
                                    {"contact-state", "开合状态"},
                                    {"water-leak", "漏水"},
                                    {"filter-life-level", "滤芯寿命"},
                                    {"child-lock", "童锁"},
                                    {"power-consumption", "耗电量"},
                                    {"electric-current", "电流"},
                                    {"voltage", "电压"},
                                    {"electric-power", "功率"},
                                    {"open", "打开"},
                                    {"close", "关闭"},
                                    {"stop", "停止"},
                                    {"pause", "暂停"},
                                    {"start", "启动"},
                                    {"toggle", "切换开关"}};

typedef struct {
  int kind, siid, iid, ordinal, token;
} spec_translation;
typedef struct {
  mj_json doc, lang;
  mj_spec* out;
  mj_prop candidate; /* > 2 KB: this entire workspace lives on the heap. */
  char urn[192], url[704], encoded[576];
  char* scratch;
  size_t scratch_cap;
  int* ids;
  size_t ids_cap;
  spec_translation* translations;
  int translation_count;
  bool oom;
} spec_work;

static bool digit(char c) { return c >= '0' && c <= '9'; }
static bool ident_char(char c) {
  return digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_' || c == '.';
}
static bool identifier(const char* s) {
  if (!*s) return false;
  for (; *s; ++s)
    if (!ident_char(*s)) return false;
  return true;
}
/* Copy whole UTF-8 characters; all truncation is visible in spec.truncated. */
static bool text_copy(char* dst, size_t cap, const char* src) {
  size_t len = strlen(src), n = len;
  if (!cap) return len == 0;
  if (n >= cap) {
    n = cap - 1;
    while (n && (((unsigned char)src[n] & 0xc0) == 0x80)) --n;
  }
  memcpy(dst, src, n);
  dst[n] = 0;
  return len == n;
}
static bool token_type(const mj_json* d, int t, jsmntype_t type) {
  return d->tokens && t >= 0 && t < d->count && d->tokens[t].type == type;
}
static const char* local_label(const char* type) {
  for (size_t i = 0; i < sizeof(labels) / sizeof(labels[0]); ++i)
    if (!strcmp(type, labels[i].type)) return labels[i].label;
  return NULL;
}
static bool urn_valid(const char* s, const char* kind) {
  char prefix[48];
  size_t len = 0;
  snprintf(prefix, sizeof(prefix), "urn:miot-spec-v2:%s:", kind);
  if (!s || strncmp(s, prefix, strlen(prefix))) return false;
  int colons = 0;
  bool segment = false;
  for (; s[len]; ++len) {
    if (len >= 191) return false;
    if (s[len] == ':') {
      if (!segment) return false;
      segment = false;
      ++colons;
    } else {
      if (!ident_char(s[len])) return false;
      segment = true;
    }
  }
  return segment && colons >= 5;
}
static bool urn_type(const char* s, const char* kind, char* out, size_t cap) {
  if (!urn_valid(s, kind)) return false;
  for (int i = 0; i < 3; ++i) s = strchr(s, ':') + 1;
  const char* end = strchr(s, ':');
  size_t n = end ? (size_t)(end - s) : strlen(s);
  if (!n || n >= cap) return false;
  memcpy(out, s, n);
  out[n] = 0;
  return true;
}
static bool type_from_json(const mj_json* d, int obj, const char* kind, char* out, size_t cap) {
  char urn[192];
  return mj_json_string(d, mj_json_key(d, obj, "type"), urn, sizeof(urn)) && urn_type(urn, kind, out, cap);
}
static int json_id(const mj_json* d, int t) {
  if (!token_type(d, t, JSMN_PRIMITIVE)) return -1;
  int n = 0, begin = d->tokens[t].start, end = d->tokens[t].end;
  if (begin < 0 || begin == end) return -1;
  for (int i = begin; i < end; ++i) {
    int v = d->text[i] - '0';
    if (v < 0 || v > 9 || n > (INT_MAX - v) / 10) return -1;
    n = n * 10 + v;
  }
  return n > 0 ? n : -1;
}
static bool number_text(const char* s, double* out) {
  const char* p = s;
  if (*p == '-') ++p;
  if (*p == '0')
    ++p;
  else {
    if (*p < '1' || *p > '9') return false;
    while (digit(*p)) ++p;
  }
  if (*p == '.') {
    ++p;
    if (!digit(*p)) return false;
    while (digit(*p)) ++p;
  }
  if (*p == 'e' || *p == 'E') {
    ++p;
    if (*p == '+' || *p == '-') ++p;
    if (!digit(*p)) return false;
    while (digit(*p)) ++p;
  }
  if (*p) return false;
  char* end;
  double v = strtod(s, &end);
  if (*end || !(v >= -DBL_MAX && v <= DBL_MAX)) return false;
  *out = v;
  return true;
}
static bool json_number(const mj_json* d, int t, double* out) {
  char raw[64];
  return token_type(d, t, JSMN_PRIMITIVE) && mj_json_raw(d, t, raw, sizeof(raw)) && number_text(raw, out);
}
static bool numeric_format(const char* s) {
  return !strcmp(s, "float") || !strcmp(s, "double") || !strcmp(s, "int") || !strcmp(s, "int8") ||
         !strcmp(s, "int16") || !strcmp(s, "int32") || !strcmp(s, "int64") || !strcmp(s, "uint8") ||
         !strcmp(s, "uint16") || !strcmp(s, "uint32") || !strcmp(s, "uint64");
}
static void derive_format(mj_prop* p) {
  p->is_bool = !strcmp(p->format, "bool");
  p->numeric = numeric_format(p->format);
}
/* Exact decimal normalization, including integral fractional/exponent spellings.
 * No double conversion participates in 64-bit integer bounds or equality. */
static bool integer_text(const char* s, char out[22]) {
  bool negative = *s == '-';
  const char *start = s + (negative ? 1 : 0), *p = start;
  int digits = 0, before = 0, first = -1, last = -1;
  if (!digit(*p) || (*p == '0' && digit(p[1]))) return false;
  while (digit(*p)) {
    if (*p != '0') {
      if (first < 0) first = digits;
      last = digits;
    }
    ++p;
    if (++digits > 256) return false;
  }
  before = digits;
  if (*p == '.') {
    ++p;
    if (!digit(*p)) return false;
    while (digit(*p)) {
      if (*p != '0') {
        if (first < 0) first = digits;
        last = digits;
      }
      ++p;
      if (++digits > 256) return false;
    }
  }
  const char* mantissa_end = p;
  int exponent = 0;
  bool exponent_negative = false;
  if (*p == 'e' || *p == 'E') {
    ++p;
    if (*p == '-' || *p == '+') {
      exponent_negative = *p == '-';
      ++p;
    }
    if (!digit(*p)) return false;
    while (digit(*p)) {
      /* Saturation is safe: bounded mantissas cannot cancel a huge exponent. */
      if (exponent < 10000) exponent = exponent * 10 + (*p - '0');
      ++p;
    }
  }
  if (*p) return false;
  if (first < 0) {
    out[0] = '0';
    out[1] = 0;
    return true;
  }
  int point = before + (exponent_negative ? -exponent : exponent);
  if (point <= last || point - first > 20) return false;
  int used = 0, index = 0;
  if (negative) out[used++] = '-';
  for (p = start; p < mantissa_end; ++p) {
    if (*p == '.') continue;
    if (index >= first && index < point) out[used++] = *p;
    ++index;
  }
  while (index++ < point) out[used++] = '0';
  out[used] = 0;
  return true;
}
static bool integer_format_value(const char* format, const char* canonical) {
  static const struct {
    const char *format, *negative, *positive;
  } bounds[] = {{"int8", "128", "127"},
                {"uint8", NULL, "255"},
                {"int16", "32768", "32767"},
                {"uint16", NULL, "65535"},
                {"int", "2147483648", "2147483647"},
                {"int32", "2147483648", "2147483647"},
                {"uint32", NULL, "4294967295"},
                {"int64", "9223372036854775808", "9223372036854775807"},
                {"uint64", NULL, "18446744073709551615"}};
  bool negative = *canonical == '-';
  const char* digits = canonical + (negative ? 1 : 0);
  for (size_t i = 0; i < sizeof(bounds) / sizeof(bounds[0]); ++i) {
    if (strcmp(format, bounds[i].format)) continue;
    const char* bound = negative ? bounds[i].negative : bounds[i].positive;
    if (!bound) return false;
    size_t n = strlen(digits), limit = strlen(bound);
    return n < limit || (n == limit && strcmp(digits, bound) <= 0);
  }
  return false;
}
static bool numeric_value(const char* format, const char* value) {
  if (!strcmp(format, "float") || !strcmp(format, "double")) {
    double n;
    if (!number_text(value, &n)) return false;
    return strcmp(format, "float") || (n >= -FLT_MAX && n <= FLT_MAX);
  }
  char canonical[22];
  return integer_text(value, canonical) && integer_format_value(format, canonical);
}
static bool string_value(const char* value, char* out, size_t cap) {
  mj_json d = {0};
  bool ok =
      mj_json_parse(&d, value) && d.count == 1 && token_type(&d, 0, JSMN_STRING) && mj_json_string(&d, 0, out, cap);
  mj_json_free(&d);
  return ok; /* Includes capacity and escaped-NUL rejection from the shared API. */
}
static bool choice_valid(const mj_prop* p, const char* value) {
  if (p->is_bool) return !strcmp(value, "true") || !strcmp(value, "false");
  if (p->numeric) return numeric_value(p->format, value);
  if (strcmp(p->format, "string") && strcmp(p->format, "str")) return false;
  char decoded[sizeof(p->choices[0].value)];
  return string_value(value, decoded, sizeof(decoded));
}
static bool same_value(const mj_prop* p, const char* a, const char* b) {
  if (!strcmp(p->format, "string") || !strcmp(p->format, "str")) {
    /* Live values have a larger raw buffer; decoded enum values still fit this. */
    char x[sizeof(p->value)], y[sizeof(p->value)];
    return string_value(a, x, sizeof(x)) && string_value(b, y, sizeof(y)) && !strcmp(x, y);
  }
  if (p->numeric) {
    if (!numeric_value(p->format, a) || !numeric_value(p->format, b)) return false;
    if (strcmp(p->format, "float") && strcmp(p->format, "double")) {
      char x[22], y[22];
      return integer_text(a, x) && integer_text(b, y) && !strcmp(x, y);
    }
    double x, y;
    return number_text(a, &x) && number_text(b, &y) && x == y;
  }
  return !strcmp(a, b);
}
static int common_service(const char* s) {
  static const char* const primary[] = {"light",      "outlet",  "switch",    "air-conditioner",
                                        "thermostat", "curtain", "fan",       "air-purifier",
                                        "air-fresh",  "heater",  "humidifier"};
  for (size_t i = 0; i < sizeof(primary) / sizeof(primary[0]); ++i)
    if (!strcmp(s, primary[i])) return 2;
  if (!strcmp(s, "environment") || !strcmp(s, "battery") || strstr(s, "sensor")) return 1;
  return 0;
}
static int property_rank(const mj_prop* p) {
  int rank = common_service(p->service) * 1000;
  if (!strcmp(p->service, "device-information")) rank -= 1000;
  if (!strcmp(p->type, "on") && p->is_bool)
    rank += 800;
  else if (!strcmp(p->type, "brightness") || !strcmp(p->type, "target-temperature") ||
           !strcmp(p->type, "target-position") || !strcmp(p->type, "mode"))
    rank += 700;
  else if (!strcmp(p->type, "color-temperature") || !strcmp(p->type, "fan-level") || !strcmp(p->type, "speed-level") ||
           !strcmp(p->type, "motor-control"))
    rank += 600;
  else if (!strcmp(p->type, "temperature") || !strcmp(p->type, "relative-humidity") ||
           !strcmp(p->type, "indoor-temperature") || !strcmp(p->type, "humidity") ||
           !strcmp(p->type, "pm2.5-density") || !strcmp(p->type, "battery-level") ||
           !strcmp(p->type, "current-position"))
    rank += 500;
  if (p->writable && p->is_bool) rank += 300;
  if (p->readable) rank += 10;
  return rank;
}
static int prop_compare(const void* aa, const void* bb) {
  const mj_prop *a = aa, *b = bb;
  int x = property_rank(a), y = property_rank(b);
  if (x != y) return x > y ? -1 : 1;
  if (a->siid != b->siid) return a->siid < b->siid ? -1 : 1;
  return a->piid < b->piid ? -1 : a->piid != b->piid;
}
static int action_rank(const mj_action* a) {
  int rank = a->input_count == 0 ? 1000 : 0;
  if (!strcmp(a->type, "open") || !strcmp(a->type, "close") || !strcmp(a->type, "stop") || !strcmp(a->type, "pause") ||
      !strcmp(a->type, "start"))
    rank += 100;
  return rank;
}
static int action_compare(const void* aa, const void* bb) {
  const mj_action *a = aa, *b = bb;
  int x = action_rank(a), y = action_rank(b);
  if (x != y) return x > y ? -1 : 1;
  if (a->siid != b->siid) return a->siid < b->siid ? -1 : 1;
  return a->aiid < b->aiid ? -1 : a->aiid != b->aiid;
}
static void keep_property(mj_spec* s, const mj_prop* p) {
  int i = s->prop_count;
  if (i == MJ_MAX_PROPS) {
    s->truncated = true;
    if (prop_compare(p, &s->props[i - 1]) >= 0) return;
    --i;
  } else
    ++s->prop_count;
  while (i > 0 && prop_compare(p, &s->props[i - 1]) < 0) {
    s->props[i] = s->props[i - 1];
    --i;
  }
  s->props[i] = *p;
}
static void keep_action(mj_spec* s, const mj_action* a) {
  int i = s->action_count;
  if (i == MJ_MAX_ACTIONS) {
    s->truncated = true;
    if (action_compare(a, &s->actions[i - 1]) >= 0) return;
    --i;
  } else
    ++s->action_count;
  while (i > 0 && action_compare(a, &s->actions[i - 1]) < 0) {
    s->actions[i] = s->actions[i - 1];
    --i;
  }
  s->actions[i] = *a;
}
static bool label_token(spec_work* w, const mj_json* d, int t, char* out, size_t cap) {
  if (!token_type(d, t, JSMN_STRING)) return false;
  int bytes = d->tokens[t].end - d->tokens[t].start;
  if (bytes < 0 || bytes >= MJ_HTTP_CAP) return false;
  size_t need = (size_t)bytes + 1;
  if (need > w->scratch_cap) {
    char* p = realloc(w->scratch, need);
    if (!p) {
      w->oom = true;
      return false;
    }
    w->scratch = p;
    w->scratch_cap = need;
  }
  if (!mj_json_string(d, t, w->scratch, w->scratch_cap) || !w->scratch[0]) return false;
  bool visible = false;
  for (char* p = w->scratch; *p; ++p) {
    if ((unsigned char)*p < 32 || *p == 127) *p = ' ';
    if (*p != ' ') visible = true;
  }
  if (!visible) return false;
  if (!text_copy(out, cap, w->scratch)) w->out->truncated = true;
  return out[0] != 0;
}
static bool key_number(const char** s, int* out) {
  const char* p = *s;
  int n = 0;
  if (!digit(*p)) return false;
  while (digit(*p)) {
    int v = *p++ - '0';
    if (n > (INT_MAX - v) / 10) return false;
    n = n * 10 + v;
  }
  *s = p;
  *out = n;
  return true;
}
static bool translation_key(const char* s, spec_translation* t) {
  memset(t, 0, sizeof(*t));
  if (strncmp(s, "service:", 8)) return false;
  s += 8;
  if (!key_number(&s, &t->siid) || !t->siid) return false;
  t->kind = 1;
  if (!*s) return true;
  if (!strncmp(s, ":property:", 10)) {
    t->kind = 2;
    s += 10;
  } else if (!strncmp(s, ":action:", 8)) {
    t->kind = 3;
    s += 8;
  } else
    return false;
  if (!key_number(&s, &t->iid) || !t->iid) return false;
  if (!*s) return true;
  if (t->kind != 2 || strncmp(s, ":valuelist:", 11)) return false;
  t->kind = 4;
  s += 11;
  return key_number(&s, &t->ordinal) && !*s;
}
static int translation_compare(const void* aa, const void* bb) {
  const spec_translation *a = aa, *b = bb;
#define CMP_FIELD(f) \
  if (a->f != b->f) return a->f < b->f ? -1 : 1
  CMP_FIELD(kind);
  CMP_FIELD(siid);
  CMP_FIELD(iid);
  CMP_FIELD(ordinal);
#undef CMP_FIELD
  return 0;
}
static void index_translations(spec_work* w) {
  int data = mj_json_key(&w->lang, 0, "data");
  if (!token_type(&w->lang, data, JSMN_OBJECT)) return;
  int obj = mj_json_key(&w->lang, data, "zh_cn");
  if (!token_type(&w->lang, obj, JSMN_OBJECT)) return;
  int end = mj_json_skip(&w->lang, obj);
  if (end <= obj || end > w->lang.count) return;
  /* Upper bound, independent of jsmn's object-size convention. Not persisted. */
  size_t count = (size_t)(end - obj) / 2;
  if (!count) return;
  w->translations = calloc(count, sizeof(*w->translations));
  if (!w->translations) {
    w->oom = true;
    return;
  }
  int entries = 0;
  for (int k = obj + 1; k + 1 < end;) {
    char key[100];
    spec_translation t;
    int value = k + 1;
    if (mj_json_string(&w->lang, k, key, sizeof(key)) && translation_key(key, &t) &&
        token_type(&w->lang, value, JSMN_STRING) && w->lang.tokens[value].end > w->lang.tokens[value].start) {
      t.token = value;
      w->translations[w->translation_count++] = t;
    }
    int next = mj_json_skip(&w->lang, value);
    if (next <= k || next > end) break;
    k = next;
    if ((++entries & 31) == 0 && mj_cancelled()) return;
  }
  qsort(w->translations, (size_t)w->translation_count, sizeof(*w->translations), translation_compare);
}
static bool translated(spec_work* w, int kind, int siid, int iid, int ordinal, char* out, size_t cap) {
  spec_translation key = {kind, siid, iid, ordinal, 0};
  int lo = 0, hi = w->translation_count;
  while (lo < hi) {
    int mid = lo + (hi - lo) / 2;
    int cmp = translation_compare(&key, &w->translations[mid]);
    if (cmp < 0)
      hi = mid;
    else if (cmp > 0)
      lo = mid + 1;
    else
      return label_token(w, &w->lang, w->translations[mid].token, out, cap);
  }
  return false;
}
static void object_label(spec_work* w, int obj, int kind, int siid, int iid, const char* type, char* out, size_t cap) {
  if (translated(w, kind, siid, iid, 0, out, cap)) return;
  const char* local = local_label(type);
  if (local) {
    text_copy(out, cap, local);
    return;
  }
  if (!label_token(w, &w->doc, mj_json_key(&w->doc, obj, "description"), out, cap))
    if (!text_copy(out, cap, type)) w->out->truncated = true;
}
static int int_compare(const void* aa, const void* bb) {
  int a = *(const int*)aa, b = *(const int*)bb;
  return a < b ? -1 : a != b;
}
/* Reject ambiguous IDs, including entries omitted by the compact selection. */
static bool unique_ids(spec_work* w, int array) {
  if (!token_type(&w->doc, array, JSMN_ARRAY)) return false;
  int end = mj_json_skip(&w->doc, array), count = 0;
  if (end <= array || end > w->doc.count) return false;
  size_t need = (size_t)w->doc.tokens[array].size;
  if (need > w->ids_cap) {
    int* p = realloc(w->ids, need * sizeof(*p));
    if (!p) {
      w->oom = true;
      return false;
    }
    w->ids = p;
    w->ids_cap = need;
  }
  for (int t = array + 1; t < end; t = mj_json_skip(&w->doc, t)) {
    if (mj_cancelled()) return false;
    int id = json_id(&w->doc, mj_json_key(&w->doc, t, "iid"));
    if (id > 0) {
      if ((size_t)count >= need) return false;
      w->ids[count++] = id;
    }
  }
  if (count > 1) qsort(w->ids, (size_t)count, sizeof(*w->ids), int_compare);
  for (int i = 1; i < count; ++i)
    if (w->ids[i] == w->ids[i - 1]) return false;
  return true;
}
static bool range_valid(const mj_prop* p) {
  if (!p->numeric ||
      !(p->min >= -DBL_MAX && p->max <= DBL_MAX && p->min <= p->max && p->step > 0 && p->step <= DBL_MAX))
    return false;
  if (!strcmp(p->format, "float")) return p->min >= -FLT_MAX && p->max <= FLT_MAX && p->step <= FLT_MAX;
  if (!strcmp(p->format, "double")) return true;
  /* Shared range fields are doubles. Do not offer lossy 64-bit integer steps. */
  double lo = -9007199254740991.0, hi = 9007199254740991.0;
  if (!strcmp(p->format, "uint8")) {
    lo = 0;
    hi = 255;
  } else if (!strcmp(p->format, "uint16")) {
    lo = 0;
    hi = 65535;
  } else if (!strcmp(p->format, "uint32")) {
    lo = 0;
    hi = 4294967295.0;
  } else if (!strcmp(p->format, "uint64"))
    lo = 0;
  else if (!strcmp(p->format, "int8")) {
    lo = -128;
    hi = 127;
  } else if (!strcmp(p->format, "int16")) {
    lo = -32768;
    hi = 32767;
  } else if (!strcmp(p->format, "int32") || !strcmp(p->format, "int")) {
    lo = -2147483648.0;
    hi = 2147483647.0;
  }
  if (p->min < lo || p->max > hi || p->step > 9007199254740991.0) return false;
  return p->min == (double)(int64_t)p->min && p->max == (double)(int64_t)p->max && p->step == (double)(int64_t)p->step;
}
static void parse_choices(spec_work* w, int array, mj_prop* p) {
  if (array < 0) return;
  if (!token_type(&w->doc, array, JSMN_ARRAY)) {
    w->out->truncated = true;
    return;
  }
  int end = mj_json_skip(&w->doc, array), ordinal = 0;
  for (int t = array + 1; t < end; t = mj_json_skip(&w->doc, t), ++ordinal) {
    if (mj_cancelled()) return;
    if (p->choice_count == MJ_MAX_CHOICES) {
      w->out->truncated = true;
      continue;
    }
    mj_choice* c = &p->choices[p->choice_count];
    if (!token_type(&w->doc, t, JSMN_OBJECT) ||
        !mj_json_raw(&w->doc, mj_json_key(&w->doc, t, "value"), c->value, sizeof(c->value)) ||
        !choice_valid(p, c->value)) {
      w->out->truncated = true;
      continue;
    }
    bool duplicate = false;
    for (int i = 0; i < p->choice_count; ++i)
      if (same_value(p, c->value, p->choices[i].value)) duplicate = true;
    if (duplicate) {
      w->out->truncated = true;
      continue;
    }
    if (!translated(w, 4, p->siid, p->piid, ordinal, c->label, sizeof(c->label)) &&
        !label_token(w, &w->doc, mj_json_key(&w->doc, t, "description"), c->label, sizeof(c->label)))
      text_copy(c->label, sizeof(c->label), c->value);
    ++p->choice_count;
  }
}
static void parse_property(spec_work* w, int obj, int siid, const char* service) {
  mj_prop* p = &w->candidate;
  memset(p, 0, sizeof(*p));
  p->siid = siid;
  p->piid = json_id(&w->doc, mj_json_key(&w->doc, obj, "iid"));
  int access = mj_json_key(&w->doc, obj, "access");
  if (!token_type(&w->doc, obj, JSMN_OBJECT) || p->piid < 1 ||
      !type_from_json(&w->doc, obj, "property", p->type, sizeof(p->type)) ||
      !mj_json_string(&w->doc, mj_json_key(&w->doc, obj, "format"), p->format, sizeof(p->format)) ||
      !identifier(p->format) || !token_type(&w->doc, access, JSMN_ARRAY)) {
    w->out->truncated = true;
    return;
  }
  int end = mj_json_skip(&w->doc, access);
  for (int t = access + 1; t < end; t = mj_json_skip(&w->doc, t)) {
    if (!token_type(&w->doc, t, JSMN_STRING)) {
      w->out->truncated = true;
      return;
    }
    if (mj_json_equal(&w->doc, t, "read")) p->readable = true;
    if (mj_json_equal(&w->doc, t, "write")) p->writable = true;
  }
  derive_format(p);
  text_copy(p->service, sizeof(p->service), service);
  if (!p->readable && !(p->writable && (p->is_bool || common_service(service)))) return;
  object_label(w, obj, 2, siid, p->piid, p->type, p->name, sizeof(p->name));
  int unit = mj_json_key(&w->doc, obj, "unit");
  if (unit >= 0 && !mj_json_equal(&w->doc, unit, "none")) label_token(w, &w->doc, unit, p->unit, sizeof(p->unit));
  int range = mj_json_key(&w->doc, obj, "value-range");
  if (range >= 0) {
    if (token_type(&w->doc, range, JSMN_ARRAY) && w->doc.tokens[range].size == 3 &&
        json_number(&w->doc, mj_json_at(&w->doc, range, 0), &p->min) &&
        json_number(&w->doc, mj_json_at(&w->doc, range, 1), &p->max) &&
        json_number(&w->doc, mj_json_at(&w->doc, range, 2), &p->step) && range_valid(p))
      p->has_range = true;
    else {
      p->min = p->max = p->step = 0;
      w->out->truncated = true;
    }
  }
  parse_choices(w, mj_json_key(&w->doc, obj, "value-list"), p);
  /* valid/value deliberately remain zero: a schema never implies a live state. */
  keep_property(w->out, p);
}
static bool input_exists(const mj_json* d, int props, int id) {
  if (!token_type(d, props, JSMN_ARRAY)) return false;
  int end = mj_json_skip(d, props);
  for (int t = props + 1; t < end; t = mj_json_skip(d, t)) {
    if (json_id(d, mj_json_key(d, t, "iid")) == id) return true;
    if (mj_cancelled()) return false;
  }
  return false;
}
static void parse_action(spec_work* w, int obj, int siid, int props) {
  mj_action a = {0};
  a.siid = siid;
  a.aiid = json_id(&w->doc, mj_json_key(&w->doc, obj, "iid"));
  int in = mj_json_key(&w->doc, obj, "in");
  if (a.aiid < 1 || !type_from_json(&w->doc, obj, "action", a.type, sizeof(a.type)) ||
      !token_type(&w->doc, in, JSMN_ARRAY)) {
    w->out->truncated = true;
    return;
  }
  int end = mj_json_skip(&w->doc, in);
  for (int t = in + 1; t < end; t = mj_json_skip(&w->doc, t)) {
    int id = json_id(&w->doc, t);
    if (id < 1 || !input_exists(&w->doc, props, id) || a.input_count == SPEC_MAX_INPUTS) {
      w->out->truncated = true;
      return; /* Invalid inputs must NEVER turn into a zero-input action. */
    }
    ++a.input_count;
  }
  object_label(w, obj, 3, siid, a.aiid, a.type, a.name, sizeof(a.name));
  /* Shared ABI has only input_count; nonzero-input actions are not UI buttons. */
  keep_action(w->out, &a);
}
static bool parse_spec(spec_work* w) {
  mj_json* d = &w->doc;
  char type[64], actual[192];
  if (!token_type(d, 0, JSMN_OBJECT) || !mj_json_string(d, mj_json_key(d, 0, "type"), actual, sizeof(actual)) ||
      strcmp(w->urn, actual) || !urn_type(actual, "device", type, sizeof(type)))
    return false;
  int services = mj_json_key(d, 0, "services");
  if (!unique_ids(w, services)) return false;
  text_copy(w->out->urn, sizeof(w->out->urn), w->urn);
  object_label(w, 0, 0, 0, 0, type, w->out->name, sizeof(w->out->name));
  int end = mj_json_skip(d, services);
  for (int s = services + 1; s < end; s = mj_json_skip(d, s)) {
    if (mj_cancelled()) return false;
    int siid = json_id(d, mj_json_key(d, s, "iid"));
    if (siid < 1 || !type_from_json(d, s, "service", type, sizeof(type))) {
      w->out->truncated = true;
      continue;
    }
    /* Official parser omits serial/model/firmware metadata, not device state. */
    if (!strcmp(type, "device-information")) continue;
    int props = mj_json_key(d, s, "properties");
    if (props >= 0) {
      if (!unique_ids(w, props)) return false;
      int stop = mj_json_skip(d, props);
      for (int p = props + 1; p < stop; p = mj_json_skip(d, p)) {
        if (mj_cancelled()) return false;
        parse_property(w, p, siid, type);
        if (w->oom) return false;
      }
    }
    int acts = mj_json_key(d, s, "actions");
    if (acts >= 0) {
      if (!unique_ids(w, acts)) return false;
      int stop = mj_json_skip(d, acts);
      for (int a = acts + 1; a < stop; a = mj_json_skip(d, a)) {
        if (mj_cancelled()) return false;
        parse_action(w, a, siid, props);
        if (w->oom) return false;
      }
    }
  }
  return !w->oom && !mj_cancelled();
}

/* Versioned, bounds-checked wire format. No pointers, token/array indexes,
 * padding, native bools, or live property values are written. Integers are LE;
 * range doubles are locale-independent JSON-number text on the BoBo C locale. */
typedef struct {
  unsigned char* buf;
  size_t pos, cap;
  bool ok;
} spec_wire;
static void put_bytes(spec_wire* w, const void* src, size_t n) {
  if (!w->ok || n > w->cap - w->pos) {
    w->ok = false;
    return;
  }
  memcpy(w->buf + w->pos, src, n);
  w->pos += n;
}
static void put_uint(spec_wire* w, uint32_t n, int bytes) {
  unsigned char b[4];
  for (int i = 0; i < bytes; ++i) {
    b[i] = (unsigned char)n;
    n >>= 8;
  }
  put_bytes(w, b, (size_t)bytes);
}
static uint32_t get_uint(spec_wire* w, int bytes) {
  if (!w->ok || (size_t)bytes > w->cap - w->pos) {
    w->ok = false;
    return 0;
  }
  uint32_t n = 0;
  for (int i = 0; i < bytes; ++i) n |= (uint32_t)w->buf[w->pos++] << (i * 8);
  return n;
}
static void put_string(spec_wire* w, const char* s) {
  size_t n = strlen(s);
  if (n > 65535) {
    w->ok = false;
    return;
  }
  put_uint(w, (uint32_t)n, 2);
  put_bytes(w, s, n);
}
static bool text_valid(const unsigned char* s, size_t len) {
  for (size_t i = 0; i < len;) {
    unsigned char c = s[i++];
    if (c < 32 || c == 127) return false;
    if (c < 128) continue;
    unsigned need;
    uint32_t v, min;
    if (c >= 0xc2 && c <= 0xdf) {
      need = 1;
      v = c & 31;
      min = 0x80;
    } else if (c >= 0xe0 && c <= 0xef) {
      need = 2;
      v = c & 15;
      min = 0x800;
    } else if (c >= 0xf0 && c <= 0xf4) {
      need = 3;
      v = c & 7;
      min = 0x10000;
    } else
      return false;
    if (need > len - i) return false;
    while (need--) {
      c = s[i++];
      if ((c & 0xc0) != 0x80) return false;
      v = (v << 6) | (c & 63);
    }
    if (v < min || v > 0x10ffff || (v >= 0xd800 && v <= 0xdfff)) return false;
  }
  return true;
}
static void get_string(spec_wire* w, char* dst, size_t cap) {
  size_t n = get_uint(w, 2);
  if (!w->ok || n >= cap || n > w->cap - w->pos || !text_valid(w->buf + w->pos, n)) {
    w->ok = false;
    if (cap) dst[0] = 0;
    return;
  }
  memcpy(dst, w->buf + w->pos, n);
  dst[n] = 0;
  w->pos += n;
}
static void put_number(spec_wire* w, double n) {
  char s[40];
  snprintf(s, sizeof(s), "%.17g", n);
  put_string(w, s);
}
static double get_number(spec_wire* w) {
  char s[40];
  double n = 0;
  get_string(w, s, sizeof(s));
  if (!w->ok || !number_text(s, &n)) w->ok = false;
  return n;
}
static uint32_t header_uint(const unsigned char* p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static bool header_valid(const unsigned char* p, const char* urn) {
  uint32_t size = header_uint(p + 12);
  return !memcmp(p, spec_magic, 8) && header_uint(p + 8) == SPEC_VERSION && size > SPEC_HEADER &&
         size <= SPEC_CACHE_MAX && header_uint(p + 16) == mj_hash(urn, strlen(urn));
}
static size_t encode_cache(const mj_spec* s, unsigned char* buf) {
  spec_wire w = {buf, SPEC_HEADER, SPEC_CACHE_MAX, true};
  put_string(&w, s->urn);
  put_string(&w, s->name);
  put_uint(&w, s->truncated ? 1 : 0, 1);
  put_uint(&w, (uint32_t)s->prop_count, 2);
  put_uint(&w, (uint32_t)s->action_count, 2);
  for (int i = 0; i < s->prop_count; ++i) {
    if (mj_cancelled()) return 0;
    const mj_prop* p = &s->props[i];
    put_uint(&w, (uint32_t)p->siid, 4);
    put_uint(&w, (uint32_t)p->piid, 4);
    put_uint(&w, (p->readable ? 1u : 0u) | (p->writable ? 2u : 0u) | (p->has_range ? 4u : 0u), 1);
    put_string(&w, p->type);
    put_string(&w, p->service);
    put_string(&w, p->name);
    put_string(&w, p->unit);
    put_string(&w, p->format);
    if (p->has_range) {
      put_number(&w, p->min);
      put_number(&w, p->max);
      put_number(&w, p->step);
    }
    put_uint(&w, (uint32_t)p->choice_count, 2);
    for (int j = 0; j < p->choice_count; ++j) {
      put_string(&w, p->choices[j].value);
      put_string(&w, p->choices[j].label);
    }
  }
  for (int i = 0; i < s->action_count; ++i) {
    const mj_action* a = &s->actions[i];
    put_uint(&w, (uint32_t)a->siid, 4);
    put_uint(&w, (uint32_t)a->aiid, 4);
    put_uint(&w, (uint32_t)a->input_count, 4);
    put_string(&w, a->type);
    put_string(&w, a->name);
  }
  if (!w.ok) return 0;
  size_t size = w.pos;
  w.pos = 0;
  put_bytes(&w, spec_magic, sizeof(spec_magic));
  put_uint(&w, SPEC_VERSION, 4);
  put_uint(&w, (uint32_t)size, 4);
  put_uint(&w, mj_hash(s->urn, strlen(s->urn)), 4);
  put_uint(&w, mj_hash(buf + SPEC_HEADER, size - SPEC_HEADER), 4);
  return size;
}
static int get_id(spec_wire* w) {
  uint32_t id = get_uint(w, 4);
  if (!id || id > INT_MAX) {
    w->ok = false;
    return 0;
  }
  return (int)id;
}
static bool decode_cache(unsigned char* buf, size_t size, const char* urn, mj_spec* s) {
  if (size < SPEC_HEADER || !header_valid(buf, urn) || header_uint(buf + 12) != size ||
      header_uint(buf + 20) != mj_hash(buf + SPEC_HEADER, size - SPEC_HEADER))
    return false;
  spec_wire w = {buf, SPEC_HEADER, size, true};
  get_string(&w, s->urn, sizeof(s->urn));
  get_string(&w, s->name, sizeof(s->name));
  if (!w.ok || strcmp(s->urn, urn) || !s->name[0]) return false;
  unsigned flags = get_uint(&w, 1);
  s->truncated = flags != 0;
  s->prop_count = (int)get_uint(&w, 2);
  s->action_count = (int)get_uint(&w, 2);
  if (!w.ok || flags > 1 || s->prop_count > MJ_MAX_PROPS || s->action_count > MJ_MAX_ACTIONS) return false;
  for (int i = 0; i < s->prop_count; ++i) {
    if (mj_cancelled()) return false;
    mj_prop* p = &s->props[i];
    p->siid = get_id(&w);
    p->piid = get_id(&w);
    flags = get_uint(&w, 1);
    if (flags > 7 || !(flags & 3)) return false;
    p->readable = (flags & 1) != 0;
    p->writable = (flags & 2) != 0;
    p->has_range = (flags & 4) != 0;
    get_string(&w, p->type, sizeof(p->type));
    get_string(&w, p->service, sizeof(p->service));
    get_string(&w, p->name, sizeof(p->name));
    get_string(&w, p->unit, sizeof(p->unit));
    get_string(&w, p->format, sizeof(p->format));
    if (!w.ok || !identifier(p->type) || !identifier(p->service) || !identifier(p->format) || !p->name[0]) return false;
    derive_format(p);
    if (!strcmp(p->service, "device-information") ||
        (!p->readable && !(p->writable && (p->is_bool || common_service(p->service)))))
      return false;
    if (p->has_range) {
      p->min = get_number(&w);
      p->max = get_number(&w);
      p->step = get_number(&w);
      if (!w.ok || !range_valid(p)) return false;
    }
    p->choice_count = (int)get_uint(&w, 2);
    if (!w.ok || p->choice_count > MJ_MAX_CHOICES) return false;
    for (int j = 0; j < p->choice_count; ++j) {
      get_string(&w, p->choices[j].value, sizeof(p->choices[j].value));
      get_string(&w, p->choices[j].label, sizeof(p->choices[j].label));
      if (!w.ok || !p->choices[j].label[0] || !choice_valid(p, p->choices[j].value)) return false;
      for (int k = 0; k < j; ++k)
        if (same_value(p, p->choices[j].value, p->choices[k].value)) return false;
    }
    for (int j = 0; j < i; ++j)
      if (p->siid == s->props[j].siid && (p->piid == s->props[j].piid || strcmp(p->service, s->props[j].service)))
        return false;
    p->valid = false;
    p->value[0] = 0;
  }
  for (int i = 0; i < s->action_count; ++i) {
    mj_action* a = &s->actions[i];
    a->siid = get_id(&w);
    a->aiid = get_id(&w);
    uint32_t count = get_uint(&w, 4);
    if (count > SPEC_MAX_INPUTS) return false;
    a->input_count = (int)count;
    get_string(&w, a->type, sizeof(a->type));
    get_string(&w, a->name, sizeof(a->name));
    if (!w.ok || !identifier(a->type) || !a->name[0]) return false;
    for (int j = 0; j < i; ++j)
      if (a->siid == s->actions[j].siid && a->aiid == s->actions[j].aiid) return false;
  }
  if (!w.ok || w.pos != w.cap) return false;
  qsort(s->props, (size_t)s->prop_count, sizeof(*s->props), prop_compare);
  qsort(s->actions, (size_t)s->action_count, sizeof(*s->actions), action_compare);
  return true;
}
static bool read_cache(const char* name, const char* urn, mj_spec* s) {
  unsigned char header[SPEC_HEADER];
  if (mj_cancelled()) return false;
  int n = bobo_file_read(name, header, sizeof(header));
  if (mj_cancelled() || n != (int)sizeof(header) || !header_valid(header, urn)) return false;
  size_t size = header_uint(header + 12);
  unsigned char* buf = malloc(size + 1); /* +1 detects trailing data without file_size. */
  if (!buf) return false;
  n = bobo_file_read(name, buf, size + 1);
  bool ok =
      !mj_cancelled() && n == (int)size && !memcmp(header, buf, sizeof(header)) && decode_cache(buf, size, urn, s);
  free(buf);
  return ok;
}
static void write_cache(const char* name, const mj_spec* s) {
  if (mj_cancelled()) return;
  unsigned char* buf = malloc(SPEC_CACHE_MAX + 1);
  if (!buf) return; /* A cache write is best effort; the parsed spec is usable. */
  size_t size = encode_cache(s, buf);
  if (size && !mj_cancelled()) {
    unsigned char header[SPEC_HEADER];
    memcpy(header, buf, sizeof(header));
    if (bobo_file_write(name, buf, size) && !mj_cancelled()) {
      int n = bobo_file_read(name, buf, size + 1);
      bool verified = n == (int)size && !memcmp(header, buf, sizeof(header)) &&
                      header_uint(buf + 20) == mj_hash(buf + SPEC_HEADER, size - SPEC_HEADER);
      /* Non-atomic writes are harmless: every subsequent read validates anew.
       * No rename/remove API is assumed. A failed write never poisons live state. */
      if (!verified) bobo_log("MIoT spec cache verification failed");
    }
  }
  free(buf);
}

bool mj_load_spec(const char* urn, mj_spec* out) {
  if (!out) return false;
  if (!urn_valid(urn, "device")) {
    memset(out, 0, sizeof(*out));
    text_copy(mj.error, sizeof(mj.error), "设备规格标识无效");
    return false;
  }
  spec_work* w = calloc(1, sizeof(*w));
  if (!w) {
    memset(out, 0, sizeof(*out));
    text_copy(mj.error, sizeof(mj.error), "内存不足，无法加载设备规格");
    return false;
  }
  text_copy(w->urn, sizeof(w->urn), urn); /* Allow urn == out->urn. */
  w->out = out;
  memset(out, 0, sizeof(*out));
  char name[32];
  snprintf(name, sizeof(name), "spec-%08x.bin", (unsigned)mj_hash(w->urn, strlen(w->urn)));
  char *body = NULL, *language = NULL;
  bool ok = false;
  if (mj_cancelled()) goto finish;
  mj_progress("读取设备规格…"); /* Callback refreshes, releasing the drawing lock. */
  if (read_cache(name, w->urn, out)) {
    ok = true;
    goto finish;
  }
  memset(out, 0, sizeof(*out));
  if (mj_cancelled()) goto finish;
  mj_url_encode(w->urn, w->encoded, sizeof(w->encoded));
  snprintf(w->url, sizeof(w->url), "https://miot-spec.org/miot-spec-v2/instance?type=%s", w->encoded);
  mj_progress("下载设备规格…");
  if (mj_cancelled() || !mj_get_url(w->url, &body) || mj_cancelled()) goto finish;
  if (!body || !mj_json_parse(&w->doc, body)) {
    text_copy(mj.error, sizeof(mj.error), "设备规格响应不完整或格式无效，请重试");
    goto finish;
  }
  snprintf(w->url, sizeof(w->url), "https://miot-spec.org/instance/v2/multiLanguage?urn=%s", w->encoded);
  mj_progress("读取中文规格名称…");
  if (mj_cancelled()) goto finish;
  if (mj_get_url(w->url, &language) && language && !mj_cancelled() && mj_json_parse(&w->lang, language))
    index_translations(w);
  if (mj_cancelled()) goto finish;
  mj.error[0] = 0; /* Missing translations are optional; local Chinese is usable. */
  mj_progress("整理设备规格…");
  if (w->oom || !parse_spec(w)) {
    text_copy(mj.error, sizeof(mj.error), w->oom ? "内存不足，无法解析设备规格" : "设备规格内容无效，请重试");
    goto finish;
  }
  if (mj_cancelled()) goto finish;
  mj_progress("缓存设备规格…");
  write_cache(name, out);
  ok = !mj_cancelled();
finish:
  mj_json_free(&w->doc);
  mj_json_free(&w->lang);
  free(w->translations);
  free(w->scratch);
  free(w->ids);
  free(body);
  free(language);
  free(w);
  if (ok)
    mj.error[0] = 0;
  else {
    memset(out, 0, sizeof(*out));
    if (mj_cancelled())
      text_copy(mj.error, sizeof(mj.error), "已取消加载设备规格");
    else if (!mj.error[0])
      text_copy(mj.error, sizeof(mj.error), "无法加载设备规格，请重试");
  }
  return ok;
}

static const char* display_unit(const char* unit) {
  static const spec_label units[] = {
      {"celsius", "℃"}, {"percentage", "%"}, {"kelvin", "K"}, {"lux", "lx"},   {"micrograms-per-cubic-meter", "μg/m³"},
      {"ppm", "ppm"},   {"watt", "W"},       {"volt", "V"},   {"ampere", "A"}, {"none", ""}};
  for (size_t i = 0; i < sizeof(units) / sizeof(units[0]); ++i)
    if (!strcmp(unit, units[i].type)) return units[i].label;
  return unit;
}
static bool live_value(const mj_prop* p, char* out, size_t cap) {
  if (!p->valid || !p->value[0]) return false;
  if (p->is_bool) {
    if (!strcmp(p->value, "true")) {
      text_copy(out, cap, "开");
      return true;
    }
    if (!strcmp(p->value, "false")) {
      text_copy(out, cap, "关");
      return true;
    }
    return false;
  }
  for (int i = 0; i < p->choice_count && i < MJ_MAX_CHOICES; ++i)
    if (same_value(p, p->value, p->choices[i].value)) {
      text_copy(out, cap, p->choices[i].label);
      return true;
    }
  if (p->numeric) {
    double n;
    if (!numeric_value(p->format, p->value) || !number_text(p->value, &n)) return false;
    char raw[40];
    snprintf(raw, sizeof(raw), "%.6g", n);
    snprintf(out, cap, "%s%s", raw, display_unit(p->unit));
    return true;
  }
  mj_json d = {0};
  bool ok =
      mj_json_parse(&d, p->value) && d.count == 1 && token_type(&d, 0, JSMN_STRING) && mj_json_string(&d, 0, out, cap);
  mj_json_free(&d);
  if (ok)
    for (char* c = out; *c; ++c)
      if ((unsigned char)*c < 32 || *c == 127) *c = ' ';
  return ok && out[0];
}
static const mj_prop* primary_switch(const mj_spec* spec) {
  char type[64];
  /* Only known one-to-one device/service types can expose a power shortcut.
   * Truncation may have hidden another candidate; keep controls in detail. */
  if (spec->truncated || !urn_type(spec->urn, "device", type, sizeof(type)) || common_service(type) != 2) return NULL;
  const mj_prop* power = NULL;
  int siid = 0;
  for (int i = 0; i < spec->prop_count; ++i) {
    const mj_prop* p = &spec->props[i];
    if (strcmp(p->service, type)) continue;
    if (p->siid <= 0 || (siid && siid != p->siid)) return NULL;
    siid = p->siid;
    if (!p->is_bool || strcmp(p->type, "on")) continue;
    if (power) return NULL;
    power = p;
  }
  return power && power->readable && power->writable ? power : NULL;
}
void mj_spec_summary(mj_device* device, const mj_spec* spec) {
  if (!device) return;
  device->main_valid = device->main_bool = device->main_on = false;
  device->main_siid = device->main_piid = 0;
  device->summary[0] = 0;
  if (!spec || strcmp(device->urn, spec->urn) || spec->prop_count < 0 || spec->prop_count > MJ_MAX_PROPS) {
    text_copy(device->summary, sizeof(device->summary), device->online ? "待刷新" : "离线");
    return;
  }
  const mj_prop* power = primary_switch(spec);
  const mj_prop *primary = power, *secondary = NULL;
  char value[128];
  for (int i = 0; i < spec->prop_count; ++i) {
    const mj_prop* p = &spec->props[i];
    if (p == primary || !p->readable || !live_value(p, value, sizeof(value))) continue;
    if (!secondary || prop_compare(p, secondary) < 0) secondary = p;
  }
  if (!primary) {
    primary = secondary;
    secondary = NULL;
  }
  if (primary) {
    device->main_siid = primary->siid;
    device->main_piid = primary->piid;
    /* Auxiliary/ambiguous/unknown-device switches stay on the detail page. */
    device->main_bool = power && primary == power;
  }
  if (!device->online) {
    text_copy(device->summary, sizeof(device->summary), "离线");
    return;
  }
  if (primary && live_value(primary, value, sizeof(value))) {
    device->main_valid = true;
    device->main_on = primary->is_bool && !strcmp(primary->value, "true");
    char line[240];
    if (primary->is_bool && !strcmp(primary->type, "on"))
      text_copy(line, sizeof(line), value);
    else
      snprintf(line, sizeof(line), "%s %s", primary->name, value);
    text_copy(device->summary, sizeof(device->summary), line);
  }
  if (secondary && live_value(secondary, value, sizeof(value))) {
    char line[336];
    snprintf(line, sizeof(line), "%s%s%s %s", device->summary, device->summary[0] ? " · " : "", secondary->name, value);
    text_copy(device->summary, sizeof(device->summary), line);
  }
  if (!device->summary[0]) text_copy(device->summary, sizeof(device->summary), "待刷新");
}
