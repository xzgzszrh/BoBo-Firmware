/* Small helpers: UTF-8, text fitting, hashing, the string pool. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "music.h"

int px(int n) { return bobo_screen_width() > 600 ? n * 5 / 4 : n; }

size_t utf8_len(unsigned char c) {
  if (c < 0x80) return 1;
  if ((c >> 5) == 0x6) return 2;
  if ((c >> 4) == 0xE) return 3;
  if ((c >> 3) == 0x1E) return 4;
  return 1; /* stray continuation byte */
}

void utf8_copy(char* dst, size_t size, const char* src, size_t src_len) {
  if (!size) return;
  size_t n = 0;
  while (n < src_len && src[n]) {
    const size_t k = utf8_len((unsigned char)src[n]);
    if (n + k > src_len || n + k >= size) break;
    n += k;
  }
  memcpy(dst, src, n);
  dst[n] = '\0';
}

void text_fit(int font, const char* text, int max_w, char* out, size_t size) {
  utf8_copy(out, size, text, strlen(text));
  if (bobo_text_width(font, out, false) <= max_w) return;
  static const char kEllipsis[] = "\xE2\x80\xA6"; /* … */
  const int ell = bobo_text_width(font, kEllipsis, false);
  /* Character starts, then the longest prefix that fits with the ellipsis. */
  size_t len = strlen(out);
  while (len > 0) {
    size_t cut = len - 1;
    while (cut > 0 && ((unsigned char)out[cut] & 0xC0) == 0x80) --cut;
    len = cut;
    const char saved = out[len];
    out[len] = '\0';
    const int w = bobo_text_width(font, out, false);
    out[len] = saved;
    if (w + ell <= max_w) break;
  }
  while (len > 0 && out[len - 1] == ' ') --len;
  if (len + sizeof(kEllipsis) > size) len = size - sizeof(kEllipsis);
  memcpy(out + len, kEllipsis, sizeof(kEllipsis));
}

void first_char(const char* s, char* out, size_t size) {
  while (*s == ' ' || *s == '"' || *s == '\'' || *s == '(' || *s == '[' || *s == '.' || *s == '-' || *s == '_') ++s;
  /* Skip 《 and curly quotes. */
  while ((unsigned char)s[0] == 0xE3 && (unsigned char)s[1] == 0x80 &&
         ((unsigned char)s[2] == 0x8A || (unsigned char)s[2] == 0x8C))
    s += 3;
  if (!*s) {
    snprintf(out, size, "?");
    return;
  }
  const size_t n = utf8_len((unsigned char)*s);
  utf8_copy(out, size, s, n);
  if (n == 1 && out[0] >= 'a' && out[0] <= 'z') out[0] = (char)(out[0] - 'a' + 'A');
}

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c; }

int text_compare(const char* a, const char* b) {
  /* Latin before CJK falls out of byte order; ASCII ignores case. */
  for (;; ++a, ++b) {
    const int ca = lower((unsigned char)*a), cb = lower((unsigned char)*b);
    if (ca != cb || !ca) return ca - cb;
  }
}

uint32_t hash32(const char* s, uint32_t h) {
  if (!h) h = 2166136261u;
  for (; *s; ++s) h = (h ^ (unsigned char)lower((unsigned char)*s)) * 16777619u;
  return h;
}

void format_time(uint32_t ms, char* out, size_t size) {
  const uint32_t s = ms / 1000;
  if (s >= 3600)
    snprintf(out, size, "%u:%02u:%02u", (unsigned)(s / 3600), (unsigned)(s / 60 % 60), (unsigned)(s % 60));
  else
    snprintf(out, size, "%u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
}

bool ends_with_ci(const char* s, const char* suffix) {
  const size_t a = strlen(s), b = strlen(suffix);
  if (b > a) return false;
  for (size_t i = 0; i < b; ++i)
    if (lower((unsigned char)s[a - b + i]) != lower((unsigned char)suffix[i])) return false;
  return true;
}

const void* mem_find(const void* p, int c, size_t n) {
  const unsigned char* s = (const unsigned char*)p;
  for (size_t i = 0; i < n; ++i)
    if (s[i] == (unsigned char)c) return s + i;
  return NULL;
}

/* 64-by-32 division without libgcc's __udivdi3: with it, the Xtensa linker
 * of this toolchain asserts (elf32-xtensa.c:3301) while making app.elf. */
uint64_t udiv64(uint64_t n, uint32_t d) {
  if (!d) return 0;
  if (!(n >> 32)) return (uint32_t)n / d;
  uint32_t hi = (uint32_t)(n >> 32), lo = (uint32_t)n;
  const uint32_t qhi = hi / d;
  uint32_t r = hi % d;
  uint32_t qlo = 0;
  for (int i = 31; i >= 0; --i) {
    const bool carry = r & 0x80000000u;
    r = (r << 1) | ((lo >> i) & 1);
    if (carry || r >= d) {
      r -= d;
      qlo |= 1u << i;
    }
  }
  return (uint64_t)qhi << 32 | qlo;
}

uint32_t muldiv(uint32_t a, uint32_t b, uint32_t c) { return (uint32_t)udiv64((uint64_t)a * b, c); }

char* str_dup(const char* s) {
  const size_t n = strlen(s) + 1;
  char* d = (char*)malloc(n);
  if (d) memcpy(d, s, n);
  return d;
}

uint32_t rand32(void) {
  static uint32_t state;
  if (!state) state = bobo_millis() * 2654435761u + 0x9E3779B9u;
  state ^= state << 13;
  state ^= state >> 17;
  state ^= state << 5;
  return state;
}

uint32_t pool_add(pool_t* p, const char* s, size_t n) {
  if (!p->buf) {
    p->cap = 16 * 1024;
    p->buf = (char*)malloc(p->cap);
    if (!p->buf) return UINT32_MAX;
    p->buf[0] = '\0';
    p->len = 1;
  }
  if (!s || !n || !s[0]) return 0;
  if (p->len + n + 1 > p->cap) {
    uint32_t cap = p->cap;
    while (p->len + n + 1 > cap) cap *= 2;
    char* grown = (char*)realloc(p->buf, cap);
    if (!grown) return UINT32_MAX;
    p->buf = grown;
    p->cap = cap;
  }
  const uint32_t off = p->len;
  memcpy(p->buf + off, s, n);
  p->buf[off + n] = '\0';
  p->len += (uint32_t)n + 1;
  return off;
}
