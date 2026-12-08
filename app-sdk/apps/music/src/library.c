/* The music library: scanning the TF card, the cached index (library.bin in
 * the app folder, so reopening is instant), grouping into albums, artists and
 * folders, and the cover thumbnails. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "music.h"

library_t lib;

#define LIB_FILE "library.bin"
#define LIB_MAGIC 0x3142494Du /* "MIB1" */
#define LIB_VERSION 2
#define MAX_DEPTH 8

typedef struct {
  uint32_t magic, version, total, nsongs, pool_len, reserved[3];
} lib_header_t;

static const char kUnknownArtist[] = "未知歌手";
static const char kUnknownAlbum[] = "未知专辑";

const char* S(uint32_t off) { return lib.pool.buf && off < lib.pool.len ? lib.pool.buf + off : ""; }
const char* song_title(int i) { return S(lib.songs[i].title); }
const char* song_artist_name(int i) {
  const char* a = S(lib.songs[i].artist);
  return a[0] ? a : kUnknownArtist;
}
const char* album_display(int a) {
  const char* n = S(lib.albums[a].name);
  return n[0] ? n : kUnknownAlbum;
}

/* Artist an album is filed under: the album artist, else the track artist. */
static const char* group_artist(int i) {
  const char* a = S(lib.songs[i].aartist);
  return a[0] ? a : S(lib.songs[i].artist);
}

void song_dir(int i, char* out, size_t size) {
  const char* p = S(lib.songs[i].path);
  const char* slash = strrchr(p, '/');
  size_t n = slash ? (size_t)(slash - p) : 0;
  if (n >= size) n = size - 1;
  memcpy(out, p, n);
  out[n] = '\0'; /* "" for the card root */
}

static void free_index(void) {
  free(lib.albums);
  free(lib.artists);
  free(lib.folders);
  free(lib.by_title);
  free(lib.by_artist);
  free(lib.album_songs);
  free(lib.artist_songs);
  free(lib.folder_songs);
  free(lib.albums_by_name);
  free(lib.albums_by_artist);
  free(lib.song_album);
  free(lib.song_artist);
  free(lib.song_folder);
  lib.albums = NULL;
  lib.artists = NULL;
  lib.folders = NULL;
  lib.by_title = lib.by_artist = lib.album_songs = lib.artist_songs = lib.folder_songs = NULL;
  lib.albums_by_name = lib.albums_by_artist = lib.song_album = lib.song_artist = lib.song_folder = NULL;
  lib.nalbums = lib.nartists = lib.nfolders = 0;
}

void library_free(void) {
  free_index();
  free(lib.songs);
  free(lib.pool.buf);
  memset(&lib, 0, sizeof(lib));
}

/* ---- sorting and grouping ------------------------------------------------------- */

static int cmp_title(const void* a, const void* b) {
  const int x = *(const uint16_t*)a, y = *(const uint16_t*)b;
  const int c = text_compare(song_title(x), song_title(y));
  return c ? c : text_compare(S(lib.songs[x].artist), S(lib.songs[y].artist));
}

static int cmp_album(const void* a, const void* b) {
  const int x = *(const uint16_t*)a, y = *(const uint16_t*)b;
  int c = text_compare(S(lib.songs[x].album), S(lib.songs[y].album));
  if (!c) c = text_compare(group_artist(x), group_artist(y));
  if (!c) c = (int)lib.songs[x].track - (int)lib.songs[y].track;
  if (!c) c = text_compare(S(lib.songs[x].path), S(lib.songs[y].path));
  return c;
}

static int cmp_artist(const void* a, const void* b) {
  const int x = *(const uint16_t*)a, y = *(const uint16_t*)b;
  int c = text_compare(S(lib.songs[x].artist), S(lib.songs[y].artist));
  if (!c) c = text_compare(S(lib.songs[x].album), S(lib.songs[y].album));
  if (!c) c = (int)lib.songs[x].track - (int)lib.songs[y].track;
  if (!c) c = text_compare(song_title(x), song_title(y));
  return c;
}

