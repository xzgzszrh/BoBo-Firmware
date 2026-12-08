/* Metadata: ID3v2.2/2.3/2.4 and ID3v1 (MP3, also inside WAV), FLAC
 * STREAMINFO / VORBIS_COMMENT / PICTURE, RIFF INFO; durations from the
 * Xing/VBRI header, the bit rate, STREAMINFO or the WAV data size. */
#include <stdlib.h>
#include <string.h>

#include "music.h"

static uint8_t buf[4096];

static uint32_t be16(const uint8_t* p) { return (uint32_t)p[0] << 8 | p[1]; }
static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint32_t le16(const uint8_t* p) { return (uint32_t)p[1] << 8 | p[0]; }
static uint32_t le32(const uint8_t* p) { return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0]; }
static uint32_t syncsafe(const uint8_t* p) {
  return (uint32_t)(p[0] & 0x7F) << 21 | (uint32_t)(p[1] & 0x7F) << 14 | (uint32_t)(p[2] & 0x7F) << 7 | (p[3] & 0x7F);
}

static int read_at(int fh, uint32_t off, void* dst, size_t n) {
  if (!bobo_sd_seek(fh, off)) return -1;
  return bobo_sd_read(fh, dst, n);
}

int format_of(const char* name) {
  if (ends_with_ci(name, ".mp3")) return FMT_MP3;
  if (ends_with_ci(name, ".flac")) return FMT_FLAC;
  if (ends_with_ci(name, ".wav")) return FMT_WAV;
  return FMT_NONE;
}

/* ---- text ------------------------------------------------------------------ */

typedef struct {
  char* out;
  size_t size, len;
} sbuf_t;

static void put_cp(sbuf_t* b, uint32_t cp) {
  char tmp[4];
  size_t n;
  if (cp < 0x80) {
    tmp[0] = (char)cp;
    n = 1;
  } else if (cp < 0x800) {
    tmp[0] = (char)(0xC0 | cp >> 6);
    tmp[1] = (char)(0x80 | (cp & 0x3F));
    n = 2;
  } else if (cp < 0x10000) {
    tmp[0] = (char)(0xE0 | cp >> 12);
    tmp[1] = (char)(0x80 | (cp >> 6 & 0x3F));
    tmp[2] = (char)(0x80 | (cp & 0x3F));
    n = 3;
  } else {
    tmp[0] = (char)(0xF0 | cp >> 18);
    tmp[1] = (char)(0x80 | (cp >> 12 & 0x3F));
    tmp[2] = (char)(0x80 | (cp >> 6 & 0x3F));
    tmp[3] = (char)(0x80 | (cp & 0x3F));
    n = 4;
  }
  if (b->len + n >= b->size) return;
  memcpy(b->out + b->len, tmp, n);
  b->len += n;
  b->out[b->len] = '\0';
}

/* Chinese tags in "ISO-8859-1" frames are usually GBK, which has no table
 * here: such text is dropped (the file name stands in). Common GB2312
 * characters have both bytes in A1..FE. */
static bool looks_gbk(const uint8_t* s, size_t n) {
  int pairs = 0;
  for (size_t i = 0; i < n && s[i]; ++i) {
    if (s[i] < 0x80) continue;
    if (s[i] >= 0xA1 && s[i] <= 0xF7 && i + 1 < n && s[i + 1] >= 0xA1 && s[i + 1] <= 0xFE) {
      ++pairs;
      ++i;
      continue;
    }
    return false;
  }
  return pairs > 0;
}

static bool valid_utf8(const uint8_t* s, size_t n) {
  for (size_t i = 0; i < n && s[i];) {
    const size_t k = utf8_len(s[i]);
    if (k == 1 && s[i] >= 0x80) return false;
    for (size_t j = 1; j < k; ++j)
      if (i + j >= n || (s[i + j] & 0xC0) != 0x80) return false;
    i += k;
  }
  return true;
}

static void trim(char* s) {
  size_t n = strlen(s);
  while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = '\0';
  size_t lead = 0;
  while (s[lead] == ' ') ++lead;
  if (lead) memmove(s, s + lead, n - lead + 1);
}

