/* 音乐: a local music player for the TF card (MP3, FLAC, WAV). Shared types. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bobo_app.h"

#define MAX_SONGS 4000
#define NO_INDEX 0xFFFF

/* ---- util.c ------------------------------------------------------------- */

int px(int n); /* sizes are designed for the 3.97" screen */
size_t utf8_len(unsigned char lead);
/* Copies at most size - 1 bytes of `src`, never splitting a UTF-8 character. */
void utf8_copy(char* dst, size_t size, const char* src, size_t src_len);
/* `text` cut with "…" to `max_w` pixels in `font`. */
void text_fit(int font, const char* text, int max_w, char* out, size_t size);
/* The first character worth showing on a placeholder (skips spaces and quotes). */
void first_char(const char* s, char* out, size_t size);
int text_compare(const char* a, const char* b); /* ASCII case-insensitive, then by code point */
uint32_t hash32(const char* s, uint32_t seed);
void format_time(uint32_t ms, char* out, size_t size); /* 3:07, 1:02:03 */
bool ends_with_ci(const char* s, const char* suffix);
uint32_t rand32(void);
const void* mem_find(const void* p, int c, size_t n); /* memchr is not in the host's libc subset */
char* str_dup(const char* s);
/* 64-bit division without libgcc's __udivdi3 (it breaks the app.elf link). */
uint64_t udiv64(uint64_t n, uint32_t d);
uint32_t muldiv(uint32_t a, uint32_t b, uint32_t c); /* a * b / c */

typedef struct {
  char* buf;
  uint32_t len, cap;
} pool_t;
/* Appends a NUL-terminated copy; offset 0 is always "". UINT32_MAX when out of memory. */
uint32_t pool_add(pool_t* p, const char* s, size_t n);

/* ---- tags.c: metadata of one file ---------------------------------------- */

enum { FMT_NONE = 0, FMT_MP3 = 1, FMT_FLAC = 2, FMT_WAV = 3 };
enum { ART_NONE = 0, ART_JPEG = 1, ART_PNG = 2 };

typedef struct {
  char title[160];
  char artist[120];
  char album[120];
  uint16_t track, year;
  uint32_t dur_ms;
  uint32_t art_off, art_len; /* embedded picture bytes in the file */
  uint8_t art_type;
} tags_t;

int format_of(const char* name); /* by extension */
bool tags_read(const char* path, int fmt, tags_t* out);
const char* tags_album_artist(void); /* of the last tags_read ("" when untagged) */

/* MPEG audio stream facts for the decoder's seeking and the duration. */
typedef struct {
  uint32_t audio_start, audio_end; /* first frame .. before an ID3v1 tag */
  uint32_t rate, frames, bitrate;  /* frames: from a Xing/VBRI header, else 0 */
  uint16_t samples_per_frame;
  uint8_t channels;
  bool has_toc;
  uint8_t toc[100];
} mp3_info_t;
bool mp3_probe(int fh, uint32_t file_size, mp3_info_t* out);

/* RIFF WAVE layout for the decoder. */
typedef struct {
  uint32_t data_off, data_len, rate;
  uint16_t channels, bits, block;
  bool is_float;
} wav_info_t;
bool wav_probe(int fh, uint32_t file_size, wav_info_t* out, tags_t* tags);

/* ---- library.c ------------------------------------------------------------- */

typedef struct {
  uint32_t path, title, artist, album, aartist; /* pool offsets; aartist: album artist */
  uint32_t art_off, art_len;
  uint32_t dur_ms, size;
  uint16_t track, year;
  uint8_t fmt, art_type;
  uint16_t flags; /* SONG_* */
} song_t;

enum { SONG_NAMED_BY_FILE = 1 };

typedef struct {
  uint32_t name, artist; /* pool offsets */
  uint32_t key;          /* names the cached covers */
  uint16_t first, count; /* range of lib.album_songs */
  uint16_t cover_song;   /* a song with embedded art, or NO_INDEX */
  uint16_t year;
  uint32_t dur_ms;
  uint8_t art;       /* COVER_* */
  uint8_t cached;    /* bit per cover size */
} album_t;

typedef struct {
  uint32_t name;
  uint16_t first, count, albums;
} artist_t;

typedef struct {
  uint32_t path; /* the folder, "/Music/a" */
  uint16_t first, count;
} folder_t;