static int cmp_path(const void* a, const void* b) {
  const int x = *(const uint16_t*)a, y = *(const uint16_t*)b;
  static char dx[256], dy[256]; /* static: qsort recurses, the app stack is 12 KB */
  song_dir(x, dx, sizeof(dx));
  song_dir(y, dy, sizeof(dy));
  const int c = text_compare(dx, dy);
  return c ? c : text_compare(S(lib.songs[x].path), S(lib.songs[y].path));
}

static int cmp_album_name(const void* a, const void* b) {
  const int x = *(const uint16_t*)a, y = *(const uint16_t*)b;
  const int c = text_compare(S(lib.albums[x].name), S(lib.albums[y].name));
  return c ? c : text_compare(S(lib.albums[x].artist), S(lib.albums[y].artist));
}

static int cmp_album_artist(const void* a, const void* b) {
  const int x = *(const uint16_t*)a, y = *(const uint16_t*)b;
  const int c = text_compare(S(lib.albums[x].artist), S(lib.albums[y].artist));
  return c ? c : text_compare(S(lib.albums[x].name), S(lib.albums[y].name));
}

static uint16_t* identity(int n) {
  uint16_t* v = (uint16_t*)malloc((size_t)(n ? n : 1) * sizeof(uint16_t));
  if (v)
    for (int i = 0; i < n; ++i) v[i] = (uint16_t)i;
  return v;
}

static bool build_index(void) {
  free_index();
  const int n = lib.nsongs;
  lib.total_ms = 0;
  for (int i = 0; i < n; ++i) lib.total_ms += lib.songs[i].dur_ms;
  lib.by_title = identity(n);
  lib.album_songs = identity(n);
  lib.artist_songs = identity(n);
  lib.folder_songs = identity(n);
  lib.song_album = identity(n);
  lib.song_artist = identity(n);
  lib.song_folder = identity(n);
  lib.albums = (album_t*)calloc((size_t)(n ? n : 1), sizeof(album_t));
  lib.artists = (artist_t*)calloc((size_t)(n ? n : 1), sizeof(artist_t));
  lib.folders = (folder_t*)calloc((size_t)(n ? n : 1), sizeof(folder_t));
  if (!lib.by_title || !lib.album_songs || !lib.artist_songs || !lib.folder_songs || !lib.song_album ||
      !lib.song_artist || !lib.song_folder || !lib.albums || !lib.artists || !lib.folders)
    return false;
  qsort(lib.by_title, (size_t)n, sizeof(uint16_t), cmp_title);

  /* Albums: same album name and album artist. */
  qsort(lib.album_songs, (size_t)n, sizeof(uint16_t), cmp_album);
  for (int i = 0; i < n;) {
    const int s0 = lib.album_songs[i];
    int j = i + 1;
    while (j < n && !text_compare(S(lib.songs[lib.album_songs[j]].album), S(lib.songs[s0].album)) &&
           !text_compare(group_artist(lib.album_songs[j]), group_artist(s0)))
      ++j;
    album_t* a = &lib.albums[lib.nalbums];
    a->name = lib.songs[s0].album;
    a->artist = lib.songs[s0].aartist ? lib.songs[s0].aartist : lib.songs[s0].artist;
    a->first = (uint16_t)i;
    a->count = (uint16_t)(j - i);
    a->cover_song = NO_INDEX;
    for (int k = i; k < j; ++k) {
      const song_t* s = &lib.songs[lib.album_songs[k]];
      lib.song_album[lib.album_songs[k]] = (uint16_t)lib.nalbums;
      a->dur_ms += s->dur_ms;
      if (s->year > a->year) a->year = s->year;
      if (a->cover_song == NO_INDEX && s->art_len) a->cover_song = lib.album_songs[k];
    }
    uint32_t key = hash32(S(a->name), 0);
    key = hash32(S(a->artist), key);
    if (a->cover_song != NO_INDEX) key ^= lib.songs[a->cover_song].art_len * 2654435761u;
    a->key = key;
    a->art = a->cover_song != NO_INDEX ? COVER_EMBEDDED : COVER_UNKNOWN;
    ++lib.nalbums;
    i = j;
  }
  lib.albums_by_name = identity(lib.nalbums);
  lib.albums_by_artist = identity(lib.nalbums);
  if (!lib.albums_by_name || !lib.albums_by_artist) return false;
  qsort(lib.albums_by_name, (size_t)lib.nalbums, sizeof(uint16_t), cmp_album_name);
  qsort(lib.albums_by_artist, (size_t)lib.nalbums, sizeof(uint16_t), cmp_album_artist);

  /* Artists (the track artist). */
  qsort(lib.artist_songs, (size_t)n, sizeof(uint16_t), cmp_artist);
  for (int i = 0; i < n;) {
    const int s0 = lib.artist_songs[i];
    int j = i + 1;
    while (j < n && !text_compare(S(lib.songs[lib.artist_songs[j]].artist), S(lib.songs[s0].artist))) ++j;
    artist_t* r = &lib.artists[lib.nartists];
    r->name = lib.songs[s0].artist;
    r->first = (uint16_t)i;
    r->count = (uint16_t)(j - i);
    int lastAlbum = -1;
    for (int k = i; k < j; ++k) {
      const int s = lib.artist_songs[k];
      lib.song_artist[s] = (uint16_t)lib.nartists;
      if (lib.songs[s].album && lib.song_album[s] != lastAlbum) {
        lastAlbum = lib.song_album[s];
        ++r->albums;
      }
    }
    ++lib.nartists;
    i = j;
  }

  /* Folders. */
  qsort(lib.folder_songs, (size_t)n, sizeof(uint16_t), cmp_path);
  static char dir[256], other[256];
  for (int i = 0; i < n;) {
    const int s0 = lib.folder_songs[i];
    song_dir(s0, dir, sizeof(dir));
    int j = i + 1;
    while (j < n) {
      song_dir(lib.folder_songs[j], other, sizeof(other));
      if (text_compare(dir, other)) break;
      ++j;
    }
    folder_t* f = &lib.folders[lib.nfolders];
    f->path = pool_add(&lib.pool, dir, strlen(dir));
    if (f->path == UINT32_MAX) f->path = 0;
    f->first = (uint16_t)i;
    f->count = (uint16_t)(j - i);
    for (int k = i; k < j; ++k) lib.song_folder[lib.folder_songs[k]] = (uint16_t)lib.nfolders;
    ++lib.nfolders;
    i = j;
  }
  return true;
}

