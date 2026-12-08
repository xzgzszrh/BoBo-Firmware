/* Playback: one decoder at a time (minimp3, dr_flac, or the WAV reader below)
 * on the app task, writing into the host's audio buffer (bobo_audio_*), which
 * a host task plays out. The app tops the buffer up between events and
 * drawing; the buffer (~5 s) covers panel refreshes and file work.
 * Consecutive songs with the same format follow each other without a gap:
 * the next one is decoded into the buffer behind the current one, and the
 * song shown switches when playback reaches the boundary. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "music.h"
#include "third_party/dr_libs/dr_config.h"
#include "third_party/dr_libs/dr_flac.h"
#include "third_party/minimp3/minimp3.h"

player_t player;

#define PCM_SAMPLES MINIMP3_MAX_SAMPLES_PER_FRAME /* 1152 stereo frames */
#define MP3_IN_BYTES (16 * 1024)
#define RESUME_FILE "resume.bin"
#define RESUME_MAGIC 0x31534552u /* "RES1" */

typedef struct {
  int fmt, fh;
  uint32_t size, pos; /* file size; read position (dr_flac's callbacks) */
  uint32_t rate;
  int channels;
  bool eof;
  /* MP3 */
  mp3dec_t mp3;
  mp3_info_t mi;
  uint8_t* in;
  size_t in_len, in_pos;
  uint32_t in_file;  /* file offset of the next read */
  uint32_t dur_ms;
  /* FLAC */
  drflac* flac;
  /* WAV */
  wav_info_t wav;
  uint32_t wav_pos;
  uint8_t* raw;
  /* decoded, not yet queued */
  int16_t pcm[PCM_SAMPLES];
  size_t pcm_frames, pcm_off;
} dec_t;

static dec_t dec;
static bool decOpen;
static int decQ = -1;            /* queue index the decoder is on */
static bool audioOpen;
static uint32_t audioRate;
static int audioCh;
static uint32_t written;          /* frames queued since the last flush */
static uint32_t trackStartPlayed; /* bobo_audio_played() where the song shown began */
static uint32_t trackStartMs;     /* its position there (after a seek) */
static uint32_t pausedMs;         /* position while nothing is queued */
static int pendingQ = -1;         /* the next song, already queued behind the current one */
static uint32_t pendingAt;
static bool drainForFormat;       /* the next song needs another rate: let the buffer run out */
static bool queueEnded;
static uint16_t* baseList;        /* the queue before shuffling */
static uint32_t decodeMs, decodedFrames, statsAt;

static uint32_t clamp_ms(uint32_t ms, uint32_t dur) { return dur && ms > dur ? dur : ms; }

/* ---- WAV reader (dr_wav trips the Xtensa linker in a -shared build) --------------------- */

static size_t wav_fill(void) {
  const uint32_t block = dec.wav.block;
  const uint32_t end = dec.wav.data_off + dec.wav.data_len;
  size_t frames = PCM_SAMPLES / (size_t)dec.channels;
  if (frames * block > 9216) frames = 9216 / block;
  const uint32_t left = dec.wav_pos < end ? (end - dec.wav_pos) / block : 0;
  if (frames > left) frames = left;
  if (!frames) return 0;
  if (!bobo_sd_seek(dec.fh, dec.wav_pos)) return 0;
  const int got = bobo_sd_read(dec.fh, dec.raw, frames * block);
  if (got <= 0) return 0;
  frames = (size_t)got / block;
  dec.wav_pos += (uint32_t)(frames * block);
  const int bps = (int)(block / (uint32_t)dec.channels);
  int16_t* out = dec.pcm;
  for (size_t f = 0; f < frames; ++f) {
    const uint8_t* p = dec.raw + f * block;
    for (int c = 0; c < dec.channels; ++c, p += bps) {
      int32_t s;
      if (bps == 1) {
        s = ((int32_t)p[0] - 128) << 8;
      } else if (bps == 2) {
        s = (int16_t)(p[0] | p[1] << 8);
      } else if (bps == 3) {
        s = (int16_t)(p[1] | p[2] << 8);
      } else if (dec.wav.is_float) {
        float v;
        memcpy(&v, p, 4);
        v *= 32767.0f;
        s = v > 32767.0f ? 32767 : v < -32768.0f ? -32768 : (int32_t)v;
      } else {
        s = (int16_t)(p[2] | p[3] << 8);
      }
      *out++ = (int16_t)s;
    }
  }
  return frames;
}

