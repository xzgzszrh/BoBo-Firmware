#include "json.h"

#include <float.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Includes the largest complete HTTP body; offsets and counts still fit int.
 * The source must be NUL-terminated, immutable, and alive until mj_json_free.
 * A doc must be freed before parsing into it again. Failed parses leave it empty. */
#define MJ_JSON_MAX_BYTES (256u * 1024u)

static bool digit(char c) { return c >= '0' && c <= '9'; }
static bool space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

static bool hex4(const char* s, size_t end, size_t* p, uint32_t* out) {
  if (*p > end || end - *p < 4) return false;
  uint32_t n = 0;
  for (int i = 0; i < 4; i++) {
    unsigned char c = (unsigned char)s[(*p)++];
    unsigned v;
    if (c >= '0' && c <= '9')
      v = c - '0';
    else if (c >= 'A' && c <= 'F')
      v = c - 'A' + 10;
    else if (c >= 'a' && c <= 'f')
      v = c - 'a' + 10;
    else
      return false;
    n = n * 16 + v;
  }
  *out = n;
  return true;
}

/* One Unicode scalar from JSON string contents, bounded by end (not strlen).
 * Validates raw UTF-8, JSON escapes, and UTF-16 surrogate pairing together. */
static bool string_char(const char* s, size_t end, size_t* p, uint32_t* out) {
  if (*p >= end) return false;
  unsigned char c = (unsigned char)s[(*p)++];
  if (c < 0x20 || c == '"') return false;
  uint32_t n = c;
  if (c == '\\') {
    if (*p >= end) return false;
    c = (unsigned char)s[(*p)++];
    switch (c) {
      case '"':
      case '\\':
      case '/':
        n = c;
        break;
      case 'b':
        n = '\b';
        break;
      case 'f':
        n = '\f';
        break;
      case 'n':
        n = '\n';
        break;
      case 'r':
        n = '\r';
        break;
      case 't':
        n = '\t';
        break;
      case 'u':
        if (!hex4(s, end, p, &n)) return false;
        if (n >= 0xD800 && n <= 0xDBFF) {
          uint32_t low;
          if (end - *p < 6 || s[*p] != '\\' || s[*p + 1] != 'u') return false;
          *p += 2;
          if (!hex4(s, end, p, &low) || low < 0xDC00 || low > 0xDFFF) return false;
          n = 0x10000 + ((n - 0xD800) << 10) + low - 0xDC00;
        } else if (n >= 0xDC00 && n <= 0xDFFF)
          return false;
        break;
      default:
        return false;
    }
  } else if (c >= 0x80) {
    size_t extra;
    uint32_t min;
    if (c >= 0xC2 && c <= 0xDF) {
      extra = 1;
      n = c & 0x1F;
      min = 0x80;
    } else if (c >= 0xE0 && c <= 0xEF) {
      extra = 2;
      n = c & 0x0F;
      min = 0x800;
    } else if (c >= 0xF0 && c <= 0xF4) {
      extra = 3;
      n = c & 0x07;
      min = 0x10000;
    } else
      return false;
    if (extra > end - *p) return false;
    for (size_t i = 0; i < extra; i++) {
      c = (unsigned char)s[(*p)++];
      if (c < 0x80 || c > 0xBF) return false;
      n = (n << 6) | (c & 0x3F);
    }
    if (n < min || n > 0x10FFFF || (n >= 0xD800 && n <= 0xDFFF)) return false;
  }
  *out = n;
  return true;
}

static size_t to_utf8(uint32_t n, char bytes[4]) {
  if (n < 0x80) {
    bytes[0] = (char)n;
    return 1;
  }
  size_t len;
  if (n < 0x800) {
    bytes[0] = (char)(0xC0 | (n >> 6));
    len = 2;
  } else if (n < 0x10000) {
    bytes[0] = (char)(0xE0 | (n >> 12));
    len = 3;
  } else {
    bytes[0] = (char)(0xF0 | (n >> 18));
    len = 4;
  }
  for (size_t i = 1; i < len; i++) bytes[i] = (char)(0x80 | ((n >> (6 * (len - 1 - i))) & 63));
  return len;
}