int album_of_key(uint32_t key) {
  for (int a = 0; a < lib.nalbums; ++a)
    if (lib.albums[a].key == key) return a;
  return -1;
}

int artist_named(const char* name) {
  for (int a = 0; a < lib.nartists; ++a)
    if (!strcmp(S(lib.artists[a].name), name)) return a;
  return -1;
}

int folder_at(const char* path) {
  for (int f = 0; f < lib.nfolders; ++f)
    if (!strcmp(S(lib.folders[f].path), path)) return f;
  return -1;
}

int song_at_path(const char* path) {
  for (int i = 0; i < lib.nsongs; ++i)
    if (!strcmp(S(lib.songs[i].path), path)) return i;
  return -1;
}

/* ---- the cached index ---------------------------------------------------------- */

bool library_load(void) {
  lib_header_t h;
  if (bobo_file_read(LIB_FILE, &h, sizeof(h)) != (int)sizeof(h) || h.magic != LIB_MAGIC || h.version != LIB_VERSION ||
      h.nsongs > MAX_SONGS || h.total != sizeof(h) + h.nsongs * sizeof(song_t) + h.pool_len || !h.pool_len)
    return false;
  uint8_t* data = (uint8_t*)malloc(h.total);
  if (!data) return false;
  if (bobo_file_read(LIB_FILE, data, h.total) != (int)h.total) {
    free(data);
    return false;
  }
  library_free();
  lib.songs = (song_t*)malloc((size_t)(h.nsongs ? h.nsongs : 1) * sizeof(song_t));
  lib.pool.buf = (char*)malloc(h.pool_len + 1024);
  if (!lib.songs || !lib.pool.buf) {
    free(data);
    library_free();
    return false;
  }
  memcpy(lib.songs, data + sizeof(h), h.nsongs * sizeof(song_t));
  memcpy(lib.pool.buf, data + sizeof(h) + h.nsongs * sizeof(song_t), h.pool_len);
  lib.pool.len = h.pool_len;
  lib.pool.cap = h.pool_len + 1024;
  lib.nsongs = (int)h.nsongs;
  free(data);
  for (int i = 0; i < lib.nsongs; ++i)
    if (lib.songs[i].path >= lib.pool.len || lib.songs[i].title >= lib.pool.len) {
      library_free();
      return false;
    }
  return build_index();
}