/* ---- MP3 ---------------------------------------------------------------------------- */

static void mp3_refill(void) {
  if (dec.in_pos > 0) {
    memmove(dec.in, dec.in + dec.in_pos, dec.in_len - dec.in_pos);
    dec.in_len -= dec.in_pos;
    dec.in_pos = 0;
  }
  const uint32_t end = dec.mi.audio_end;
  if (dec.in_file >= end || dec.in_len >= MP3_IN_BYTES) return;
  size_t want = MP3_IN_BYTES - dec.in_len;
  if (want > end - dec.in_file) want = end - dec.in_file;
  if (!bobo_sd_seek(dec.fh, dec.in_file)) return;
  const int got = bobo_sd_read(dec.fh, dec.in + dec.in_len, want);
  if (got > 0) {
    dec.in_len += (size_t)got;
    dec.in_file += (uint32_t)got;
  } else {
    dec.in_file = end;
  }
}

static size_t mp3_fill(void) {
  for (int guard = 0; guard < 64; ++guard) {
    if (dec.in_len - dec.in_pos < 4096) mp3_refill();
    if (dec.in_len <= dec.in_pos) return 0;
    mp3dec_frame_info_t info;
    int16_t* out = dec.pcm;
    const int samples = mp3dec_decode_frame(&dec.mp3, dec.in + dec.in_pos, (int)(dec.in_len - dec.in_pos), out, &info);
    if (info.frame_bytes <= 0) {
      /* No frame in what is buffered: at the end of the file, or garbage. */
      if (dec.in_file >= dec.mi.audio_end) return 0;
      dec.in_pos = dec.in_len > 2048 ? dec.in_len - 2048 : dec.in_pos;
      continue;
    }
    dec.in_pos += (size_t)info.frame_bytes;
    if (samples <= 0) continue; /* a skipped frame (or the first after a seek) */
    if (info.channels != dec.channels) {
      /* The rare file that switches between mono and stereo. */
      if (info.channels == 1 && dec.channels == 2) {
        for (int i = samples - 1; i >= 0; --i) out[2 * i] = out[2 * i + 1] = out[i];
      } else if (info.channels == 2 && dec.channels == 1) {
        for (int i = 0; i < samples; ++i) out[i] = (int16_t)(((int32_t)out[2 * i] + out[2 * i + 1]) / 2);
      }
    }
    return (size_t)samples;
  }
  return 0;
}

static bool mp3_seek(uint32_t ms) {
  const mp3_info_t* m = &dec.mi;
  const uint32_t span = m->audio_end - m->audio_start;
  uint32_t off = m->audio_start;
  if (dec.dur_ms && ms) {
    if (m->has_toc) {
      const float pct = (float)ms * 100.0f / (float)dec.dur_ms;
      int i = (int)pct;
      if (i > 99) i = 99;
      const float a = m->toc[i], b = i < 99 ? m->toc[i + 1] : 256.0f;
      const float x = a + (b - a) * (pct - (float)i);
      off += (uint32_t)(x / 256.0f * (float)span);
    } else {
      off += muldiv(span, ms, dec.dur_ms);
    }
  }
  dec.in_len = dec.in_pos = 0;
  dec.in_file = off;
  mp3dec_init(&dec.mp3);
  return true;
}

/* ---- FLAC callbacks ------------------------------------------------------------------------- */

static size_t flac_read(void* user, void* out, size_t n) {
  dec_t* d = (dec_t*)user;
  const int got = bobo_sd_read(d->fh, out, n);
  if (got <= 0) return 0;
  d->pos += (uint32_t)got;
  return (size_t)got;
}

