/* Generated covers for albums without art (the design
 * mockup's JavaScript was the spec). The album key "album|artist" (or
 * "title|artist") gives a seed: FNV-1a 32 over its UTF-8 bytes, then the
 * same xorshift32 stream as the JS. seed & 1 picks the style:
 *   0 「声波」 white square, 1 px frame, a mirrored bar waveform;
 *   1 「唱纹」 black square, white grooves round a bottom corner, a label disc.
 * Covers of 150 px and up carry the title and artist; thumbnails none.
 * The grooves run past the cover's edges, so they are rasterised into a 1-bit
 * bitmap (cached per album and size) instead of drawn with circle primitives. */
#include <stdlib.h>
#include <string.h>

#include "ui.h"

static const char kUnknownArtist[] = "未知歌手";

static uint32_t fnv_key(const char* a, const char* b) {
  uint32_t h = 0x811c9dc5u;
  for (const unsigned char* p = (const unsigned char*)a; *p; ++p) h = (h ^ *p) * 0x01000193u;
  h = (h ^ (unsigned char)'|') * 0x01000193u;
  for (const unsigned char* p = (const unsigned char*)b; *p; ++p) h = (h ^ *p) * 0x01000193u;
  return h;
}

/* The JS rng(): xorshift32 step, then x / 2^32. */
static float rnd(uint32_t* x) {
  *x ^= *x << 13;
  *x ^= *x >> 17;
  *x ^= *x << 5;
  return (float)(*x >> 8) * (1.0f / 16777216.0f);
}

/* sin without libm: fold to [-pi/2, pi/2], then a 9th-order Taylor series. */
static float fsin(float x) {
  const float pi = 3.14159265f, twoPi = 6.28318531f;
  while (x > pi) x -= twoPi;
  while (x < -pi) x += twoPi;
  if (x > pi / 2) x = pi - x;
  if (x < -pi / 2) x = -pi - x;
  const float x2 = x * x;
  return x * (1 - x2 / 6 * (1 - x2 / 20 * (1 - x2 / 42 * (1 - x2 / 72))));
}

static int iround(float v) { return v >= 0 ? (int)(v + 0.5f) : -(int)(-v + 0.5f); }

/* ---- the groove bitmaps, cached ------------------------------------------------- */

#define GCACHE 24
typedef struct {
  int album, size;
  uint32_t seed, used;
  uint8_t* bits;
} gcache_t;
static gcache_t cache[GCACHE];
static uint32_t tick;

void gen_cover_reset(void) {
  for (int i = 0; i < GCACHE; ++i) {
    free(cache[i].bits);
    cache[i].bits = NULL;
  }
}

/* White grooves and label disc as ink bits (bobo_draw_bitmap: bit 0 = ink). */
static uint8_t* groove_bits(int S, uint32_t seed, bool thumb) {
  uint32_t rs = seed ? seed : 1;
  const int corner = (int)(rnd(&rs) * 2);
  const float cx = corner ? S * 0.80f : S * 0.20f, cy = S * 0.80f;
  const float step = S * (thumb ? 0.11f : 0.055f + rnd(&rs) * 0.02f);
  float lo2[48], hi2[48];
  int rings = 0;
  for (float rad = S * 0.2f; rad < S * 1.25f && rings < 48; rad += step, ++rings) {
    const float half = rings % 4 == 3 ? 1.25f : 0.55f; /* every 4th groove ~2.5 px, the rest 1 px */
    lo2[rings] = (rad - half) * (rad - half);
    hi2[rings] = (rad + half) * (rad + half);
  }
  const float label2 = (S * 0.14f) * (S * 0.14f);
  const float dot = S * 0.02f > 2 ? S * 0.02f : 2;
  const float dot2 = dot * dot;
  const int rowBytes = (S + 7) / 8;
  uint8_t* bits = (uint8_t*)malloc((size_t)rowBytes * S);
  if (!bits) return NULL;
  memset(bits, 0xFF, (size_t)rowBytes * S);
  for (int y = 0; y < S; ++y) {
    const float dy = y + 0.5f - cy;
    for (int x = 0; x < S; ++x) {
      const float dx = x + 0.5f - cx;
      const float d2 = dx * dx + dy * dy;
      bool white = false;
      if (d2 <= label2) {
        white = d2 > dot2;
      } else {
        for (int k = 0; k < rings; ++k) {
          if (d2 < lo2[k]) break;
          if (d2 <= hi2[k]) {
            white = true;
            break;
          }
        }
      }
      if (white) bits[y * rowBytes + (x >> 3)] &= (uint8_t) ~(0x80u >> (x & 7));
    }
  }
  return bits;
}