bool library_save(void) {
  lib_header_t h = {LIB_MAGIC, LIB_VERSION, 0, (uint32_t)lib.nsongs, lib.pool.len, {0, 0, 0}};
  h.total = sizeof(h) + h.nsongs * sizeof(song_t) + h.pool_len;
  uint8_t* data = (uint8_t*)malloc(h.total);
  if (!data) return false;
  memcpy(data, &h, sizeof(h));
  memcpy(data + sizeof(h), lib.songs, h.nsongs * sizeof(song_t));
  memcpy(data + sizeof(h) + h.nsongs * sizeof(song_t), lib.pool.buf, h.pool_len);
  const bool ok = bobo_file_write(LIB_FILE, data, h.total);
  free(data);
  return ok;
}

/* ---- scanning ---------------------------------------------------------------------- */

/* Names from the file when the tags have none: "03 - 歌名", "歌手 - 歌名". */
static void guess_from_name(const char* name, tags_t* t, bool* guessed) {
  char base[160];
  utf8_copy(base, sizeof(base), name, strlen(name));
  char* dot = strrchr(base, '.');
  if (dot) *dot = '\0';
  const char* p = base;
  int digits = 0;
  while (p[digits] >= '0' && p[digits] <= '9') ++digits;
  if (digits > 0 && digits <= 3 && (p[digits] == ' ' || p[digits] == '.' || p[digits] == '-' || p[digits] == '_')) {
    if (!t->track) t->track = (uint16_t)atoi(p);
    p += digits;
    while (*p == ' ' || *p == '.' || *p == '-' || *p == '_') ++p;
    if (!*p) p = base;
  }
  if (!t->title[0]) {
    const char* dash = strstr(p, " - ");
    if (dash && !t->artist[0] && dash > p) {
      utf8_copy(t->artist, sizeof(t->artist), p, (size_t)(dash - p));
      p = dash + 3;
    }
    utf8_copy(t->title, sizeof(t->title), p, strlen(p));
    *guessed = true;
  }
}

static bool skip_dir(const char* parent, const char* name) {
  if (name[0] == '.' || name[0] == '$') return true; /* hidden, recycle bins */
  if (!parent[0] || !strcmp(parent, "/")) {
    static const char* const kSkip[] = {"System Volume Information", "LOST.DIR", "apps", "FOUND.000"};
    for (size_t i = 0; i < sizeof(kSkip) / sizeof(kSkip[0]); ++i)
      if (!text_compare(name, kSkip[i])) return true;
  }
  return false;
}

typedef struct {
  char* path;
  int depth;
} pending_t;

/* The previous scan, to reuse the tags of files that did not change. */
static song_t* oldSongs;
static int oldCount;
static pool_t oldPool;
static uint16_t* oldByPath;

static const char* oldS(uint32_t off) { return off < oldPool.len ? oldPool.buf + off : ""; }

static int cmp_old_path(const void* a, const void* b) {
  return strcmp(oldS(oldSongs[*(const uint16_t*)a].path), oldS(oldSongs[*(const uint16_t*)b].path));
}

static const song_t* old_song(const char* path, uint32_t size) {
  int lo = 0, hi = oldCount - 1;
  while (lo <= hi) {
    const int mid = (lo + hi) / 2;
    const song_t* s = &oldSongs[oldByPath[mid]];
    const int c = strcmp(oldS(s->path), path);
    if (!c) return s->size == size ? s : NULL;
    if (c < 0)
      lo = mid + 1;
    else
      hi = mid - 1;
  }
  return NULL;
}

static uint32_t add_str(const char* s) {
  const uint32_t off = pool_add(&lib.pool, s, strlen(s));
  return off == UINT32_MAX ? 0 : off;
}

