#include <string.h>

#include "mijia.h"

/* Return a complete, canonical UTF-8 sequence's size, or zero on malformed
 * input. Stop at each NUL before looking at any subsequent continuation byte. */
static size_t utf8_width(const unsigned char* s) {
  unsigned char c = s[0];
  size_t n;
  if (c < 0x80) return c ? 1 : 0;
  if (c >= 0xC2 && c <= 0xDF)
    n = 2;
  else if (c >= 0xE0 && c <= 0xEF)
    n = 3;
  else if (c >= 0xF0 && c <= 0xF4)
    n = 4;
  else
    return 0;
  for (size_t i = 1; i < n; i++)
    if (s[i] < 0x80 || s[i] > 0xBF) return 0;
  if ((c == 0xE0 && s[1] < 0xA0) || (c == 0xED && s[1] >= 0xA0) || (c == 0xF0 && s[1] < 0x90) ||
      (c == 0xF4 && s[1] >= 0x90))
    return 0;
  return n;
}

/* Truncate only at a Unicode scalar boundary. Malformed input ends the copy.
 * memmove also permits in-place truncation and overlapping input/output. */
void mj_copy(char* out, size_t cap, const char* text) {
  if (!out || !cap) return;
  if (!text) {
    out[0] = 0;
    return;
  }
  size_t n = 0;
  while (n < cap - 1 && text[n]) {
    size_t w = utf8_width((const unsigned char*)text + n);
    if (!w || w > cap - 1 - n) break;
    n += w;
  }
  memmove(out, text, n);
  out[n] = 0;
}

/* FNV-1a, 32 bit. This is a cache identifier, not a cryptographic hash. */
uint32_t mj_hash(const void* data, size_t len) {
  const unsigned char* p = data;
  uint32_t hash = UINT32_C(2166136261);
  for (size_t i = 0; i < len; i++) {
    hash ^= p[i];
    hash *= UINT32_C(16777619);
  }
  return hash;
}

static uint32_t rol32(uint32_t n, unsigned bits) { return (n << bits) | (n >> (32 - bits)); }

/* FIPS 180-4 SHA-1 compression with a 16-word circular schedule. No alignment
 * assumptions, native-endian casts, heap allocation, or crypto host symbols. */
static void sha1_block(uint32_t state[5], const unsigned char block[64]) {
  uint32_t w[16];
  for (unsigned i = 0; i < 16; i++) {
    const unsigned char* p = block + i * 4;
    w[i] = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
  }
  uint32_t a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
  for (unsigned i = 0; i < 80; i++) {
    if (i >= 16) w[i & 15] = rol32(w[(i - 3) & 15] ^ w[(i - 8) & 15] ^ w[(i - 14) & 15] ^ w[i & 15], 1);
    uint32_t f, k;
    if (i < 20) {
      f = (b & c) | (~b & d);
      k = UINT32_C(0x5A827999);
    } else if (i < 40) {
      f = b ^ c ^ d;
      k = UINT32_C(0x6ED9EBA1);
    } else if (i < 60) {
      f = (b & c) | (b & d) | (c & d);
      k = UINT32_C(0x8F1BBCDC);
    } else {
      f = b ^ c ^ d;
      k = UINT32_C(0xCA62C1D6);
    }
    uint32_t t = rol32(a, 5) + f + e + k + w[i & 15];
    e = d;
    d = c;
    c = rol32(b, 30);
    b = a;
    a = t;
  }
  state[0] += a;
  state[1] += b;
  state[2] += c;
  state[3] += d;
  state[4] += e;
}

/* SHA-1 is required by Xiaomi's OAuth state protocol, not used for passwords. */
void mj_sha1(const void* data, size_t len, char hex[41]) {
  static const char digits[] = "0123456789abcdef";
  uint32_t state[5] = {UINT32_C(0x67452301), UINT32_C(0xEFCDAB89), UINT32_C(0x98BADCFE), UINT32_C(0x10325476),
                       UINT32_C(0xC3D2E1F0)};
  const unsigned char* p = data;
  uint64_t bits = (uint64_t)len * 8;
  while (len >= 64) {
    sha1_block(state, p);
    p += 64;
    len -= 64;
  }
  unsigned char tail[64] = {0};
  if (len) memcpy(tail, p, len);
  tail[len] = 0x80;
  if (len >= 56) {
    sha1_block(state, tail);
    memset(tail, 0, sizeof(tail));
  }
  for (unsigned i = 0; i < 8; i++) tail[63 - i] = (unsigned char)(bits >> (i * 8));
  sha1_block(state, tail);
  for (unsigned i = 0; i < 40; i++) hex[i] = digits[(state[i / 8] >> (28 - (i % 8) * 4)) & 15];
  hex[40] = 0;
}

/* RFC 3986: encode bytes, keep only unreserved ASCII, never '+' for space.
 * Input and output must not overlap. Empty input succeeds with length zero,
 * indistinguishable from failure in this length-only API. Failure clears out. */
size_t mj_url_encode(const char* text, char* out, size_t cap) {
  static const char digits[] = "0123456789ABCDEF";
  if (!out || !cap) return 0;
  out[0] = 0;
  if (!text) return 0;
  size_t n = 0;
  for (const unsigned char* p = (const unsigned char*)text; *p; p++) {
    unsigned char c = *p;
    bool plain = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                 c == '.' || c == '~';
    size_t need = plain ? 1 : 3;
    if (need > cap - 1 - n) {
      out[0] = 0;
      return 0;
    }
    if (plain)
      out[n++] = (char)c;
    else {
      out[n++] = '%';
      out[n++] = digits[c >> 4];
      out[n++] = digits[c & 15];
    }
  }
  out[n] = 0;
  return n;
}

/* Escaped contents only, without surrounding quotes. Reject malformed UTF-8
 * rather than emitting invalid JSON. No partial result on insufficient capacity.
 * Input/output must not overlap; cap includes the terminating NUL. */
size_t mj_json_escape(const char* text, char* out, size_t cap) {
  static const char digits[] = "0123456789abcdef";
  if (!out || !cap) return 0;
  out[0] = 0;
  if (!text) return 0;
  size_t n = 0;
  const unsigned char* p = (const unsigned char*)text;
  while (*p) {
    unsigned char c = *p;
    char escape = 0;
    switch (c) {
      case '"':
        escape = '"';
        break;
      case '\\':
        escape = '\\';
        break;
      case '\b':
        escape = 'b';
        break;
      case '\f':
        escape = 'f';
        break;
      case '\n':
        escape = 'n';
        break;
      case '\r':
        escape = 'r';
        break;
      case '\t':
        escape = 't';
        break;
      default:
        break;
    }
    size_t w = utf8_width(p);
    if (!w) {
      out[0] = 0;
      return 0;
    }
    size_t need = escape ? 2 : c < 0x20 ? 6 : w;
    if (need > cap - 1 - n) {
      out[0] = 0;
      return 0;
    }
    if (escape) {
      out[n++] = '\\';
      out[n++] = escape;
    } else if (c < 0x20) {
      out[n++] = '\\';
      out[n++] = 'u';
      out[n++] = '0';
      out[n++] = '0';
      out[n++] = digits[c >> 4];
      out[n++] = digits[c & 15];
    } else {
      memcpy(out + n, p, w);
      n += w;
    }
    p += w;
  }
  out[n] = 0;
  return n;
}