/* ID3 text encodings: 0 Latin-1, 1 UTF-16 with BOM, 2 UTF-16BE, 3 UTF-8. */
static void decode_text(uint8_t enc, const uint8_t* p, size_t n, char* out, size_t size) {
  sbuf_t b = {out, size, 0};
  out[0] = '\0';
  if (enc == 3 || (enc == 0 && valid_utf8(p, n) && !looks_gbk(p, n))) {
    size_t len = 0;
    while (len < n && p[len]) ++len;
    utf8_copy(out, size, (const char*)p, len);
  } else if (enc == 0) {
    if (looks_gbk(p, n)) return;
    for (size_t i = 0; i < n && p[i]; ++i) put_cp(&b, p[i]);
  } else if (enc == 1 || enc == 2) {
    bool bigEndian = enc == 2;
    size_t i = 0;
    if (n >= 2 && p[0] == 0xFF && p[1] == 0xFE) {
      bigEndian = false;
      i = 2;
    } else if (n >= 2 && p[0] == 0xFE && p[1] == 0xFF) {
      bigEndian = true;
      i = 2;
    }
    for (; i + 1 < n; i += 2) {
      uint32_t u = bigEndian ? be16(p + i) : le16(p + i);
      if (!u) break;
      if (u >= 0xD800 && u < 0xDC00 && i + 3 < n) {
        const uint32_t lo = bigEndian ? be16(p + i + 2) : le16(p + i + 2);
        if (lo >= 0xDC00 && lo < 0xE000) {
          u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
          i += 2;
        }
      }
      put_cp(&b, u);
    }
  }
  trim(out);
}

static void set_if_empty(char* dst, size_t size, const char* src) {
  if (!dst[0] && src[0]) utf8_copy(dst, size, src, strlen(src));
}