static bool add_song(const char* path, const char* name, int fmt, uint32_t size) {
  if (lib.nsongs >= MAX_SONGS) return false;
  song_t* s = &lib.songs[lib.nsongs];
  memset(s, 0, sizeof(*s));
  const song_t* old = old_song(path, size);
  if (old) {
    *s = *old;
    s->path = add_str(path);
    s->title = add_str(oldS(old->title));
    s->artist = add_str(oldS(old->artist));
    s->album = add_str(oldS(old->album));
    s->aartist = add_str(oldS(old->aartist));
    ++lib.nsongs;
    return true;
  }
  static tags_t t;
  if (!tags_read(path, fmt, &t)) return false; /* not playable audio */
  bool guessed = false;
  guess_from_name(name, &t, &guessed);
  if (!t.album[0]) {
    /* Untagged files group by folder ("录音" for /Music/录音). */
    const char* end = strrchr(path, '/');
    if (end && end > path) {
      const char* start = end - 1;
      while (start > path && *start != '/') --start;
      if (*start == '/') ++start;
      utf8_copy(t.album, sizeof(t.album), start, (size_t)(end - start));
    }
  }
  s->path = add_str(path);
  s->title = add_str(t.title);
  s->artist = add_str(t.artist);
  s->album = add_str(t.album);
  s->aartist = add_str(tags_album_artist());
  s->art_off = t.art_off;
  s->art_len = t.art_len;
  s->art_type = t.art_type;
  s->dur_ms = t.dur_ms;
  s->size = size;
  s->track = t.track;
  s->year = t.year;
  s->fmt = (uint8_t)fmt;
  s->flags = guessed ? SONG_NAMED_BY_FILE : 0;
  ++lib.nsongs;
  return true;
}

bool library_scan(scan_progress_t progress) {
  /* Keep the old library for unchanged files. */
  free_index();
  oldSongs = lib.songs;
  oldCount = lib.nsongs;
  oldPool = lib.pool;
  oldByPath = identity(oldCount);
  if (oldByPath) qsort(oldByPath, (size_t)oldCount, sizeof(uint16_t), cmp_old_path);
  if (!oldByPath) oldCount = 0;
  memset(&lib, 0, sizeof(lib));
  lib.songs = (song_t*)malloc(MAX_SONGS * sizeof(song_t));
  pending_t* stack = (pending_t*)malloc(64 * sizeof(pending_t));
  int depth = 0, cap = 64, files = 0;
  bool ok = lib.songs && stack;
  if (ok) {
    /* /Music first (popped first), then the rest of the card. */
    stack[depth].path = str_dup("/");
    stack[depth++].depth = 0;
    stack[depth].path = str_dup("/Music");
    stack[depth++].depth = 1;
  }
  static bobo_sd_entry_t e;
  static char path[260];
  uint32_t lastReport = 0;
  while (ok && depth > 0) {
    pending_t cur = stack[--depth];
    if (!cur.path) continue;
    const int dh = bobo_sd_dir_open(cur.path);
    if (dh > 0) {
      const bool root = !strcmp(cur.path, "/");
      while (bobo_sd_dir_next(dh, &e)) {
        const size_t plen = strlen(cur.path), nlen = strlen(e.name);
        if (plen + nlen + 2 > sizeof(path) - 1) continue;
        snprintf(path, sizeof(path), "%s/%s", root ? "" : cur.path, e.name);
        if (e.is_dir) {
          if (skip_dir(cur.path, e.name) || cur.depth >= MAX_DEPTH) continue;
          if (root && !text_compare(e.name, "Music")) continue; /* already queued */
          if (depth == cap) {
            pending_t* grown = (pending_t*)realloc(stack, (size_t)cap * 2 * sizeof(pending_t));
            if (!grown) continue;
            stack = grown;
            cap *= 2;
          }
          stack[depth].path = str_dup(path);
          stack[depth++].depth = cur.depth + 1;
          continue;
        }
        const int fmt = format_of(e.name);
        if (fmt == FMT_NONE || e.name[0] == '.' || e.size < 64) continue;
        ++files;
        add_song(path, e.name, fmt, e.size);
        if (progress && (bobo_millis() - lastReport > 700 || files % 25 == 0)) {
          lastReport = bobo_millis();
          if (!progress(lib.nsongs, files, cur.path)) {
            ok = false;
            break;
          }
        }
      }
      bobo_sd_dir_close(dh);
    }
    if (progress && ok && bobo_millis() - lastReport > 700) {
      lastReport = bobo_millis();
      if (!progress(lib.nsongs, files, cur.path)) ok = false;
    }
    free(cur.path);
  }
  while (depth > 0) free(stack[--depth].path);
  free(stack);
  free(oldSongs);
  free(oldPool.buf);
  free(oldByPath);
  oldSongs = NULL;
  oldPool.buf = NULL;
  oldByPath = NULL;
  oldCount = 0;
  if (!lib.songs) return false;
  if (!lib.pool.buf) pool_add(&lib.pool, "", 0);
  if (!build_index()) return false;
  library_save();
  bobo_log("scan: %d songs in %d files, %d albums, %d artists", lib.nsongs, files, lib.nalbums, lib.nartists);
  return ok;
}