static bool scan_string(const char* s, size_t len, size_t* p) {
  if (*p >= len || s[*p] != '"') return false;
  (*p)++;
  while (*p < len) {
    if (s[*p] == '"') {
      (*p)++;
      return true;
    }
    uint32_t scalar;
    if (!string_char(s, len, p, &scalar)) return false;
  }
  return false;
}

/* RFC 8259 number, stopping before the following grammar delimiter. */
static bool scan_number(const char* s, size_t len, size_t* p) {
  size_t i = *p;
  if (i < len && s[i] == '-') i++;
  if (i >= len) return false;
  if (s[i] == '0')
    i++;
  else {
    if (s[i] < '1' || s[i] > '9') return false;
    do {
      i++;
    } while (i < len && digit(s[i]));
  }
  if (i < len && s[i] == '.') {
    i++;
    if (i >= len || !digit(s[i])) return false;
    do {
      i++;
    } while (i < len && digit(s[i]));
  }
  if (i < len && (s[i] == 'e' || s[i] == 'E')) {
    i++;
    if (i < len && (s[i] == '+' || s[i] == '-')) i++;
    if (i >= len || !digit(s[i])) return false;
    do {
      i++;
    } while (i < len && digit(s[i]));
  }
  *p = i;
  return true;
}

/* jsmn is a tokenizer, not a complete JSON validator. This nonrecursive pass
 * checks every delimiter and scalar, then gives the exact token allocation size.
 * The grammar stack grows only with nesting, on PSRAM instead of the 12KB task
 * stack. It is freed BEFORE allocating the token array (at most ~2.5 MiB). */
static int validate(const char* s, size_t len) {
  enum { ARRAY_FIRST, ARRAY_VALUE, ARRAY_AFTER, OBJECT_FIRST, OBJECT_KEY, OBJECT_COLON, OBJECT_VALUE, OBJECT_AFTER };
  unsigned char* stack = NULL;
  size_t depth = 0, capacity = 0, p = 0;
  int count = 0;
  bool root = false;
  for (;;) {
    while (p < len && space(s[p])) p++;
    if (!depth && root) {
      free(stack);
      return p == len ? count : 0;
    }
    if (p == len) break;
    if (depth) {
      unsigned char state = stack[depth - 1];
      if ((state == ARRAY_FIRST || state == ARRAY_AFTER) && s[p] == ']') {
        depth--;
        p++;
        continue;
      }
      if ((state == OBJECT_FIRST || state == OBJECT_AFTER) && s[p] == '}') {
        depth--;
        p++;
        continue;
      }
      if (state == ARRAY_AFTER || state == OBJECT_AFTER) {
        if (s[p++] != ',') break;
        stack[depth - 1] = state == ARRAY_AFTER ? ARRAY_VALUE : OBJECT_KEY;
        continue;
      }
      if (state == OBJECT_FIRST || state == OBJECT_KEY) {
        if (!scan_string(s, len, &p)) break;
        count++;
        stack[depth - 1] = OBJECT_COLON;
        continue;
      }
      if (state == OBJECT_COLON) {
        if (s[p++] != ':') break;
        stack[depth - 1] = OBJECT_VALUE;
        continue;
      }
      stack[depth - 1] = state == OBJECT_VALUE ? OBJECT_AFTER : ARRAY_AFTER;
    } else
      root = true;
    count++;
    if (s[p] == '{' || s[p] == '[') {
      if (depth == capacity) {
        size_t next = capacity ? capacity * 2 : 32;
        if (next > len) next = len;
        unsigned char* grown = realloc(stack, next);
        if (!grown) break;
        stack = grown;
        capacity = next;
      }
      stack[depth++] = s[p++] == '{' ? OBJECT_FIRST : ARRAY_FIRST;
    } else if (s[p] == '"') {
      if (!scan_string(s, len, &p)) break;
    } else if (s[p] == 't' && len - p >= 4 && memcmp(s + p, "true", 4) == 0)
      p += 4;
    else if (s[p] == 'f' && len - p >= 5 && memcmp(s + p, "false", 5) == 0)
      p += 5;
    else if (s[p] == 'n' && len - p >= 4 && memcmp(s + p, "null", 4) == 0)
      p += 4;
    else if (!scan_number(s, len, &p))
      break;
  }
  free(stack);
  return 0;
}