static drflac_bool32 flac_seek(void* user, int offset, drflac_seek_origin origin) {
  dec_t* d = (dec_t*)user;
  int64_t p = origin == DRFLAC_SEEK_SET ? offset : origin == DRFLAC_SEEK_CUR ? (int64_t)d->pos + offset : (int64_t)d->size + offset;
  if (p < 0 || p > (int64_t)d->size || !bobo_sd_seek(d->fh, (uint32_t)p)) return DRFLAC_FALSE;
  d->pos = (uint32_t)p;
  return DRFLAC_TRUE;
}

static drflac_bool32 flac_tell(void* user, drflac_int64* cursor) {
  *cursor = ((dec_t*)user)->pos;
  return DRFLAC_TRUE;
}

/* ---- one decoder ---------------------------------------------------------------------------- */

static void dec_close(void) {
  if (dec.flac) drflac_close(dec.flac);
  dec.flac = NULL;
  if (dec.fh > 0) bobo_sd_close(dec.fh);
  dec.fh = 0;
  free(dec.in);
  free(dec.raw);
  dec.in = NULL;
  dec.raw = NULL;
  decOpen = false;
}

/* Decodes the next block into dec.pcm; false at the end of the song. */
static bool dec_fill(void) {
  size_t frames = 0;
  if (dec.fmt == FMT_MP3) {
    frames = mp3_fill();
  } else if (dec.fmt == FMT_FLAC) {
    frames = (size_t)drflac_read_pcm_frames_s16(dec.flac, PCM_SAMPLES / (size_t)dec.channels, dec.pcm);
  } else {
    frames = wav_fill();
  }
  decodedFrames += (uint32_t)frames;
  dec.pcm_frames = frames;
  dec.pcm_off = 0;
  return frames > 0;
}

static bool dec_seek(uint32_t ms) {
  bool ok = false;
  const uint64_t frame = muldiv(ms, dec.rate, 1000);
  if (dec.fmt == FMT_MP3) {
    ok = mp3_seek(ms);
  } else if (dec.fmt == FMT_FLAC) {
    ok = drflac_seek_to_pcm_frame(dec.flac, frame);
  } else {
    dec.wav_pos = dec.wav.data_off + (uint32_t)(frame * dec.wav.block);
    ok = dec.wav_pos <= dec.wav.data_off + dec.wav.data_len;
  }
  dec.pcm_frames = dec.pcm_off = 0;
  return ok;
}

/* Opens song `s` at `ms` and decodes its first block (the format is known then). */
static bool dec_open(int s, uint32_t ms) {
  dec_close();
  memset(&dec, 0, sizeof(dec));
  const song_t* song = &lib.songs[s];
  dec.fmt = song->fmt;
  dec.dur_ms = song->dur_ms;
  dec.fh = bobo_sd_open(S(song->path));
  if (dec.fh <= 0) {
    dec.fh = 0;
    return false;
  }
  dec.size = (uint32_t)bobo_sd_size(dec.fh);
  decOpen = true;
  bool ok = false;
  if (dec.fmt == FMT_MP3) {
    dec.in = (uint8_t*)malloc(MP3_IN_BYTES);
    if (dec.in && mp3_probe(dec.fh, dec.size, &dec.mi)) {
      dec.rate = dec.mi.rate;
      dec.channels = dec.mi.channels;
      mp3dec_init(&dec.mp3);
      dec.in_file = dec.mi.audio_start;
      if (ms) mp3_seek(ms);
      ok = true;
    }
  } else if (dec.fmt == FMT_FLAC) {
    dec.pos = 0;
    bobo_sd_seek(dec.fh, 0);
    dec.flac = drflac_open(flac_read, flac_seek, flac_tell, &dec, NULL);
    if (dec.flac && dec.flac->channels >= 1 && dec.flac->channels <= 8) {
      dec.rate = dec.flac->sampleRate;
      dec.channels = dec.flac->channels;
      ok = !ms || dec_seek(ms);
    }
  } else if (dec.fmt == FMT_WAV) {
    dec.raw = (uint8_t*)malloc(9216);
    if (dec.raw && wav_probe(dec.fh, dec.size, &dec.wav, NULL)) {
      dec.rate = dec.wav.rate;
      dec.channels = dec.wav.channels;
      dec.wav_pos = dec.wav.data_off;
      ok = !ms || dec_seek(ms);
    }
  }
  if (ok) ok = dec_fill();
  if (!ok) {
    bobo_log("open failed: %s", S(song->path));
    dec_close();
  }
  return ok;
}