static uint8_t art_kind(const char* mime, const uint8_t* data, size_t n) {
  if (n >= 2 && data[0] == 0xFF && data[1] == 0xD8) return ART_JPEG;
  if (n >= 4 && data[0] == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G') return ART_PNG;
  if (mime && (strstr(mime, "png") || strstr(mime, "PNG"))) return ART_PNG;
  if (mime && (strstr(mime, "jp") || strstr(mime, "JP"))) return ART_JPEG;
  return ART_NONE;
}

/* ---- ID3v2 ------------------------------------------------------------------- */

static uint32_t id3v2_size(int fh, uint32_t off) {
  uint8_t h[10];
  if (read_at(fh, off, h, 10) != 10 || memcmp(h, "ID3", 3) || h[3] < 2 || h[3] > 4 ||
      ((h[6] | h[7] | h[8] | h[9]) & 0x80))
    return 0;
  return 10 + syncsafe(h + 6) + ((h[5] & 0x10) ? 10 : 0);
}

static bool frame_is(const char* id, int ver, const char* v3, const char* v2) { return !strcmp(id, ver == 2 ? v2 : v3); }

/* The tag at `off` (0 or inside a WAV chunk); returns its size, 0 when none. */
static uint32_t id3v2_parse(int fh, uint32_t off, uint32_t file_size, tags_t* t, char* aartist, size_t aa_size) {
  uint8_t h[10];
  const uint32_t total = id3v2_size(fh, off);
  if (!total || read_at(fh, off, h, 10) != 10) return 0;
  const int ver = h[3];
  const uint8_t flags = h[5];
  const bool unsync = flags & 0x80;
  uint32_t pos = off + 10;
  uint32_t end = off + 10 + syncsafe(h + 6);
  if (end > file_size) end = file_size;
  if (flags & 0x40) { /* extended header */
    uint8_t e[4];
    if (read_at(fh, pos, e, 4) != 4) return total;
    pos += ver == 4 ? syncsafe(e) : be32(e) + 4;
  }
  const uint32_t hlen = ver == 2 ? 6 : 10;
  bool front = false;
  for (int guard = 0; guard < 512 && pos + hlen <= end; ++guard) {
    uint8_t fh10[10];
    if (read_at(fh, pos, fh10, hlen) != (int)hlen || fh10[0] == 0) break; /* padding */
    char id[5] = {0};
    uint32_t fsize;
    uint32_t fflags = 0;
    if (ver == 2) {
      memcpy(id, fh10, 3);
      fsize = (uint32_t)fh10[3] << 16 | (uint32_t)fh10[4] << 8 | fh10[5];
    } else {
      memcpy(id, fh10, 4);
      fsize = ver == 4 ? syncsafe(fh10 + 4) : be32(fh10 + 4);
      fflags = be16(fh10 + 8);
    }
    const uint32_t data = pos + hlen;
    if (!fsize || data + fsize > end) break;
    pos = data + fsize;
    uint32_t skip = 0;
    bool usable = true, frameUnsync = unsync;
    if (ver == 3) {
      if (fflags & 0x00C0) usable = false; /* compressed or encrypted */
      if (fflags & 0x0020) skip += 1;      /* group id */
    } else if (ver == 4) {
      if (fflags & 0x000C) usable = false;
      if (fflags & 0x0040) skip += 1;
      if (fflags & 0x0001) skip += 4; /* data length indicator */
      if (fflags & 0x0002) frameUnsync = true;
    }
    if (!usable || skip >= fsize) continue;
    const uint32_t fdata = data + skip, flen = fsize - skip;
    const bool isTitle = frame_is(id, ver, "TIT2", "TT2"), isArtist = frame_is(id, ver, "TPE1", "TP1"),
               isAlbum = frame_is(id, ver, "TALB", "TAL"), isAArtist = frame_is(id, ver, "TPE2", "TP2"),
               isTrack = frame_is(id, ver, "TRCK", "TRK"),
               isYear = frame_is(id, ver, "TYER", "TYE") || frame_is(id, ver, "TDRC", "TYE");
    if (isTitle || isArtist || isAlbum || isAArtist || isTrack || isYear) {
      const size_t n = flen < sizeof(buf) ? flen : sizeof(buf);
      if (n < 2 || read_at(fh, fdata, buf, n) != (int)n) continue;
      char text[160];
      decode_text(buf[0], buf + 1, n - 1, text, sizeof(text));
      if (isTitle) set_if_empty(t->title, sizeof(t->title), text);
      if (isArtist) set_if_empty(t->artist, sizeof(t->artist), text);
      if (isAlbum) set_if_empty(t->album, sizeof(t->album), text);
      if (isAArtist && aartist) set_if_empty(aartist, aa_size, text);
      if (isTrack && !t->track) t->track = (uint16_t)atoi(text);
      if (isYear && !t->year) t->year = (uint16_t)atoi(text);
    } else if (frame_is(id, ver, "APIC", "PIC") && !front && !frameUnsync) {
      const size_t n = flen < 600 ? flen : 600;
      if (n < 8 || read_at(fh, fdata, buf, n) != (int)n) continue;
      const uint8_t enc = buf[0];
      size_t i = 1;
      char mime[32] = {0};
      if (ver == 2) {
        memcpy(mime, buf + 1, 3);
        i = 4;
      } else {
        size_t m = 0;
        while (i < n && buf[i]) {
          if (m + 1 < sizeof(mime)) mime[m++] = (char)buf[i];
          ++i;
        }
        ++i;
      }
      if (i >= n) continue;
      const uint8_t type = buf[i++];
      if (enc == 1 || enc == 2) {
        while (i + 1 < n && (buf[i] || buf[i + 1])) i += 2;
        i += 2;
      } else {
        while (i < n && buf[i]) ++i;
        ++i;
      }
      if (i >= n) continue;
      const uint8_t kind = art_kind(mime, buf + i, n - i);
      if (kind == ART_NONE) continue;
      if (type == 3 || !t->art_len) {
        t->art_off = fdata + (uint32_t)i;
        t->art_len = flen - (uint32_t)i;
        t->art_type = kind;
        front = type == 3;
      }
    }
  }
  return total;
}

static void id3v1_parse(int fh, uint32_t size, tags_t* t) {
  if (size < 128 || read_at(fh, size - 128, buf, 128) != 128 || memcmp(buf, "TAG", 3)) return;
  char text[64];
  decode_text(0, buf + 3, 30, text, sizeof(text));
  set_if_empty(t->title, sizeof(t->title), text);
  decode_text(0, buf + 33, 30, text, sizeof(text));
  set_if_empty(t->artist, sizeof(t->artist), text);
  decode_text(0, buf + 63, 30, text, sizeof(text));
  set_if_empty(t->album, sizeof(t->album), text);
  if (!t->year) {
    char year[5];
    memcpy(year, buf + 93, 4);
    year[4] = '\0';
    t->year = (uint16_t)atoi(year);
  }
  if (!t->track && buf[125] == 0 && buf[126]) t->track = buf[126];
}

/* ---- MPEG ------------------------------------------------------------------------ */

static bool mp3_header(const uint8_t* h, uint32_t* rate, uint32_t* kbps, uint16_t* spf, uint8_t* ch, uint32_t* len) {
  if (h[0] != 0xFF || (h[1] & 0xE0) != 0xE0) return false;
  const int ver = (h[1] >> 3) & 3; /* 0: 2.5, 2: 2, 3: 1 */
  const int layer = (h[1] >> 1) & 3;
  const int bri = h[2] >> 4, sri = (h[2] >> 2) & 3, pad = (h[2] >> 1) & 1;
  if (ver == 1 || layer != 1 || bri == 0 || bri == 15 || sri == 3) return false; /* layer III only */
  static const uint16_t kBr1[16] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0};
  static const uint16_t kBr2[16] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0};
  static const uint32_t kRate[3] = {44100, 48000, 32000};
  const bool mpeg1 = ver == 3;
  *rate = kRate[sri] >> (mpeg1 ? 0 : ver == 2 ? 1 : 2);
  *kbps = (mpeg1 ? kBr1 : kBr2)[bri];
  *spf = mpeg1 ? 1152 : 576;
  *ch = (h[3] >> 6) == 3 ? 1 : 2;
  *len = (mpeg1 ? 144000u : 72000u) * *kbps / *rate + (uint32_t)pad;
  return *len > 4;
}

