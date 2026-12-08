#pragma once
// BoBo light-app (轻应用) runtime: Lua 5.5.1 behind the API 7 surface
// (app-sdk/docs/API7.md). Portable core: no Arduino / ESP-IDF / FreeRTOS
// types. The embedding supplies two thin interfaces:
//   System  memory, clock, entropy, files of the app's private data folder,
//           display commits, services, logging (one per board / simulator);
//   Canvas  drawing primitives and font metrics (src/apps/lua/LuaGfxCanvas
//           implements it on GfxRenderer for the firmware and the simulator).
// Every Vm method runs on one task; nothing here is thread-safe.

#include <stddef.h>
#include <stdint.h>

#include <string>

namespace bobolua {

constexpr int kApiLevel = 8;
constexpr size_t kMaxSourceBytes = 64 * 1024;
constexpr size_t kMaxValueBytes = 2048;
constexpr size_t kMaxKeys = 128;
constexpr size_t kMaxStoreBytes = 64 * 1024;
constexpr int kMaxTimers = 8;
constexpr int kMaxRegions = 64;

enum class Ink : uint8_t { Black, White, LightGray, DarkGray };
// Small / Body / Title: the system UI faces. Digits / DigitsLarge: the
// system's big numeral faces (only space 0-9 : . % / - + and U+00B7).
enum class Font : uint8_t { Small, Body, Title, Digits, DigitsLarge };
enum class Refresh : uint8_t { Fast, Half };

struct Rect {
  int x = 0, y = 0, w = 0, h = 0;
};

// Keys a light app can be sent (bit = 1 << Key).
enum class Key : uint8_t { Up, Down, Left, Right, Confirm, Back, Count };
const char* keyName(Key key);

struct ScreenInfo {
  int width = 0, height = 0;
  int scalePercent = 100;  // layout scale against the 480x800 reference (125 on the 4.7")
  int statusBarHeight = 0;  // system status line the app may leave free
  Rect safe;               // area the app may use (glass overlap excluded)
  bool touch = false;
  uint32_t keyMask = 0;  // 1 << Key the hardware actually delivers to apps
};

class Canvas {
 public:
  virtual ~Canvas() = default;
  virtual void info(ScreenInfo& out) = 0;
  virtual void clear() = 0;
  // Solid or dithered (LightGray / DarkGray: the system's ordered dithers).
  virtual void fill(int x, int y, int w, int h, Ink ink, int radius) = 0;
  virtual void frame(int x, int y, int w, int h, int lineWidth, Ink ink, int radius) = 0;
  virtual void line(int x1, int y1, int x2, int y2, int lineWidth, Ink ink) = 0;
  // Darkens what is drawn (every other pixel of every other row turns black)
  // without erasing it: the backdrop of a dialog.
  virtual void veil(int x, int y, int w, int h) = 0;
  // 1 bpp, rows MSB-first, (w + 7) / 8 bytes per row, bit 1 = ink; each bit
  // drawn as a scale x scale block.
  virtual void bitmap(const uint8_t* bits, int w, int h, int x, int y, Ink ink, int scale) = 0;
  virtual bool icon(const char* name, int x, int y, Ink ink) = 0;
  virtual int iconSize(const char* name) = 0;  // 0 = unknown icon
  // y is the top of the line; returns the pen advance.
  virtual int text(Font font, int x, int y, const char* utf8, Ink ink, bool bold) = 0;
  virtual int measure(Font font, const char* utf8, bool bold) = 0;
  virtual int lineHeight(Font font) = 0;
  // First code point no installed face (UI font or the SD system font behind
  // it) can draw; 0 when the whole string renders.
  virtual uint32_t missingGlyph(Font font, const char* utf8) = 0;
  // True when an SD system font backs the UI font (CJK beyond the built-in set).
  virtual bool systemFont() = 0;
};

// Owner-scoped service status (API7.md §2, S4-SERVICES §1).
enum Status : int {
  kOk = 0,
  kUnavailable = -1,
  kDenied = -2,
  kInvalid = -3,
  kBusy = -4,
  kIo = -5,
  kLimit = -6,
  kStale = -7,
};
const char* statusName(int status);

enum Permission : uint32_t {
  kPermReader = 1u << 0,         // "reader.open"
  kPermPlayback = 1u << 1,       // "playback"
  kPermButtons = 1u << 2,        // "buttons"
  kPermAlarm = 1u << 3,          // "alarm"
  kPermHaptic = 1u << 4,         // "haptic"
  kPermReaderEngine = 1u << 5,   // "reader.engine" (API 8)
  kPermReadingStats = 1u << 6,   // "reading.stats" (API 8)
  kPermHomeBooks = 1u << 7,      // "home.books" (API 8)
};

// API 8 keys an app can borrow (bobo.buttons.claim), as bits: the same numbers as bobo_app.h
// BOBO_KEY_*. Gestures: 1 short, 2 long, 4 double (BOBO_GESTURE_*).
enum ClaimKey : uint32_t {
  kClaimUp = 1u << 0,
  kClaimDown = 1u << 1,
  kClaimConfirm = 1u << 4,
  kClaimNarrowBackEdge = 1u << 31,
};
constexpr ClaimKey kLogicalKeys[] = {kClaimUp, kClaimDown, kClaimConfirm};
constexpr uint32_t kLogicalKeyMask = kClaimUp | kClaimDown | kClaimConfirm;
// "up" (previous page), "down" (next page), "confirm"; nullptr for anything else.
const char* claimKeyName(uint32_t key);
uint32_t claimKeyBit(const char* name);
// "reader.open" -> kPermReader ...; 0 for an unknown name.
uint32_t permissionBit(const char* name);

class System {
 public:
  virtual ~System() = default;
  // --- memory: the VM heap (PSRAM on the boards; never internal RAM) ---
  virtual void* heapRealloc(void* ptr, size_t bytes) = 0;
  virtual void heapFree(void* ptr) = 0;
  // --- display ---
  // Shows the drawing so far. rects (count may be 0 = whole screen) are hints:
  // the host may merge or grow them. Half asks for a ghost-clearing pass.
  virtual void commit(const Rect* rects, int count, Refresh mode) = 0;
  // The app asks for a full refresh; the host decides when (may batch).
  virtual void requestFullRefresh() = 0;
  // --- time, entropy, locale ---
  virtual uint32_t monotonicMs() = 0;
  // UTC seconds; false while the clock has never been set.
  virtual bool utcSeconds(int64_t& out) = 0;
  virtual int32_t tzOffsetSeconds() = 0;
  // Works offline (hardware RNG mixed with timers); not for cryptography.
  virtual uint64_t entropy64() = 0;
  virtual const char* locale() = 0;  // "zh_CN", "zh_TW" or "en"
  virtual void log(const char* line) = 0;
  // --- the app's private data folder (account-scoped by the host) ---
  // Missing: no such file (a fresh app). Error: present but unreadable, or
  // longer than cap. Buffers belong to the caller (the VM heap).
  enum class FileResult : uint8_t { Ok, Missing, Error };
  virtual FileResult readFile(const char* name, char* buf, size_t cap, size_t& len) = 0;
  // Durable before it returns true (temp file + replace).
  virtual bool writeFile(const char* name, const char* data, size_t len) = 0;
  // --- lifecycle ---
  virtual void requestExit() = 0;
  // Polled from the instruction hook: a long callback ends when it turns true.
  virtual bool exitRequested() = 0;
  // --- optional services; defaults report "unavailable" (API7.md §5) ---
  // "reader.open", "playback", "alarm", "haptic": the backend is there.
  virtual bool available(const char* /*service*/) { return false; }
  virtual int haptic(int /*ms*/) { return kUnavailable; }
  // reader.open: ref is a path relative to the app folder (own content).
  virtual int readerOpen(const char* /*ref*/, int& /*handle*/) { return kUnavailable; }
  virtual int playbackPlay(const char* const* /*refs*/, int /*count*/, int& /*handle*/) { return kUnavailable; }
  virtual int playbackControl(int /*handle*/, const char* /*op*/) { return kUnavailable; }
  // state: 0 stopped, 1 playing, 2 paused, 3 interrupted.
  virtual int playbackQuery(int /*handle*/, int& /*state*/, int& /*index*/, int& /*count*/) { return kUnavailable; }
  virtual int alarmSchedule(int64_t /*utc*/, const char* /*title*/, int& /*id*/) { return kUnavailable; }
  // The system keyboard ("input.text"): kOk when it will open; the answer comes
  // back as an Event::Type::Text (value 1 = accepted, text = the string).
  virtual int textInput(const char* /*title*/, const char* /*initial*/, int /*maxBytes*/) { return kUnavailable; }
  virtual int alarmCancel(int /*id*/) { return kUnavailable; }
  // --- API 8 (app-sdk/docs/API8.md); defaults report "unavailable" ---
  // Keys: granted = the ClaimKey bits lent (keys may carry kClaimNarrowBackEdge). kDenied
  // without the "buttons" permission. keys 0 gives every key back.
  virtual int buttonsClaim(uint32_t /*keys*/, uint32_t /*gestures*/, uint32_t& granted) {
    granted = 0;
    return kUnavailable;
  }
  virtual uint32_t buttonsAvailable() { return 0; }              // ClaimKey bits this board lends
  virtual uint32_t buttonsGestures(uint32_t /*key*/) { return 0; }  // gesture bits for one key
  // The book the app was opened with as reading engine (only that file; Lua has no card access).
  virtual int bookSize(int32_t& /*bytes*/) { return kUnavailable; }
  virtual int bookRead(uint32_t /*offset*/, char* /*buf*/, size_t /*len*/, size_t& /*got*/) { return kUnavailable; }
  virtual int bookPosition(const char* /*ref*/, int /*progress*/) { return kUnavailable; }
  // Reading time ("reading.stats").
  virtual int readingBegin(const char* /*key*/, const char* /*title*/) { return kUnavailable; }
  virtual int readingPage() { return kUnavailable; }
  virtual int readingVisible(bool /*visible*/) { return kUnavailable; }
  virtual int readingFinish() { return kUnavailable; }
  // Home-page books ("home.books").
  virtual int homePut(const char* /*key*/, const char* /*title*/, const char* /*author*/, const char* /*ref*/,
                      const char* /*cover*/, int /*progress*/) {
    return kUnavailable;
  }
  virtual int homeRemove(const char* /*key*/) { return kUnavailable; }
  virtual int homeClear() { return kUnavailable; }
};

struct Limits {
  size_t heapBytes = 1024 * 1024;
  uint32_t instructions = 5000000;       // per callback
  uint32_t startInstructions = 20000000;  // loading main.lua + start()
  uint32_t wallMs = 4000;                 // per callback, host calls included
};

struct Manifest {
  std::string id;
  uint32_t permissions = 0;
  std::string dataDir;  // shown to nobody; for logs only
  // API 8: how the system opened the app, passed to start(ctx): ctx.book = {path, ref} for a
  // book it opens as reading engine, ctx.open_ref for its home-page entry.
  std::string bookPath;
  std::string ref;
  bool fromHome = false;
  int api = 7;  // app.json "api"; legacy key discovery unless the app opts into API 8
};

struct Event {
  enum class Type : uint8_t {
    Key,       // key, longPress
    Tap,       // x, y (hit-tested against regions first)
    LongTap,   // x, y
    Swipe,     // dx, dy (-1, 0, 1), x, y = start
    Redraw,    // the screen was covered: draw everything again
    Resume,    // back in front after a cover / wake
    Suspend,   // something covers the app
    Alarm,     // id
    Reader,    // id = handle, value = outcome (0 done, 1 closed, 2 failed), extra = percent
    Playback,  // id = handle, value = state
    Text,      // value = 1 accepted / 0 cancelled, text (valid during dispatch)
  };
  Type type = Type::Redraw;
  Key key = Key::Up;
  bool longPress = false;
  // API 8, a borrowed key (bobo.buttons.claim): its name (claimKeyName) and gesture bit (1 short,
  // 2 long, 4 double); claimedKey 0 = a key event as before.
  uint32_t claimedKey = 0;
  uint8_t gesture = 0;
  int x = 0, y = 0;
  int dx = 0, dy = 0;
  int id = 0, value = 0, extra = -1;
  const char* text = nullptr;
};

struct Stats {
  size_t heapUsed = 0, heapPeak = 0, heapLimit = 0;
  uint32_t lastInstructions = 0, lastMs = 0;
  uint32_t maxInstructions = 0, maxMs = 0;
  uint32_t callbacks = 0;
};

class Vm {
 public:
  Vm(System& system, Canvas& canvas);
  ~Vm();
  Vm(const Vm&) = delete;
  Vm& operator=(const Vm&) = delete;