/* ---- queue -------------------------------------------------------------------------------- */

int context_songs(int ctx, int idx, const uint16_t** out) {
  *out = NULL;
  if (!lib.nsongs) return 0;
  switch (ctx) {
    case CTX_ALBUM:
      if (idx < 0 || idx >= lib.nalbums) break;
      *out = lib.album_songs + lib.albums[idx].first;
      return lib.albums[idx].count;
    case CTX_ARTIST:
      if (idx < 0 || idx >= lib.nartists) break;
      *out = lib.artist_songs + lib.artists[idx].first;
      return lib.artists[idx].count;
    case CTX_FOLDER:
      if (idx < 0 || idx >= lib.nfolders) break;
      *out = lib.folder_songs + lib.folders[idx].first;
      return lib.folders[idx].count;
    default:
      break;
  }
  *out = lib.by_title;
  return lib.nsongs;
}

static void shuffle_from(int from) {
  for (int i = player.qlen - 1; i > from; --i) {
    const int j = from + (int)(rand32() % (uint32_t)(i - from + 1));
    const uint16_t t = player.queue[i];
    player.queue[i] = player.queue[j];
    player.queue[j] = t;
  }
}

static bool set_queue(const uint16_t* list, int n) {
  uint16_t* q = (uint16_t*)malloc((size_t)(n ? n : 1) * sizeof(uint16_t));
  uint16_t* b = (uint16_t*)malloc((size_t)(n ? n : 1) * sizeof(uint16_t));
  if (!q || !b) {
    free(q);
    free(b);
    return false;
  }
  memcpy(q, list, (size_t)n * sizeof(uint16_t));
  memcpy(b, list, (size_t)n * sizeof(uint16_t));
  free(player.queue);
  free(baseList);
  player.queue = q;
  baseList = b;
  player.qlen = n;
  return true;
}

static void set_awake(bool on) { bobo_keep_awake(on); }

/* Drops what is queued and starts queue entry `q` at `ms`. */
static bool hard_switch(int q, uint32_t ms, bool play) {
  pendingQ = -1;
  drainForFormat = false;
  queueEnded = false;
  for (int tries = 0; tries < player.qlen; ++tries, q = (q + 1) % player.qlen) {
    const int s = player.queue[q];
    if (!dec_open(s, ms)) {
      ms = 0;
      continue;
    }
    if (audioOpen) bobo_audio_flush();
    if (!audioOpen || dec.rate != audioRate || dec.channels != audioCh) {
      const int rc = bobo_audio_open(dec.rate, dec.channels);
      if (rc != BOBO_AUDIO_OK) {
        player.error = rc;
        bobo_log("audio open failed: %d", rc);
        dec_close();
        player.playing = false;
        set_awake(false);
        return false;
      }
      audioOpen = true;
      audioRate = dec.rate;
      audioCh = dec.channels;
      bobo_audio_set_volume(player.volume);
      bobo_audio_flush();
    }
    player.error = 0;
    decQ = q;
    player.qpos = q;
    player.cur = s;
    written = 0;
    trackStartPlayed = 0;
    trackStartMs = ms;
    pausedMs = ms;
    if (bobo_audio_pause(!play) != BOBO_AUDIO_OK) {
      /* The voice chat still holds the speaker. */
      player.error = BOBO_AUDIO_ERR_BUSY;
      play = false;
    }
    player.playing = play;
    player.interrupted = !play && bobo_audio_state() == BOBO_AUDIO_INTERRUPTED;
    set_awake(play);
    return true;
  }
  player.error = -100;
  player.playing = false;
  set_awake(false);
  return false;
}

static int next_index(int q, bool user) {
  if (!user && player.repeat == REPEAT_ONE) return q;
  if (q + 1 < player.qlen) return q + 1;
  return player.repeat == REPEAT_OFF && !user ? -1 : 0;
}

void player_init(void) {
  memset(&player, 0, sizeof(player));
  player.cur = -1;
  player.volume = 70;
  player.repeat = REPEAT_ALL;
}

