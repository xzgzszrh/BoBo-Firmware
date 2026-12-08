/*
 * BoBo app host API, level 8 (backward compatible with levels 1 to 7).
 *
 * An ELF app is a position-independent shared object (see app-sdk/build.py)
 * whose entry point is
 *
 *     int app_main(int argc, char *argv[]);   // argv[0] = app id, argv[1] = app folder
 *
 * API 8: when the system opens the app with a book (it is the reading engine
 * of that format) or from a 最近阅读 entry it put on the home page, argc is 4:
 * argv[2] = the book's TF card path ("" for a home entry), argv[3] = the ref
 * the app last stored for it ("" when none). Otherwise argc is 2.
 *
 * The firmware loads it into PSRAM when the user opens the app and runs
 * app_main on its own task while the app owns the screen. Returning from
 * app_main closes the app. Only the functions below (and the libc subset and
 * compiler helpers at the end) can be called. app-sdk/host_symbols.json lists
 * every one with the API level that added it; app-sdk/build.py links against
 * that list, so anything else fails the build with "undefined reference".
 *
 * Coordinates are logical screen pixels, origin top-left, portrait.
 */
#pragma once

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BOBO_APP_API 8

/* ---- Screen ---------------------------------------------------------------
 * Drawing goes to the framebuffer; nothing shows until bobo_refresh().
 * Between the first draw call and bobo_refresh() the app holds the display:
 * keep that span short and do network or file work outside it.
 *
 * x, y, w, h: a box's top-left corner, width and height. black: true draws
 * ink, false paper (white). line_width: a stroke's thickness in pixels.
 * font: BOBO_FONT_*. The boards differ in size: read it, never assume it. */

enum { BOBO_FONT_SMALL = 0, BOBO_FONT_BODY = 1, BOBO_FONT_TITLE = 2 };
enum { BOBO_REFRESH_FAST = 0, BOBO_REFRESH_HALF = 1, BOBO_REFRESH_FULL = 2 };

int bobo_screen_width(void);
int bobo_screen_height(void);
/* Turns the whole framebuffer white (usually a frame's first call). */
void bobo_clear(void);
void bobo_fill_rect(int x, int y, int w, int h, bool black);
/* The outline stays inside the box: line_width pixels inward from its edge. */
void bobo_draw_rect(int x, int y, int w, int h, int line_width, bool black);
/* radius: the corners' radius in pixels; h / 2 makes a pill, and a square
 * box with radius w / 2 a disc. */
void bobo_fill_round_rect(int x, int y, int w, int h, int radius, bool black);
/* The outline stays inside the box, as with bobo_draw_rect. */
void bobo_draw_round_rect(int x, int y, int w, int h, int line_width, int radius, bool black);
/* From (x1, y1) to (x2, y2), both ends drawn. Each pixel of line_width past
 * the first repeats the line one pixel lower. */
void bobo_draw_line(int x1, int y1, int x2, int y2, int line_width, bool black);
/* 1 bit per pixel, rows MSB-first, (w + 7) / 8 bytes per row, bit 0 = ink. */
void bobo_draw_bitmap(const uint8_t* bits, int w, int h, int x, int y, bool black);
/* The ink box: the first glyph's left edge to the last one's right edge, so a
 * lone space is 0 wide. To lay text out piece by piece use bobo_text_advance
 * (API 5). */
int bobo_text_width(int font, const char* utf8, bool bold);
/* The font's line height in pixels. */
int bobo_line_height(int font);
/* y is the top of the text line. One line: the text is not wrapped (see
 * app-sdk/examples/notes for a wrapping loop). */
void bobo_draw_text(int font, int x, int y, const char* utf8, bool black, bool bold);
/* The system header band (status line, title, back arrow on touch boards);
 * returns the y where content below it starts. */