bool mj_json_parse(mj_json* doc, const char* text) {
  if (!doc) return false;
  doc->text = NULL;
  doc->tokens = NULL;
  doc->count = 0;
  if (!text) return false;
  size_t len = 0;
  while (len <= MJ_JSON_MAX_BYTES && text[len]) len++;
  if (!len || len > MJ_JSON_MAX_BYTES) return false;
  int count = validate(text, len);
  if (count <= 0 || (size_t)count > SIZE_MAX / sizeof(jsmntok_t)) return false;
  jsmntok_t* tokens = malloc((size_t)count * sizeof(*tokens));
  if (!tokens) return false;
  jsmn_parser parser;
  jsmn_init(&parser);
  if (jsmn_parse(&parser, text, len, tokens, (unsigned)count) != count) {
    free(tokens);
    return false;
  }
  doc->text = text;
  doc->tokens = tokens;
  doc->count = count;
  return true;
}

void mj_json_free(mj_json* doc) {
  if (!doc) return;
  free(doc->tokens);
  doc->text = NULL;
  doc->tokens = NULL;
  doc->count = 0;
}

/* Accessors accept only docs produced by mj_json_parse, not caller-forged token
 * tables. Index checks include negative/missing tokens. Text/tokens stay const. */
static const jsmntok_t* token_at(const mj_json* doc, int i) {
  if (!doc || !doc->text || !doc->tokens || i < 0 || i >= doc->count) return NULL;
  const jsmntok_t* t = &doc->tokens[i];
  if (t->start < 0 || t->end < t->start || t->end > doc->tokens[0].end || t->end > (int)MJ_JSON_MAX_BYTES) return NULL;
  return t;
}

int mj_json_skip(const mj_json* doc, int token) {
  if (!token_at(doc, token)) return -1;
  /* jsmn object.size counts keys; a key has one child (its value). */
  int pending = 1, i = token;
  while (pending && i < doc->count) {
    int children = doc->tokens[i].size;
    if (children < 0 || children > doc->count - i - pending) return -1;
    pending = pending - 1 + children;
    i++;
  }
  return pending ? -1 : i;
}

bool mj_json_equal(const mj_json* doc, int token, const char* text) {
  const jsmntok_t* t = token_at(doc, token);
  if (!t || !text) return false;
  if (t->type != JSMN_STRING) {
    size_t len = (size_t)(t->end - t->start);
    return strlen(text) == len && memcmp(doc->text + t->start, text, len) == 0;
  }
  size_t p = (size_t)t->start, at = 0;
  while (p < (size_t)t->end) {
    uint32_t cp;
    char bytes[4];
    if (!string_char(doc->text, (size_t)t->end, &p, &cp) || cp == 0) return false;
    size_t n = to_utf8(cp, bytes);
    for (size_t i = 0; i < n; i++) {
      if (!text[at] || text[at] != bytes[i]) return false;
      at++;
    }
  }
  return text[at] == 0;
}

int mj_json_key(const mj_json* doc, int object, const char* key) {
  const jsmntok_t* t = token_at(doc, object);
  if (!t || t->type != JSMN_OBJECT || !key) return -1;
  int end = mj_json_skip(doc, object);
  for (int i = object + 1; i >= 0 && i + 1 < end;) {
    const jsmntok_t* k = token_at(doc, i);
    if (!k || k->type != JSMN_STRING || k->size != 1) return -1;
    if (mj_json_equal(doc, i, key)) return i + 1;
    int next = mj_json_skip(doc, i);
    if (next <= i) return -1;
    i = next;
  }
  return -1;
}