void player_play_list(int ctx, int ctx_index, const uint16_t* list, int n, int start, bool shuffle) {
  if (n <= 0 || !set_queue(list, n)) return;
  player.ctx = ctx;
  player.ctx_index = ctx_index;
  player.shuffle = shuffle;
  int q = start < 0 || start >= n ? 0 : start;
  if (shuffle) {
    if (start < 0) q = (int)(rand32() % (uint32_t)n);
    const uint16_t t = player.queue[0];
    player.queue[0] = player.queue[q];
    player.queue[q] = t;
    shuffle_from(1);
    q = 0;
  }
  hard_switch(q, 0, true);
}

void player_set_shuffle(bool on) {
  if (on == player.shuffle || player.qlen <= 0) {
    player.shuffle = on;
    return;
  }
  player.shuffle = on;
  const int cur = player.cur;
  if (on) {
    memcpy(player.queue, baseList, (size_t)player.qlen * sizeof(uint16_t));
    for (int i = 0; i < player.qlen; ++i)
      if (player.queue[i] == cur) {
        player.queue[i] = player.queue[0];
        player.queue[0] = (uint16_t)cur;
        break;
      }
    shuffle_from(1);
    player.qpos = 0;
  } else {
    memcpy(player.queue, baseList, (size_t)player.qlen * sizeof(uint16_t));
    for (int i = 0; i < player.qlen; ++i)
      if (player.queue[i] == cur) player.qpos = i;
  }
  /* The song queued behind the current one follows the old order: redo it. */
  if (pendingQ >= 0 || drainForFormat) {
    const uint32_t pos = player_position_ms();
    hard_switch(player.qpos, pos, player.playing);
  } else {
    decQ = player.qpos;
  }
}

void player_cycle_repeat(void) { player.repeat = (player.repeat + 1) % 3; }

void player_set_volume(int percent) {
  player.volume = percent < 0 ? 0 : percent > 100 ? 100 : percent;
  bobo_audio_set_volume(player.volume);
}

uint32_t player_duration_ms(void) { return player.cur >= 0 ? lib.songs[player.cur].dur_ms : 0; }

uint32_t player_position_ms(void) {
  if (player.cur < 0) return 0;
  if (!audioOpen || !decOpen || !player.playing) return clamp_ms(pausedMs, player_duration_ms());
  uint32_t played = bobo_audio_played();
  if (played < trackStartPlayed) played = trackStartPlayed;
  const uint32_t ms = trackStartMs + muldiv(played - trackStartPlayed, 1000, audioRate);
  return clamp_ms(ms, player_duration_ms());
}

int player_next_song(void) {
  if (player.qlen <= 0 || player.cur < 0) return -1;
  const int q = next_index(player.qpos, false);
  return q < 0 ? -1 : player.queue[q];
}

void player_pause(void) {
  if (!player.playing) return;
  pausedMs = player_position_ms();
  if (audioOpen) bobo_audio_pause(true);
  player.playing = false;
  set_awake(false);
  player_save();
}

void player_resume(void) {
  if (player.playing || player.cur < 0 || player.qlen <= 0) return;
  player.resume_after_interrupt = false;
  if (!decOpen || !audioOpen) {
    hard_switch(player.qpos, pausedMs, true);
    return;
  }
  /* After an interruption this restarts the speaker (BUSY while the chat runs). */
  const int rc = bobo_audio_pause(false);
  if (rc != BOBO_AUDIO_OK) {
    player.error = rc;
    return;
  }
  player.interrupted = false;
  player.error = 0;
  /* The host put back what was queued but not heard: the position goes on from the pause. */
  trackStartMs = pausedMs;
  trackStartPlayed = bobo_audio_played();
  player.playing = true;
  set_awake(true);
}

void player_toggle(void) {
  if (player.playing)
    player_pause();
  else
    player_resume();
}

void player_next(void) {
  if (player.qlen <= 0) return;
  const int q = next_index(player.qpos, true);
  hard_switch(q < 0 ? 0 : q, 0, true);
}