int bobo_draw_header(const char* title);
/* Ends the frame and shows it. mode: BOBO_REFRESH_FAST for taps and page
 * turns, HALF for the first screen and after BOBO_EV_REDRAW. FULL is left to
 * the system, which clears ghosting itself (app-sdk/docs/spec.md section 8). */
void bobo_refresh(int mode);

/* ---- Input ---------------------------------------------------------------- */

enum {
  BOBO_EV_NONE = 0,
  BOBO_EV_BUTTON = 1,   /* button: BOBO_BTN_* */
  BOBO_EV_TAP = 2,      /* x, y */
  BOBO_EV_LONG_TAP = 3, /* x, y */
  BOBO_EV_SWIPE = 4,    /* dx, dy: -1, 0 or 1 */
  BOBO_EV_REDRAW = 5,   /* the screen was covered (keyboard, popup): draw it again */
  BOBO_EV_EXIT = 6,     /* the system closes the app: return from app_main */
  BOBO_EV_AUDIO = 7,    /* API 4, button: BOBO_AUDIO_EV_* (bobo_audio_open) */
  BOBO_EV_KEY = 8,      /* API 8, a claimed key: button = BOBO_BTN_*, x = BOBO_GESTURE_* (bobo_buttons_claim) */
};
enum { BOBO_BTN_BACK = 1, BOBO_BTN_CONFIRM, BOBO_BTN_LEFT, BOBO_BTN_RIGHT, BOBO_BTN_UP, BOBO_BTN_DOWN };
/* API 8: only in BOBO_EV_KEY, for an app that claimed the page keys. */
enum { BOBO_BTN_PAGE_BACK = 7, BOBO_BTN_PAGE_FORWARD = 8 };

typedef struct {
  int type;
  int button;
  int x, y;
  int dx, dy;
} bobo_event_t;

/* Waits for the next event; false on timeout (timeout_ms 0 = poll). ev gets
 * the type and the fields listed above. At most 16 events wait in the queue;
 * more are dropped. */
bool bobo_wait_event(bobo_event_t* ev, uint32_t timeout_ms);

/* On-screen keyboard; false when cancelled (or when the system closes the
 * app). title: the caption; initial: the text to start from (NULL = empty);
 * out gets the UTF-8 result, NUL terminated and cut at a character boundary
 * to fit out_size; password: a password field. Ends the current frame. */
bool bobo_keyboard(const char* title, const char* initial, char* out, size_t out_size, bool password);

/* ---- App storage ------------------------------------------------------------
 * The state store is the one mcp.json templates read ({{state.key}}): a
 * sign-in screen stores its token here and the app's AI tools can use it
 * without the app running. Files are relative to the app's folder.
 *
 * bobo_state_get copies the value into out (NUL terminated, cut at a
 * character boundary to fit out_size) and returns the whole value's length.
 * File names: [A-Za-z0-9._-/], at most 96 bytes, no "..", not app.json,
 * mcp.json, app.elf or state.json (they have their own APIs).
 * bobo_file_read reads from the start of the file; bobo_file_write replaces
 * the whole file. */

int bobo_state_get(const char* key, char* out, size_t out_size); /* length, or -1 when unset */
bool bobo_state_set(const char* key, const char* value);         /* "" removes the key */
int bobo_file_read(const char* name, void* buf, size_t size);    /* bytes read, or -1 */
bool bobo_file_write(const char* name, const void* data, size_t size);
/* Drop the cached tool list of the app's remote MCP server (after sign-in). */
void bobo_mcp_refresh(void);

/* ---- Network ---------------------------------------------------------------- */

typedef struct {
  const char* name;
  const char* value;
} bobo_header_t;

/* True once Wi-Fi is connected. The radio runs on demand: this brings it up when
 * it is off (blocks up to 10 s) and the app keeps it until it exits. */
bool bobo_wifi_connected(void);
/* HTTPS GET or POST. Up to out_cap - 1 response bytes go to out (NUL
 * terminated); *out_len gets their count. Returns the HTTP status, or -1.
 * method: "GET" or "POST"; url: https:// only; headers: header_count extra
 * request headers (NULL, 0 for none); body, body_len: the request body (NULL,
 * 0 for none). The app task waits for the answer (20 s timeout): call it
 * outside a drawing frame. Response headers are not returned. */