/* ---- covers ------------------------------------------------------------------------ */

static const int kCoverPx[CS_COUNT] = {268, 204, 112, 46};

int cover_px(int c) { return px(kCoverPx[c]); }

/* The big sleeve on the playing page is kept in the panel's 4 grays; the
 * small ones are dithered (a gray pass on every list page would be slow). */
static int cover_flags(int c) { return BOBO_IMAGE_FILL | (c == CS_SLEEVE ? BOBO_IMAGE_GRAY : 0); }

static void cover_name(int a, int c, char* out, size_t size) {
  snprintf(out, size, "c%08x_%d.bmp", (unsigned)lib.albums[a].key, cover_px(c));
}

bool cover_ready(int a, int c) {
  album_t* al = &lib.albums[a];
  if (al->cached & (1u << c)) return true;
  if (al->art == COVER_NONE) return false;
  char name[40];
  cover_name(a, c, name, sizeof(name));
  uint8_t probe[2];
  if (bobo_file_read(name, probe, sizeof(probe)) == (int)sizeof(probe)) {
    al->cached |= (uint8_t)(1u << c);
    return true;
  }
  return false;
}

bool cover_make(int a, int c) {
  if (cover_ready(a, c)) return true;
  album_t* al = &lib.albums[a];
  if (al->art == COVER_NONE) return false;
  char name[40];
  cover_name(a, c, name, sizeof(name));
  const int size = cover_px(c);
  const uint32_t t0 = bobo_millis();
  bool ok = false;
  if (al->cover_song != NO_INDEX) {
    const song_t* s = &lib.songs[al->cover_song];
    ok = bobo_image_save(S(s->path), s->art_off, s->art_len, name, size, size, cover_flags(c));
  }
  if (!ok) {
    /* A cover image next to the files. */
    static char dir[256], path[300];
    song_dir(lib.album_songs[al->first], dir, sizeof(dir));
    static const char* const kNames[] = {"cover.jpg", "folder.jpg", "front.jpg", "cover.png", "folder.png",
                                         "album.jpg", "cover.jpeg"};
    for (size_t i = 0; i < sizeof(kNames) / sizeof(kNames[0]) && !ok; ++i) {
      snprintf(path, sizeof(path), "%s/%s", dir, kNames[i]);
      const int fh = bobo_sd_open(path);
      if (fh < 0) continue;
      bobo_sd_close(fh);
      ok = bobo_image_save(path, 0, 0, name, size, size, cover_flags(c));
      if (ok) al->art = COVER_FILE;
    }
  }
  if (ok)
    al->cached |= (uint8_t)(1u << c);
  else
    al->art = COVER_NONE;
  bobo_log("cover %s: %s in %u ms", name, ok ? "made" : "none", (unsigned)(bobo_millis() - t0));
  return ok;
}

bool cover_draw(int a, int c, int x, int y) {
  if (!cover_ready(a, c)) return false;
  char name[40];
  cover_name(a, c, name, sizeof(name));
  const int size = cover_px(c);
  if (bobo_image_draw(name, x, y, size, size, cover_flags(c))) return true;
  /* Saved but not drawable: stop trying (the placeholder stays). */
  lib.albums[a].cached &= (uint8_t) ~(1u << c);
  lib.albums[a].art = COVER_NONE;
  return false;
}