void player_prev(void) {
  if (player.qlen <= 0) return;
  if (player_position_ms() > 3000) {
    player_seek(0);
    return;
  }
  int q = player.qpos - 1;
  if (q < 0) q = player.repeat == REPEAT_ALL ? player.qlen - 1 : 0;
  hard_switch(q, 0, true);
}

void player_seek(uint32_t ms) {
  if (player.cur < 0) return;
  const uint32_t dur = player_duration_ms();
  if (dur && ms >= dur) ms = dur > 1000 ? dur - 1000 : 0;
  hard_switch(player.qpos, ms, player.playing);
  if (!player.playing) pausedMs = ms;
}

void player_play_queue_index(int q) {
  if (q >= 0 && q < player.qlen) hard_switch(q, 0, true);
}

/* ---- rescans: the current song keeps playing while the library is rebuilt --------- */

static bool scanning, scanSwitched, scanDecEnded;
static char scanCur[256], scanPending[256], scanDec[256], scanCtxName[256];
static int scanCtx;
static uint32_t scanAlbumKey;

static void path_of_queue(int q, char* out) {
  out[0] = '\0';
  if (q >= 0 && q < player.qlen) utf8_copy(out, 256, S(lib.songs[player.queue[q]].path), 255);
}

void player_scan_begin(void) {
  scanSwitched = scanDecEnded = false;
  scanCur[0] = '\0';
  if (player.cur >= 0) utf8_copy(scanCur, sizeof(scanCur), S(lib.songs[player.cur].path), 255);
  path_of_queue(pendingQ, scanPending);
  path_of_queue(decOpen ? decQ : -1, scanDec);
  scanCtx = player.ctx;
  scanAlbumKey = 0;
  scanCtxName[0] = '\0';
  if (scanCtx == CTX_ALBUM && player.ctx_index < lib.nalbums) scanAlbumKey = lib.albums[player.ctx_index].key;
  if (scanCtx == CTX_ARTIST && player.ctx_index < lib.nartists)
    utf8_copy(scanCtxName, sizeof(scanCtxName), S(lib.artists[player.ctx_index].name), 255);
  if (scanCtx == CTX_FOLDER && player.ctx_index < lib.nfolders)
    utf8_copy(scanCtxName, sizeof(scanCtxName), S(lib.folders[player.ctx_index].path), 255);
  scanning = true;
}

static int queue_find(const char* path) {
  if (!path[0]) return -1;
  for (int q = 0; q < player.qlen; ++q)
    if (!strcmp(S(lib.songs[player.queue[q]].path), path)) return q;
  return -1;
}

void player_scan_end(void) {
  scanning = false;
  const char* curPath = scanSwitched ? scanPending : scanCur;
  if (!curPath[0]) return;
  int idx = 0, ctx = scanCtx;
  if (ctx == CTX_ALBUM) idx = album_of_key(scanAlbumKey);
  if (ctx == CTX_ARTIST) idx = artist_named(scanCtxName);
  if (ctx == CTX_FOLDER) idx = folder_at(scanCtxName);
  if (idx < 0) ctx = CTX_ALL, idx = 0;
  const uint16_t* list;
  const int n = context_songs(ctx, idx, &list);
  const int s = song_at_path(curPath);
  if (n <= 0 || s < 0 || !set_queue(list, n)) {
    /* The song is gone: stop. */
    dec_close();
    if (audioOpen) bobo_audio_flush();
    player.playing = false;
    player.cur = -1;
    player.qlen = 0;
    pendingQ = -1;
    set_awake(false);
    return;
  }
  player.ctx = ctx;
  player.ctx_index = idx;
  int q = queue_find(curPath);
  if (q < 0) q = 0;
  if (player.shuffle) {
    const uint16_t t = player.queue[0];
    player.queue[0] = player.queue[q];
    player.queue[q] = t;
    shuffle_from(1);
    q = 0;
  }
  player.qpos = q;
  player.cur = player.queue[q];
  if (pendingQ >= 0 && !scanSwitched) pendingQ = queue_find(scanPending);
  if (scanSwitched) pendingQ = -1;
  const int dq = queue_find(scanDec);
  decQ = dq >= 0 ? dq : q;
}