int bobo_http(const char* method, const char* url, const bobo_header_t* headers, size_t header_count, const char* body,
              size_t body_len, char* out, size_t out_cap, size_t* out_len);

/* ---- API 2: local OAuth inbox -----------------------------------------------
 * An app importing these symbols must declare "api": 2 in app.json. Firmware
 * with API 1 rejects that manifest; existing API 1 apps keep working on API 2.
 * Calls belong to the app task, outside a drawing frame. */

enum {
  BOBO_CAP_HTTP_LOG_PRIVACY = 1u << 0,
  BOBO_CAP_MCP_LOG_PRIVACY = 1u << 1,
  BOBO_CAP_AUTH_INBOX = 1u << 2,
  BOBO_CAP_RANDOM_BYTES = 1u << 3,
  BOBO_CAP_CLOUD_CALLS = 1u << 4, /* API 3: bobo_cloud_call_* */
  BOBO_CAP_SD_READ = 1u << 5,     /* API 4: bobo_sd_* */
  BOBO_CAP_AUDIO = 1u << 6,       /* API 4: bobo_audio_* (the board has a speaker) */
  BOBO_CAP_IMAGE = 1u << 7,       /* API 4: bobo_image_* */
  BOBO_CAP_KEEP_AWAKE = 1u << 8,  /* API 4: bobo_keep_awake, bobo_draw_status_bar */
};
/* BOBO_CAP_* bits: what this firmware and board offer right now. */
uint32_t bobo_capabilities(void);

#define BOBO_AUTH_CODE_MAX 1023

enum {
  BOBO_AUTH_ERR_INVALID = -1,
  BOBO_AUTH_ERR_NETWORK = -2,
  BOBO_AUTH_ERR_BUSY = -3,
  BOBO_AUTH_ERR_CONFLICT = -4,
  BOBO_AUTH_ERR_EXPIRED = -5,
  BOBO_AUTH_ERR_DENIED = -6,
  BOBO_AUTH_ERR_BUFFER = -7,
  BOBO_AUTH_ERR_INTERNAL = -8,
};

/* Opens a ten-minute, app-owned inbox at http://homeassistant.local:8123.
 * Requires connected STA Wi-Fi; does not change the permanent DHCP hostname.
 * expected_state is 16..128 URL-safe ASCII bytes. Existing mDNS ownership or
 * a discovered homeassistant name collision prevents automatic reception.
 * Writes the exact redirect URI (no trailing slash) or fails without truncating.
 * Returns a positive handle or a BOBO_AUTH_ERR_* value. Never logs callbacks. */
int bobo_auth_inbox_open(const char* expected_state, char* redirect_uri, size_t redirect_cap);
/* Pump at roughly 100 ms intervals. Bounded nonblocking socket work; 0 means
 * waiting, >0 is the NUL-terminated authorization code's byte count. A success
 * consumes the code once. Wrong state / malformed requests do not consume it.
 * BUFFER leaves a received code available for a larger buffer. Other terminal
 * errors close the session. IP changes, loss of Wi-Fi and timeout invalidate it.
 * Expiry/connection checks run on poll, not a dedicated background task; if the
 * app stops polling, resource cleanup waits for its next call or app exit. */
int bobo_auth_inbox_poll(int handle, char* code, size_t code_cap);
/* Idempotent for a closed handle. App exit also closes sockets/mDNS and wipes
 * pending state and codes, including when an app forgets to call close. */
void bobo_auth_inbox_close(int handle);

/* Hardware entropy while STA Wi-Fi is connected; 1..64 bytes. On an offline
 * failure a valid output buffer is zeroed. No timing-based fallback. */
bool bobo_random_bytes(void* out, size_t size);