enum { COVER_UNKNOWN = 0, COVER_NONE = 1, COVER_EMBEDDED = 2, COVER_FILE = 3 };

typedef struct {
  song_t* songs;
  int nsongs;
  pool_t pool;
  album_t* albums;
  int nalbums;
  artist_t* artists;
  int nartists;
  folder_t* folders;
  int nfolders;
  uint16_t* by_title;      /* songs by title */
  uint16_t* by_artist;     /* songs by artist, album, track */
  uint16_t* album_songs;   /* per album, track order */
  uint16_t* artist_songs;  /* per artist, album then track */
  uint16_t* folder_songs;  /* per folder, file name order */
  uint16_t* albums_by_name;
  uint16_t* albums_by_artist;
  uint16_t* song_album;  /* song -> album */
  uint16_t* song_artist; /* song -> artist */
  uint16_t* song_folder; /* song -> folder */
  uint64_t total_ms;
} library_t;

extern library_t lib;

const char* S(uint32_t off);
const char* song_title(int i);
const char* song_artist_name(int i); /* "未知歌手" when untagged */
const char* album_display(int a);
bool library_load(void);
bool library_save(void);
/* Called every few files: false cancels. */
typedef bool (*scan_progress_t)(int found, int files, const char* dir);
bool library_scan(scan_progress_t progress);
void library_free(void);
int album_of_key(uint32_t key);
int artist_named(const char* name);
int folder_at(const char* path);
int song_at_path(const char* path);
/* The folder part of a song path ("/Music/a/b.mp3" -> "/Music/a"). */
void song_dir(int i, char* out, size_t size);

/* Cover thumbnails: COVER_* sizes, cached as BMPs in the app folder. */
enum { CS_SLEEVE = 0, CS_GRID = 1, CS_DETAIL = 2, CS_ROW = 3, CS_COUNT = 4 };
int cover_px(int size_class);
/* True when the album's cover for this size is cached and drawable. */
bool cover_ready(int album, int size_class);
/* Makes it if there is art (0.1..1 s); false when the album has none. */
bool cover_make(int album, int size_class);
bool cover_draw(int album, int size_class, int x, int y);

/* ---- player.c ---------------------------------------------------------------- */

enum { REPEAT_OFF = 0, REPEAT_ALL = 1, REPEAT_ONE = 2 };
enum { CTX_ALL = 0, CTX_ALBUM = 1, CTX_ARTIST = 2, CTX_FOLDER = 3 };

typedef struct {
  int ctx, ctx_index;     /* what the queue was made from */
  uint16_t* queue;        /* song indices in play order */
  int qlen, qpos;
  bool shuffle;
  int repeat;
  int volume;
  int cur;                /* song playing (heard now), -1 none */
  bool playing;           /* sound is going out (or should be) */
  bool interrupted;       /* the voice chat took the speaker */
  bool resume_after_interrupt;
  int error;              /* last open/decode problem, 0 none */
} player_t;

extern player_t player;

/* The songs of a list context (CTX_*, index into albums/artists/folders). */
int context_songs(int ctx, int idx, const uint16_t** out);
void player_init(void);
/* Plays `list` (n songs) from list[start]; shuffle reorders the rest. */
void player_play_list(int ctx, int ctx_index, const uint16_t* list, int n, int start, bool shuffle);
void player_play_queue_index(int q);
/* Around library_scan(): the song playing goes on; the queue is rebuilt by path. */
void player_scan_begin(void);
void player_scan_end(void);
void player_toggle(void);
void player_pause(void);
void player_resume(void);
void player_next(void);
void player_prev(void);
void player_seek(uint32_t ms);
void player_set_shuffle(bool on);
void player_cycle_repeat(void);
void player_set_volume(int percent);
/* Decodes and queues audio for up to budget_ms. True when the song shown
 * changed (track end, queue end). */
bool player_pump(uint32_t budget_ms);
uint32_t player_position_ms(void);
uint32_t player_duration_ms(void);
int player_next_song(void); /* what plays after the current one, -1 none */
void player_audio_event(int code);
void player_save(void);
/* Restores the last queue and position (paused). */
void player_restore(void);
void player_shutdown(void);
/* The time a full buffer still lasts: how long the app may block. */
uint32_t player_buffered_ms(void);
bool player_needs_data(void);