bool mp3_probe(int fh, uint32_t size, mp3_info_t* m) {
  memset(m, 0, sizeof(*m));
  uint32_t start = id3v2_size(fh, 0);
  m->audio_end = size;
  if (size >= 128 && read_at(fh, size - 128, buf, 3) == 3 && !memcmp(buf, "TAG", 3)) m->audio_end = size - 128;
  /* The first frame whose successor also parses (skips junk after the tag). */
  for (int attempt = 0; attempt < 16 && start < m->audio_end; ++attempt) {
    const int n = read_at(fh, start, buf, sizeof(buf));
    if (n < 8) return false;
    for (int i = 0; i + 4 <= n; ++i) {
      uint32_t rate, kbps, len, rate2, kbps2, len2;
      uint16_t spf, spf2;
      uint8_t ch, ch2;
      if (!mp3_header(buf + i, &rate, &kbps, &spf, &ch, &len)) continue;
      if (i + len + 4 <= (uint32_t)n && !mp3_header(buf + i + len, &rate2, &kbps2, &spf2, &ch2, &len2)) continue;
      m->audio_start = start + (uint32_t)i;
      m->rate = rate;
      m->bitrate = kbps;
      m->samples_per_frame = spf;
      m->channels = ch;
      /* Xing / Info after the side info, VBRI at a fixed offset. */
      const bool mpeg1 = spf == 1152;
      const int side = mpeg1 ? (ch == 1 ? 17 : 32) : (ch == 1 ? 9 : 17);
      const uint8_t* x = buf + i + 4 + side;
      if (i + 4 + side + 120 <= n && (!memcmp(x, "Xing", 4) || !memcmp(x, "Info", 4))) {
        const uint32_t flags = be32(x + 4);
        const uint8_t* p = x + 8;
        if (flags & 1) {
          m->frames = be32(p);
          p += 4;
        }
        if (flags & 2) p += 4;
        if (flags & 4) {
          memcpy(m->toc, p, 100);
          m->has_toc = true;
        }
        if (!memcmp(x, "Info", 4)) m->has_toc = false; /* CBR: linear seeking is exact */
      } else if (i + 36 + 18 <= n && !memcmp(buf + i + 36, "VBRI", 4)) {
        m->frames = be32(buf + i + 36 + 14);
      }
      return true;
    }
    start += (uint32_t)n - 4;
  }
  return false;
}

static uint32_t mp3_duration(const mp3_info_t* m) {
  if (m->frames && m->rate) return (uint32_t)udiv64((uint64_t)m->frames * m->samples_per_frame * 1000, m->rate);
  if (m->bitrate) return (uint32_t)udiv64((uint64_t)(m->audio_end - m->audio_start) * 8, m->bitrate);
  return 0;
}

/* ---- FLAC -------------------------------------------------------------------- */

static bool key_is(const char* kv, size_t n, const char* key) {
  const size_t k = strlen(key);
  if (n <= k || kv[k] != '=') return false;
  for (size_t i = 0; i < k; ++i) {
    char c = kv[i];
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    if (c != key[i]) return false;
  }
  return true;
}