/* ---- API 3: the app's tools in BoBo Cloud -------------------------------------
 * An app importing these symbols must declare "api": 3. The tools of the
 * app's mcp.json run in BoBo Cloud with the settings and sign-in the user
 * entered on the BoBo website (the same calls ui.json screens make; not
 * billed). The host adds the "<prefix>_" of the app's mcp.json, so an app
 * reaches only its own tools. The request runs on a host task: the app task
 * keeps handling events (and BOBO_EV_EXIT) while it waits. One call at a time. */

enum {
  BOBO_CLOUD_PENDING = 0,
  BOBO_CLOUD_DONE = 1,
  BOBO_CLOUD_ERR_INVALID = -1,    /* bad arguments, unknown handle, no mcp.json */
  BOBO_CLOUD_ERR_BUSY = -2,       /* another call is still running */
  BOBO_CLOUD_ERR_NETWORK = -3,    /* no Wi-Fi, transport or server failure */
  BOBO_CLOUD_ERR_NOT_SET_UP = -4, /* app not added / not set up on the website, or no BoBo account */
  BOBO_CLOUD_ERR_AUTH = -5,       /* the app's sign-in expired: authorize again on the website */
  BOBO_CLOUD_ERR_RATE = -6,       /* too many calls (60 per minute) */
  BOBO_CLOUD_ERR_TOOL = -7,       /* the tool reported an error; out holds its message */
  BOBO_CLOUD_ERR_BUFFER = -8,     /* out too small; *out_len holds the size needed, poll again */
};

/* tool: name without the prefix ("query-meals"); args_json: a JSON object
 * ("{}" when NULL); select_json: NULL or a JSON array of dot paths the cloud
 * keeps (see docs/apps-platform.md). Returns a handle > 0 or BOBO_CLOUD_ERR_*. */
int bobo_cloud_call_start(const char* tool, const char* args_json, const char* select_json);
/* BOBO_CLOUD_PENDING while running. BOBO_CLOUD_DONE: out holds the tool's
 * result text (usually JSON, NUL terminated, *out_len its length) and the
 * handle is finished. Errors finish the handle too, except BUFFER. */
int bobo_cloud_call_poll(int handle, char* out, size_t out_size, size_t* out_len);
/* Drops the call; a request already sent finishes on the host. */
void bobo_cloud_call_cancel(int handle);

/* ---- API 4: TF card (read-only) ------------------------------------------------
 * An app importing any API 4 symbol must declare "api": 4. Paths are absolute
 * UTF-8 card paths ("/Music/a.mp3"), at most 255 bytes, without "." or ".."
 * parts or backslashes. /.bobo (system and app data) is not reachable and
 * the root listing hides it. Nothing here writes: the app's own folder stays
 * writable through bobo_file_write. At most 8 files and 4 folders are open at
 * a time; whatever is still open is closed when the app exits. */

#define BOBO_SD_NAME_MAX 256

typedef struct {
  uint32_t size; /* bytes (0 for folders) */
  bool is_dir;
  char name[BOBO_SD_NAME_MAX]; /* UTF-8, no path; longer names are skipped */
} bobo_sd_entry_t;

int bobo_sd_open(const char* path);                   /* handle > 0, or -1 */
int bobo_sd_read(int handle, void* buf, size_t size); /* bytes read (0 at the end), or -1 */
bool bobo_sd_seek(int handle, uint32_t offset);       /* from the start; false past the end */
int32_t bobo_sd_size(int handle);                     /* file size, or -1 */
void bobo_sd_close(int handle);
int bobo_sd_dir_open(const char* path); /* handle > 0, or -1 */
/* The next entry, in card order; false after the last one. */
bool bobo_sd_dir_next(int handle, bobo_sd_entry_t* entry);
void bobo_sd_dir_close(int handle);