int mj_json_at(const mj_json* doc, int array, int index) {
  const jsmntok_t* t = token_at(doc, array);
  if (!t || t->type != JSMN_ARRAY || index < 0 || index >= t->size) return -1;
  int i = array + 1;
  for (int n = 0; n < index; n++) {
    int next = mj_json_skip(doc, i);
    if (next <= i) return -1;
    i = next;
  }
  return token_at(doc, i) ? i : -1;
}

bool mj_json_string(const mj_json* doc, int token, char* out, size_t cap) {
  if (!out || !cap) return false;
  out[0] = 0;
  const jsmntok_t* t = token_at(doc, token);
  if (!t || t->type != JSMN_STRING) return false;
  size_t p = (size_t)t->start, used = 0;
  while (p < (size_t)t->end) {
    uint32_t cp;
    char bytes[4];
    /* Escaped NUL is valid JSON, but this C-string API cannot represent it.
     * Reject rather than silently aliasing a prefix; raw() still preserves it. */
    if (!string_char(doc->text, (size_t)t->end, &p, &cp) || cp == 0) goto fail;
    size_t n = to_utf8(cp, bytes);
    if (n > cap - 1 - used) goto fail;
    memcpy(out + used, bytes, n);
    used += n;
  }
  out[used] = 0;
  return true;
fail:
  out[0] = 0;
  return false;
}

bool mj_json_raw(const mj_json* doc, int token, char* out, size_t cap) {
  if (!out || !cap) return false;
  out[0] = 0;
  const jsmntok_t* t = token_at(doc, token);
  if (!t) return false;
  int start = t->start, end = t->end;
  if (t->type == JSMN_STRING) {
    if (!start) return false;
    start--;
    end++;
  }
  size_t len = (size_t)(end - start);
  if (len >= cap) return false;
  memcpy(out, doc->text + start, len);
  out[len] = 0;
  return true;
}

int mj_json_int(const mj_json* doc, int token, int fallback) {
  const jsmntok_t* t = token_at(doc, token);
  if (!t || t->type != JSMN_PRIMITIVE || t->start == t->end) return fallback;
  int p = t->start;
  bool negative = doc->text[p] == '-';
  if (negative) p++;
  if (p == t->end) return fallback;
  unsigned limit = negative ? (unsigned)INT_MAX + 1u : (unsigned)INT_MAX;
  unsigned value = 0;
  for (; p < t->end; p++) {
    char c = doc->text[p];
    if (!digit(c)) return fallback;
    unsigned v = (unsigned)(c - '0');
    if (value > (limit - v) / 10u) return fallback;
    value = value * 10u + v;
  }
  if (negative && value == (unsigned)INT_MAX + 1u) return INT_MIN;
  return negative ? -(int)value : (int)value;
}

double mj_json_number(const mj_json* doc, int token, double fallback) {
  const jsmntok_t* t = token_at(doc, token);
  if (!t || t->type != JSMN_PRIMITIVE || t->start == t->end) return fallback;
  char first = doc->text[t->start];
  if (!digit(first) && first != '-') return fallback;
  char* end;
  double n = strtod(doc->text + t->start, &end);
  if (end != doc->text + t->end || n != n || n > DBL_MAX || n < -DBL_MAX) return fallback;
  return n;
}

bool mj_json_bool(const mj_json* doc, int token, bool fallback) {
  const jsmntok_t* t = token_at(doc, token);
  if (!t || t->type != JSMN_PRIMITIVE) return fallback;
  if (mj_json_equal(doc, token, "true")) return true;
  if (mj_json_equal(doc, token, "false")) return false;
  return fallback;
}