static void vorbis_comments(const uint8_t* p, size_t n, tags_t* t, char* aartist, size_t aa_size) {
  if (n < 8) return;
  size_t i = 4 + le32(p);
  if (i + 4 > n) return;
  uint32_t count = le32(p + i);
  i += 4;
  for (; count && i + 4 <= n; --count) {
    const uint32_t len = le32(p + i);
    i += 4;
    if (len > n - i) break;
    const char* kv = (const char*)p + i;
    const char* eq = (const char*)mem_find(kv, '=', len);
    if (eq) {
      const size_t vlen = len - (size_t)(eq + 1 - kv);
      char value[160];
      utf8_copy(value, sizeof(value), eq + 1, vlen);
      trim(value);
      if (key_is(kv, len, "TITLE")) set_if_empty(t->title, sizeof(t->title), value);
      else if (key_is(kv, len, "ARTIST")) set_if_empty(t->artist, sizeof(t->artist), value);
      else if (key_is(kv, len, "ALBUM")) set_if_empty(t->album, sizeof(t->album), value);
      else if ((key_is(kv, len, "ALBUMARTIST") || key_is(kv, len, "ALBUM ARTIST")) && aartist)
        set_if_empty(aartist, aa_size, value);
      else if (key_is(kv, len, "TRACKNUMBER") && !t->track) t->track = (uint16_t)atoi(value);
      else if ((key_is(kv, len, "DATE") || key_is(kv, len, "YEAR")) && !t->year) t->year = (uint16_t)atoi(value);
    }
    i += len;
  }
}

static bool flac_parse(int fh, uint32_t size, tags_t* t, char* aartist, size_t aa_size) {
  uint32_t pos = id3v2_size(fh, 0);
  if (pos) id3v2_parse(fh, 0, size, t, aartist, aa_size);
  uint8_t h[4];
  if (read_at(fh, pos, h, 4) != 4 || memcmp(h, "fLaC", 4)) return false;
  pos += 4;
  bool info = false, front = false;
  for (int guard = 0; guard < 128 && pos + 4 <= size; ++guard) {
    uint8_t bh[4];
    if (read_at(fh, pos, bh, 4) != 4) break;
    const bool last = bh[0] & 0x80;
    const int type = bh[0] & 0x7F;
    const uint32_t len = (uint32_t)bh[1] << 16 | (uint32_t)bh[2] << 8 | bh[3];
    const uint32_t data = pos + 4;
    if (data + len > size) break;
    if (type == 0 && len >= 18) {
      uint8_t s[18];
      if (read_at(fh, data, s, 18) != 18) break;
      const uint32_t rate = (uint32_t)s[10] << 12 | (uint32_t)s[11] << 4 | s[12] >> 4;
      const uint64_t total = (uint64_t)(s[13] & 0x0F) << 32 | be32(s + 14);
      if (rate) t->dur_ms = (uint32_t)udiv64(total * 1000, rate);
      info = rate != 0;
    } else if (type == 4 && len >= 8) {
      const size_t n = len < 64 * 1024 ? len : 64 * 1024;
      uint8_t* block = (uint8_t*)malloc(n);
      if (block) {
        if (read_at(fh, data, block, n) == (int)n) vorbis_comments(block, n, t, aartist, aa_size);
        free(block);
      }
    } else if (type == 6 && len >= 32 && !front) {
      const size_t n = len < 600 ? len : 600;
      if (read_at(fh, data, buf, n) == (int)n) {
        const uint32_t ptype = be32(buf);
        const uint32_t mlen = be32(buf + 4);
        if (8 + mlen + 4 <= n) {
          char mime[32] = {0};
          utf8_copy(mime, sizeof(mime), (const char*)buf + 8, mlen);
          const uint32_t dlen = be32(buf + 8 + mlen);
          const uint32_t head = 8 + mlen + 4 + dlen + 16;
          if (head + 4 <= len) {
            uint8_t lenBytes[4];
            if (read_at(fh, data + head, lenBytes, 4) == 4) {
              const uint32_t plen = be32(lenBytes);
              const uint32_t off = data + head + 4;
              uint8_t magic[4] = {0};
              read_at(fh, off, magic, 4);
              const uint8_t kind = art_kind(mime, magic, 4);
              if (kind != ART_NONE && off + plen <= size && (ptype == 3 || !t->art_len)) {
                t->art_off = off;
                t->art_len = plen;
                t->art_type = kind;
                front = ptype == 3;
              }
            }
          }
        }
      }
    }
    pos = data + len;
    if (last) break;
  }
  return info;
}

/* ---- WAV --------------------------------------------------------------------------- */

static void info_text(const uint8_t* p, size_t n, char* out, size_t size) {
  decode_text(valid_utf8(p, n) ? 3 : 0, p, n, out, size);
}