/* ---- API 4: audio output --------------------------------------------------------
 * Interleaved 16-bit PCM at any rate from 8 to 192 kHz, 1..8 channels. The
 * host mixes it down to mono and resamples it to the speaker's rate (16 kHz
 * on the Metalio boards; a Bluetooth headset may run another rate, which the
 * host follows). Written audio waits in a host buffer of about 5 s (44.1 kHz)
 * that a host task plays out, so drawing, panel refreshes and file work on the
 * app task do not interrupt it as long as the app keeps the buffer topped up
 * (bobo_audio_space). Foreground only: closing the app closes the audio.
 * Another user of the speaker (the AI voice chat, a capsule recording) takes
 * it over: the host pauses, keeps the position and sends BOBO_EV_AUDIO with
 * BOBO_AUDIO_EV_INTERRUPTED, then BOBO_AUDIO_EV_AVAILABLE once it is free;
 * bobo_audio_pause(false) continues. All calls belong to the app task. */

enum {
  BOBO_AUDIO_OK = 0,
  BOBO_AUDIO_ERR_INVALID = -1,     /* bad format or arguments */
  BOBO_AUDIO_ERR_UNSUPPORTED = -2, /* no speaker on this board */
  BOBO_AUDIO_ERR_BUSY = -3,        /* the voice chat or a recording holds the speaker */
  BOBO_AUDIO_ERR_NOMEM = -4,
  BOBO_AUDIO_ERR_DEVICE = -5, /* the audio module did not start */
};
enum { BOBO_AUDIO_EV_INTERRUPTED = 1, BOBO_AUDIO_EV_AVAILABLE = 2 };
enum { BOBO_AUDIO_CLOSED = 0, BOBO_AUDIO_PLAYING = 1, BOBO_AUDIO_PAUSED = 2, BOBO_AUDIO_INTERRUPTED = 3 };
enum { BOBO_AUDIO_ROUTE_SPEAKER = 0, BOBO_AUDIO_ROUTE_HEADSET = 1 };

/* Starts the speaker (the first call takes up to ~1 s while the audio module
 * wakes) or, when already open, changes the input format: a new sample rate
 * drops what is queued. Starts playing (not paused). BOBO_AUDIO_OK or an error. */
int bobo_audio_open(uint32_t sample_rate, int channels);
/* Queues up to `frames` frames; returns how many fit (0 when the buffer is full). */
size_t bobo_audio_write(const int16_t* pcm, size_t frames);
/* Frames bobo_audio_write accepts right now. */
size_t bobo_audio_space(void);
/* Input frames heard since open, the last flush or a format change: the
 * playback position is where the app started writing plus this. */
uint32_t bobo_audio_played(void);
/* Written audio not heard yet (host buffer plus the speaker's queue). */
uint32_t bobo_audio_buffered_ms(void);
/* Pause stops the sound within ~0.1 s and keeps what is queued; resuming
 * after an interruption restarts the speaker (BOBO_AUDIO_ERR_BUSY while the
 * other user still holds it). */
int bobo_audio_pause(bool paused);
/* Drops everything queued (seek, another track); bobo_audio_played restarts at 0. */
void bobo_audio_flush(void);
/* Speaker volume while the app plays, 0..100 (the system volume is restored on close). */
void bobo_audio_set_volume(int percent);
int bobo_audio_state(void); /* BOBO_AUDIO_CLOSED / PLAYING / PAUSED / INTERRUPTED */
/* Where the sound goes: BOBO_AUDIO_ROUTE_*; `name` gets a headset's name ("" for the speaker). */
int bobo_audio_route(char* name, size_t size);
/* Stops the sound and lets the speaker go; the system volume comes back. */
void bobo_audio_close(void);