  // Compiles main.lua (text only), runs it, then calls start(). False with
  // error() set when anything fails; the VM is closed again.
  bool start(const Manifest& manifest, const char* source, size_t bytes, const Limits& limits = Limits());
  // One callback. False when the session ended (runtime error, budget,
  // memory, bobo.exit()): see error(), exited().
  bool dispatch(const Event& event);
  // Milliseconds until the next timer is due (0 = due now), -1 = none.
  int32_t nextTimerMs();
  // Delivers every due timer. Same result as dispatch().
  bool runTimers();
  // Calls stop() (best effort, small budget) and frees the VM.
  void stop();

  enum class ErrorKind : uint8_t { None, Source, Load, Runtime, Budget, Memory };
  bool running() const { return impl_ != nullptr; }
  // bobo.exit() or a host exit request ended the session (not an error).
  bool exited() const { return exited_; }
  ErrorKind errorKind() const { return errorKind_; }
  // Detail for the error page: "main.lua:12: attempt to ...". Empty when none.
  const char* error() const { return error_; }
  Stats stats() const;
  // Test hook (simulator, dev protocol): the region registered last with this
  // id (and index, when >= 0).
  bool findRegion(const char* id, int index, Rect& out) const;

  struct Impl;

 private:
  void fail(ErrorKind kind, const char* message);
  void close();
  bool finishCallback(int status);

  System& system_;
  Canvas& canvas_;
  Impl* impl_ = nullptr;
  bool exited_ = false;
  ErrorKind errorKind_ = ErrorKind::None;
  char error_[192] = {};
  Stats lastStats_;
};

}  // namespace bobolua