/* The decoder finished its song: queue the next one behind it, or note the end. */
static void decoder_ended(void) {
  if (scanning) {
    /* Song indices are being rebuilt: the next song opens after the scan. */
    dec_close();
    scanDecEnded = true;
    return;
  }
  const int q = next_index(decQ, false);
  dec_close();
  if (q < 0) {
    queueEnded = true;
    return;
  }
  const int s = player.queue[q];
  if (!dec_open(s, 0)) {
    /* Unplayable: try the one after it next time round. */
    decQ = q;
    if (q == player.qpos) queueEnded = true;
    return;
  }
  if (dec.rate == audioRate && dec.channels == audioCh) {
    pendingQ = q;
    pendingAt = written;
    decQ = q;
  } else {
    pendingQ = q;
    decQ = q;
    drainForFormat = true;
  }
}

bool player_pump(uint32_t budget_ms) {
  bool changed = false;
  if (!audioOpen || player.cur < 0) return false;
  /* Playback reached the next song queued behind the current one. */
  if (pendingQ >= 0 && !drainForFormat && bobo_audio_played() >= pendingAt) {
    player.qpos = pendingQ;
    player.cur = player.queue[pendingQ];
    trackStartPlayed = pendingAt;
    trackStartMs = 0;
    pendingQ = -1;
    if (scanning) scanSwitched = true;
    changed = true;
  }
  if (!player.playing) return changed;
  if (drainForFormat) {
    if (bobo_audio_buffered_ms() > 20) return changed;
    /* The buffer ran out: switch the speaker to the next song's format. */
    drainForFormat = false;
    const int q = pendingQ;
    pendingQ = -1;
    if (bobo_audio_open(dec.rate, dec.channels) == BOBO_AUDIO_OK) {
      audioRate = dec.rate;
      audioCh = dec.channels;
      bobo_audio_flush();
      written = 0;
      trackStartPlayed = 0;
      trackStartMs = 0;
      player.qpos = q;
      player.cur = player.queue[q];
      changed = true;
    } else {
      player.playing = false;
      set_awake(false);
      return true;
    }
  }
  if (queueEnded && !decOpen) {
    if (bobo_audio_buffered_ms() == 0) {
      /* The end of the list: back to its first song, paused. */
      queueEnded = false;
      player.playing = false;
      set_awake(false);
      bobo_audio_pause(true);
      player.qpos = 0;
      player.cur = player.queue[0];
      pausedMs = 0;
      decOpen = false;
      changed = true;
      player_save();
    }
    return changed;
  }
  const uint32_t t0 = bobo_millis();
  while (bobo_millis() - t0 < budget_ms) {
    if (!decOpen) {
      if (queueEnded || drainForFormat) break;
      decoder_ended();
      if (!decOpen) break;
      if (drainForFormat) break;
      continue;
    }
    if (dec.pcm_off >= dec.pcm_frames && !dec_fill()) {
      decoder_ended();
      continue;
    }
    const size_t space = bobo_audio_space();
    if (!space) break;
    size_t n = dec.pcm_frames - dec.pcm_off;
    if (n > space) n = space;
    const size_t w = bobo_audio_write(dec.pcm + dec.pcm_off * (size_t)dec.channels, n);
    dec.pcm_off += w;
    written += (uint32_t)w;
    if (w < n) break;
  }
  decodeMs += bobo_millis() - t0; /* decoding plus queueing, per pump: ms granularity averages out */
  if (decodedFrames && bobo_millis() - statsAt > 30000) {
    statsAt = bobo_millis();
    const uint32_t audioMs = muldiv(decodedFrames, 1000, dec.rate ? dec.rate : audioRate);
    bobo_log("decode %s %u Hz x%d: %u ms for %u ms of audio (%u%% CPU), buffered %u ms",
             dec.fmt == FMT_MP3 ? "mp3" : dec.fmt == FMT_FLAC ? "flac" : "wav", (unsigned)dec.rate, dec.channels,
             (unsigned)decodeMs, (unsigned)audioMs, (unsigned)(audioMs ? decodeMs * 100 / audioMs : 0),
             (unsigned)bobo_audio_buffered_ms());
    decodeMs = decodedFrames = 0;
  }
  return changed;
}