static const uint8_t* cached_grooves(int album, int S, uint32_t seed, bool thumb) {
  for (int i = 0; i < GCACHE; ++i)
    if (cache[i].bits && cache[i].album == album && cache[i].size == S && cache[i].seed == seed) {
      cache[i].used = ++tick;
      return cache[i].bits;
    }
  int slot = -1;
  for (int i = 0; i < GCACHE && slot < 0; ++i)
    if (!cache[i].bits) slot = i;
  if (slot < 0) {
    slot = 0; /* the least recently used */
    for (int i = 1; i < GCACHE; ++i)
      if (cache[i].used < cache[slot].used) slot = i;
  }
  free(cache[slot].bits);
  cache[slot].bits = groove_bits(S, seed, thumb);
  cache[slot].album = album;
  cache[slot].size = S;
  cache[slot].seed = seed;
  cache[slot].used = ++tick;
  return cache[slot].bits;
}

/* ---- the two styles ------------------------------------------------------------------ */

/* Title (bold) and artist top-left; canvas baselines pad + 0.1 S and pad + 0.19 S. */
static void cover_text(int x, int y, int S, int pad, const char* title, const char* sub, bool black) {
  char buf[200];
  const int w = S - 2 * pad;
  const int titleTop = y + pad + iround(S * 0.10f) - bobo_line_height(BOBO_FONT_TITLE) * 79 / 100;
  const int subTop = y + pad + iround(S * 0.19f) - bobo_line_height(BOBO_FONT_SMALL) * 79 / 100;
  text_fit(BOBO_FONT_TITLE, title, w - 1, buf, sizeof(buf));
  text_bold(BOBO_FONT_TITLE, x + pad, titleTop, buf, black);
  text_fit(BOBO_FONT_SMALL, sub, w, buf, sizeof(buf));
  text(BOBO_FONT_SMALL, x + pad, subTop, buf, black);
}

static void style_wave(int x, int y, int S, uint32_t seed, bool thumb, bool words, const char* title,
                       const char* sub) {
  uint32_t rs = seed ? seed : 1;
  bobo_fill_rect(x, y, S, S, false);
  bobo_draw_rect(x, y, S, S, 1, true);
  const int n = thumb ? 7 : 21;
  const int pad = iround(S * (thumb ? 0.14f : 0.09f));
  const float span = (float)(S - 2 * pad), pitch = span / n;
  int bw = iround(pitch * 0.55f);
  if (bw < 2) bw = 2;
  const int base = iround(S * (thumb ? 0.5f : 0.67f));
  const float amp = S * (thumb ? 0.30f : 0.19f);
  const float p1 = rnd(&rs) * 6.28f, p2 = rnd(&rs) * 6.28f;
  const float f1 = 1 + rnd(&rs) * 1.5f, f2 = 2.5f + rnd(&rs) * 2;
  for (int i = 0; i < n; ++i) {
    const float t = (float)i / (n - 1);
    float a = 0.55f + 0.25f * fsin(t * f1 * 3.14f + p1) + 0.15f * fsin(t * f2 * 3.14f + p2) + 0.25f * (rnd(&rs) - 0.5f);
    a = a < 0.08f ? 0.08f : a > 1 ? 1 : a;
    int h = iround(a * amp);
    if (h < 2) h = 2;
    const int bx = iround(pad + i * pitch + (pitch - bw) / 2);
    bobo_fill_rect(x + bx, y + base - h, bw, 2 * h, true);
  }
  if (words) cover_text(x, y, S, pad, title, sub, true);
}

static void style_groove(int album, int x, int y, int S, uint32_t seed, bool thumb, bool words, const char* title,
                         const char* sub) {
  bobo_fill_rect(x, y, S, S, true);
  const uint8_t* bits = cached_grooves(album, S, seed, thumb);
  if (bits) bobo_draw_bitmap(bits, S, S, x, y, false);
  if (words) {
    const int pad = iround(S * 0.09f);
    bobo_fill_rect(x, y, S, pad + iround(S * 0.2f), true); /* a calm band behind the text */
    cover_text(x, y, S, pad, title, sub, false);
  }
}

void gen_cover(int album, int x, int y, int size, const char* fallback_title) {
  const char* title = fallback_title ? fallback_title : "";
  const char* artist = "";
  const char* keyName = title;
  if (album >= 0 && album < lib.nalbums) {
    const album_t* al = &lib.albums[album];
    artist = S(al->artist);
    keyName = S(al->name);
    if (!keyName[0]) keyName = song_title(lib.album_songs[al->first]); /* no album: "title|artist" */
    title = keyName;
  }
  if (!artist[0]) artist = kUnknownArtist;
  const uint32_t seed = fnv_key(keyName, artist);
  const bool thumb = size <= px(64);
  const bool words = size >= px(150);
  if (seed & 1)
    style_groove(album, x, y, size, seed, thumb, words, title, artist);
  else
    style_wave(x, y, size, seed, thumb, words, title, artist);
}