/* ---- API 4: images -----------------------------------------------------------
 * JPEG (baseline; progressive at reduced detail), PNG and BMP, decoded by the
 * firmware's cover converters and dithered to black and white (Atkinson), the
 * way the system draws book covers on its screens (or in 4 gray levels, see
 * BOBO_IMAGE_GRAY). `path` is a TF card path
 * ("/Music/cover.jpg", same rules as bobo_sd_open) or a file in the app's
 * folder ("art/a.bmp"). FIT keeps the whole image inside the box; FILL covers
 * the box and crops the overflow, centered. JPEG and PNG are scaled to the box
 * (up or down); a BMP is drawn at its own size, shrunk when it is larger.
 * Decoding a large JPEG takes 0.1..1 s: convert once with bobo_image_save
 * (outside a drawing frame) and draw the saved BMP, which is a fast blit. */

/* GRAY (or-ed in): bobo_image_save writes a 2-bit BMP (4 levels) instead of
 * 1-bit; bobo_image_draw of such a BMP shows it in the panel's gray levels.
 * The host adds a grayscale pass (the reader's image-page waveform, ~1 s)
 * to the refresh of a frame where the image is new, and to HALF/FULL
 * refreshes; FAST frames that leave it in place keep it gray. Use it for one
 * large picture per screen. In night mode, or on panels without grayscale,
 * it is dithered to black and white instead. */
enum { BOBO_IMAGE_FIT = 0, BOBO_IMAGE_FILL = 1, BOBO_IMAGE_GRAY = 2 };

/* Draws `path` into the box x, y, w, h. flags: BOBO_IMAGE_FIT or FILL (or-ed
 * with BOBO_IMAGE_GRAY for a 2-bit BMP). False when nothing was drawn: the
 * image cannot be read or decoded, or another screen covers the app.
 * bobo_image_draw_mem: the same for `size` bytes of an image in memory. */
bool bobo_image_draw(const char* path, int x, int y, int w, int h, int flags);
bool bobo_image_draw_mem(const void* data, size_t size, int x, int y, int w, int h, int flags);
/* Converts a JPEG or PNG into a 1-bit BMP that covers the box (FILL; draw it
 * with FILL to crop) or fits inside it (FIT), saved as `name` in the app's
 * folder (bobo_file_write rules). Returns false for other formats. With
 * length > 0 the image is the byte range [offset, offset + length) of `path`
 * (cover art embedded in a music file). */
bool bobo_image_save(const char* path, uint32_t offset, uint32_t length, const char* name, int w, int h, int flags);
/* bobo_image_save for `size` bytes of an image held in memory. */
bool bobo_image_save_mem(const void* data, size_t size, const char* name, int w, int h, int flags);

/* ---- API 4: system ------------------------------------------------------------- */

/* Holds off auto-sleep (and the CPU's idle slow-down) while on, e.g. during
 * playback. Released when the app exits. */
void bobo_keep_awake(bool on);
/* Draws only the system status line (clock, battery, Wi-Fi) for screens that
 * lay out their own title; returns the y below it. Taps above that y open
 * the control center. */
int bobo_draw_status_bar(void);

/* ---- System ------------------------------------------------------------------ */

/* Milliseconds since the device started (wraps after about 49 days). */
uint32_t bobo_millis(void);
/* Sleeps the app task for `ms` milliseconds. */
void bobo_delay(uint32_t ms);
/* One message of up to 1023 bytes (printf format). The serial log shows it as
 * "[APP] <id>: ..." (long messages continue on "<id>+" lines); the dev
 * protocol's log.subscribe (bobo.py logs) streams it whole. */
void bobo_log(const char* fmt, ...);
/* Battery charge in percent, 0..100. */
int bobo_battery_percent(void);

/* ---- API 5: time, text layout, files --------------------------------------------
 * An app importing any API 5 symbol must declare "api": 5 in app.json (older
 * firmware then declines to install it instead of failing to load it). */

/* Calendar time: Unix seconds (UTC), or 0 while the clock has never been set
 * (no network time yet and no clock that kept running). */
int64_t bobo_time(void);
/* The device's offset from UTC in seconds (its time zone setting, daylight
 * saving included). The local day number is (bobo_time() + bobo_tz_offset()) / 86400. */