bool player_needs_data(void) {
  return player.playing && audioOpen && decOpen && !drainForFormat && bobo_audio_space() > 4096;
}

uint32_t player_buffered_ms(void) { return audioOpen ? bobo_audio_buffered_ms() : 0; }

void player_audio_event(int code) {
  if (code == BOBO_AUDIO_EV_INTERRUPTED) {
    if (player.playing) {
      pausedMs = player_position_ms();
      player.playing = false;
      player.resume_after_interrupt = true;
      set_awake(false);
    }
    player.interrupted = true;
  } else if (code == BOBO_AUDIO_EV_AVAILABLE) {
    /* Playing when the chat started: carry on, like a phone does. Paused
     * anyway: the next play restarts the speaker. */
    if (player.resume_after_interrupt)
      player_resume();
    else
      player.interrupted = false;
  }
}

/* ---- resume state ----------------------------------------------------------------------------- */

typedef struct {
  uint32_t magic, pos_ms;
  int16_t volume;
  uint8_t shuffle, repeat, ctx, reserved[3];
  uint32_t album_key;
  char song[256];
  char ctx_name[256];
} resume_t;

void player_save(void) {
  static resume_t r;
  memset(&r, 0, sizeof(r));
  r.magic = RESUME_MAGIC;
  r.pos_ms = player_position_ms();
  r.volume = (int16_t)player.volume;
  r.shuffle = player.shuffle;
  r.repeat = (uint8_t)player.repeat;
  r.ctx = (uint8_t)player.ctx;
  if (player.cur >= 0) utf8_copy(r.song, sizeof(r.song), S(lib.songs[player.cur].path), 255);
  if (player.ctx == CTX_ALBUM && player.ctx_index < lib.nalbums) r.album_key = lib.albums[player.ctx_index].key;
  if (player.ctx == CTX_ARTIST && player.ctx_index < lib.nartists)
    utf8_copy(r.ctx_name, sizeof(r.ctx_name), S(lib.artists[player.ctx_index].name), 255);
  if (player.ctx == CTX_FOLDER && player.ctx_index < lib.nfolders)
    utf8_copy(r.ctx_name, sizeof(r.ctx_name), S(lib.folders[player.ctx_index].path), 255);
  bobo_file_write(RESUME_FILE, &r, sizeof(r));
}

void player_restore(void) {
  static resume_t r;
  if (bobo_file_read(RESUME_FILE, &r, sizeof(r)) != (int)sizeof(r) || r.magic != RESUME_MAGIC) return;
  player.volume = r.volume >= 0 && r.volume <= 100 ? r.volume : 70;
  player.repeat = r.repeat <= REPEAT_ONE ? r.repeat : REPEAT_ALL;
  r.song[255] = r.ctx_name[255] = '\0';
  const int s = song_at_path(r.song);
  if (s < 0) return;
  int ctx = r.ctx, idx = 0;
  if (ctx == CTX_ALBUM) idx = album_of_key(r.album_key);
  if (ctx == CTX_ARTIST) idx = artist_named(r.ctx_name);
  if (ctx == CTX_FOLDER) idx = folder_at(r.ctx_name);
  if (idx < 0) ctx = CTX_ALL, idx = 0;
  const uint16_t* list;
  const int n = context_songs(ctx, idx, &list);
  if (n <= 0 || !set_queue(list, n)) return;
  player.ctx = ctx;
  player.ctx_index = idx;
  player.shuffle = r.shuffle;
  int q = 0;
  for (int i = 0; i < n; ++i)
    if (player.queue[i] == s) q = i;
  if (player.shuffle) {
    const uint16_t t = player.queue[0];
    player.queue[0] = player.queue[q];
    player.queue[q] = t;
    shuffle_from(1);
    q = 0;
  }
  player.qpos = q;
  player.cur = s;
  pausedMs = clamp_ms(r.pos_ms, lib.songs[s].dur_ms);
  player.playing = false;
}

void player_shutdown(void) {
  if (player.cur >= 0) player_save();
  dec_close();
  if (audioOpen) bobo_audio_close();
  audioOpen = false;
  set_awake(false);
}