bool wav_probe(int fh, uint32_t size, wav_info_t* w, tags_t* t) {
  memset(w, 0, sizeof(*w));
  uint8_t h[12];
  if (read_at(fh, 0, h, 12) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) return false;
  uint32_t pos = 12;
  bool fmt = false, data = false;
  uint16_t tag = 0;
  for (int guard = 0; guard < 64 && pos + 8 <= size; ++guard) {
    uint8_t c[8];
    if (read_at(fh, pos, c, 8) != 8) break;
    const uint32_t len = le32(c + 4);
    const uint32_t body = pos + 8;
    if (!memcmp(c, "fmt ", 4) && len >= 16) {
      uint8_t f[40] = {0};
      const size_t n = len < sizeof(f) ? len : sizeof(f);
      if (read_at(fh, body, f, n) != (int)n) break;
      tag = (uint16_t)le16(f);
      w->channels = (uint16_t)le16(f + 2);
      w->rate = le32(f + 4);
      w->block = (uint16_t)le16(f + 12);
      w->bits = (uint16_t)le16(f + 14);
      if (tag == 0xFFFE && n >= 26) tag = (uint16_t)le16(f + 24); /* WAVE_FORMAT_EXTENSIBLE sub-format */
      w->is_float = tag == 3;
      fmt = true;
    } else if (!memcmp(c, "data", 4)) {
      w->data_off = body;
      w->data_len = len <= size - body ? len : size - body;
      data = true;
    } else if (!memcmp(c, "LIST", 4) && t && len >= 4 && len <= sizeof(buf)) {
      if (read_at(fh, body, buf, len) == (int)len && !memcmp(buf, "INFO", 4)) {
        for (uint32_t i = 4; i + 8 <= len;) {
          const uint32_t sl = le32(buf + i + 4);
          const uint8_t* v = buf + i + 8;
          if (i + 8 + sl > len) break;
          char text[160];
          info_text(v, sl, text, sizeof(text));
          if (!memcmp(buf + i, "INAM", 4)) set_if_empty(t->title, sizeof(t->title), text);
          if (!memcmp(buf + i, "IART", 4)) set_if_empty(t->artist, sizeof(t->artist), text);
          if (!memcmp(buf + i, "IPRD", 4)) set_if_empty(t->album, sizeof(t->album), text);
          if (!memcmp(buf + i, "ITRK", 4) && !t->track) t->track = (uint16_t)atoi(text);
          if (!memcmp(buf + i, "ICRD", 4) && !t->year) t->year = (uint16_t)atoi(text);
          i += 8 + sl + (sl & 1);
        }
      }
    } else if ((!memcmp(c, "id3 ", 4) || !memcmp(c, "ID3 ", 4)) && t) {
      id3v2_parse(fh, body, body + len, t, NULL, 0);
    }
    pos = body + len + (len & 1);
  }
  const bool pcm = tag == 1 && (w->bits == 8 || w->bits == 16 || w->bits == 24 || w->bits == 32);
  const bool flt = tag == 3 && w->bits == 32;
  if (!fmt || !data || !(pcm || flt) || w->channels < 1 || w->channels > 8 || w->rate < 8000 || !w->block)
    return false;
  if (t) t->dur_ms = muldiv(w->data_len / w->block, 1000, w->rate);
  return true;
}

/* ---- entry -------------------------------------------------------------------------- */

static char albumArtist[120];

bool tags_read(const char* path, int fmt, tags_t* t) {
  memset(t, 0, sizeof(*t));
  albumArtist[0] = '\0';
  const int fh = bobo_sd_open(path);
  if (fh < 0) return false;
  const int32_t size = bobo_sd_size(fh);
  bool ok = false;
  if (size > 0) {
    if (fmt == FMT_MP3) {
      id3v2_parse(fh, 0, (uint32_t)size, t, albumArtist, sizeof(albumArtist));
      mp3_info_t m;
      ok = mp3_probe(fh, (uint32_t)size, &m);
      if (ok) t->dur_ms = mp3_duration(&m);
      if (!t->title[0] || !t->artist[0]) id3v1_parse(fh, (uint32_t)size, t);
    } else if (fmt == FMT_FLAC) {
      ok = flac_parse(fh, (uint32_t)size, t, albumArtist, sizeof(albumArtist));
    } else if (fmt == FMT_WAV) {
      wav_info_t w;
      ok = wav_probe(fh, (uint32_t)size, &w, t);
    }
  }
  bobo_sd_close(fh);
  /* A compilation keeps one album: its album artist leads when there is one. */
  if (albumArtist[0] && !t->artist[0]) utf8_copy(t->artist, sizeof(t->artist), albumArtist, strlen(albumArtist));
  return ok;
}

const char* tags_album_artist(void) { return albumArtist; }