int32_t bobo_tz_offset(void);
/* Where the next character after `utf8` would be drawn (the pen advance), for
 * laying text out piece by piece: unlike bobo_text_width, the advances of the
 * parts add up to the advance of the whole. */
int bobo_text_advance(int font, const char* utf8, bool bold);
/* Renames a file of the app folder (bobo_file_write's rules for both names),
 * replacing an existing `to`. FAT has no atomic replace: should power fail
 * between the two steps, `to` is gone and `from` still holds the new data.
 *
 * App data: files under user/ in the app folder survive app updates and
 * reinstalls, side-loaded or from the store (like the bobo_state_* store).
 * bobo_file_write creates missing folders; packages must not ship user/. */
bool bobo_file_rename(const char* from, const char* to);

/* ---- API 7 (app-sdk/docs/API7.md) ------------------------------------------------
 * An app importing any API 7 symbol must declare "api": 7. Light apps (Lua,
 * "runtime": "lua") get the same capabilities through the bobo.* table. */

/* 1 when the capability is usable here and now ("random.seed", "locale",
 * "time", "audio", "api7"; API 8: "api8", the permission names "buttons",
 * "reader.engine", "reading.stats", "home.books", "key.<name>" for a key this
 * board can lend, "book" when the app was opened with a book); 0 for unknown,
 * disabled or not granted. Ask again before each use instead of caching the answer. */
int bobo_has_capability(const char* cap);
/* 64 random bits from the hardware RNG mixed with timers. Works offline
 * (bobo_random_bytes needs Wi-Fi); for game seeds, not for cryptography. */
uint64_t bobo_random_seed(void);
/* The UI language: "zh_CN", "zh_TW" or "en" into out (NUL terminated);
 * returns the code's length. */
int bobo_locale(char* out, size_t size);

/* ---- API 8 (app-sdk/docs/API8.md) ------------------------------------------------
 * An app importing any API 8 symbol must declare "api": 8. Every call below
 * checks a permission the app declares in app.json "permissions" (granted on
 * install, the user can switch each one off in 应用信息): without it the call
 * returns BOBO_ERR_DENIED (or 0) and nothing happens. bobo_has_capability with
 * the permission name ("buttons", "reader.engine", "reading.stats",
 * "home.books") tells whether it is on right now. App task only. */

enum {
  BOBO_OK = 0,
  BOBO_ERR_UNAVAILABLE = -1, /* not on this board / not in this situation */
  BOBO_ERR_DENIED = -2,      /* permission not declared or switched off */
  BOBO_ERR_INVALID = -3,     /* bad arguments */
  BOBO_ERR_BUSY = -4,
  BOBO_ERR_IO = -5,
  BOBO_ERR_LIMIT = -6,
};

/* -- Keys ("buttons"). While the app is in front it can borrow some of the
 * system's keys; the host gives them back whenever another screen covers the
 * app and lends them again when it is back. Never lent: the power key, Back
 * (short = the app's own BOBO_BTN_BACK as before, 700 ms hold = home), Home,
 * the AI key's hold, the control center and home gestures. A borrowed key
 * arrives only as BOBO_EV_KEY (button = BOBO_BTN_*, x = one BOBO_GESTURE_*),
 * no longer as BOBO_EV_BUTTON. PAGE_BACK / PAGE_FORWARD are the up / down keys
 * named after the user's page-key setting (claim one pair or the other). */
enum {
  BOBO_KEY_UP = 1u << 0,
  BOBO_KEY_DOWN = 1u << 1,
  BOBO_KEY_LEFT = 1u << 2,
  BOBO_KEY_RIGHT = 1u << 3,
  BOBO_KEY_CONFIRM = 1u << 4,
  BOBO_KEY_PAGE_BACK = 1u << 5,
  BOBO_KEY_PAGE_FORWARD = 1u << 6,
};
enum { BOBO_GESTURE_SHORT = 1u << 0, BOBO_GESTURE_LONG = 1u << 1, BOBO_GESTURE_DOUBLE = 1u << 2 };
/* Or-ed into `keys`: the system's left-edge back swipe only from the leftmost
 * 5 % of the screen (it cannot be switched off). */
#define BOBO_CLAIM_NARROW_BACK_EDGE (1u << 31)

/* Borrows `keys` with `gestures` (a double needs ~350 ms before a short is
 * sure, so claim it only when used). Replaces the previous claim; 0, 0 gives
 * every key back. Returns the keys actually lent (a key whose requested
 * gestures are all reserved on this board is not), 0 when none or denied. */
uint32_t bobo_buttons_claim(uint32_t keys, uint32_t gestures);
/* BOBO_KEY_* this board can lend (whatever the permission says). */
uint32_t bobo_buttons_available(void);
/* BOBO_GESTURE_* this board can lend for one BOBO_KEY_* (0: not lendable). */
uint32_t bobo_buttons_gestures(uint32_t key);

/* -- Reading engine ("reader.engine" and a "reader" block in app.json). The
 * system starts the engine with argv[2] = the book; it reads it with
 * bobo_sd_* (API 4). Stores where the reader is: `ref` (<= 255 bytes, the
 * app's own position format) comes back as argv[3] next time; progress
 * 0..100, or -1 when unknown, shows on the home page. */
int bobo_book_position(const char* ref, int progress);

/* -- Reading time ("reading.stats"): counted in 阅读统计 like the system
 * reader's, only while the app is in front and has said its text is visible.
 * key: 1..64 bytes of A-Z a-z 0-9 . _ - : / (the app's own book id); title
 * <= 63 bytes UTF-8 (cut). begin() while a book is open finishes it first;
 * leaving the app finishes too. page(): a page turned (an activity event). */
int bobo_reading_begin(const char* key, const char* title);
int bobo_reading_page(void);
int bobo_reading_visible(bool visible);
int bobo_reading_finish(void);

/* -- Home page books ("home.books"): entries in the home page's 最近阅读. At
 * most 3 per app (a 4th drops the app's oldest). Tapping one starts the app
 * with argv[2] = "" and argv[3] = its ref. Removed with the app. */
typedef struct {
  const char* key;    /* required: 1..64 bytes, as for bobo_reading_begin */
  const char* title;  /* required: <= 120 bytes UTF-8 */
  const char* author; /* NULL or <= 80 bytes */
  const char* ref;    /* NULL or <= 255 bytes, passed back as argv[3] */
  const char* cover;  /* NULL or a 1-bit BMP in the app folder ("user/c1.bmp") */
  int progress;       /* 0..100, -1 unknown */
} bobo_home_book_t;
int bobo_home_book_put(const bobo_home_book_t* book); /* also moves it to the front */
int bobo_home_book_remove(const char* key);
int bobo_home_book_clear(void);

/* ---- libc subset ---------------------------------------------------------------
 * malloc, calloc, realloc, free (PSRAM first), memcpy, memmove, memset, memcmp,
 * strlen, strcmp, strncmp, strchr, strrchr, strstr, strcpy, strncpy, strcat,
 * snprintf, vsnprintf, atoi, strtol, strtoul, strtod, abs, qsort.
 * Declare them through the usual headers (<string.h>, <stdio.h>, <stdlib.h>).
 *
 * ---- API 6: compiler helpers ---------------------------------------------------
 * The compiler calls libgcc for double arithmetic, float/integer conversions,
 * 64-bit division, modulo and shifts and bit counting (__adddf3, __divdf3,
 * __udivdi3, __clzsi2, ... see host_symbols.json). The firmware exports them:
 * plain C arithmetic on double and int64_t works on both boards. An app whose
 * code needs one must declare "api": 6; build.py reports which symbol needs
 * which level. There is still no math library (sqrt, sin, pow, floor: write
 * them or ask for them). */

#ifdef __cplusplus
}
#endif
