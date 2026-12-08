// Light-app session: VM creation in the app's own heap, the instruction
// budget, lifecycle callbacks and event delivery (BoboLua.h).
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <new>

#include "LuaInternal.h"

namespace bobolua {

const char* keyName(const Key key) {
  switch (key) {
    case Key::Up:
      return "up";
    case Key::Down:
      return "down";
    case Key::Left:
      return "left";
    case Key::Right:
      return "right";
    case Key::Confirm:
      return "confirm";
    case Key::Back:
      return "back";
    default:
      return "none";
  }
}

const char* statusName(const int status) {
  switch (status) {
    case kOk:
      return "ok";
    case kUnavailable:
      return "unavailable";
    case kDenied:
      return "denied";
    case kInvalid:
      return "invalid";
    case kBusy:
      return "busy";
    case kIo:
      return "io";
    case kLimit:
      return "limit";
    case kStale:
      return "stale";
    default:
      return "unavailable";
  }
}

uint32_t permissionBit(const char* name) {
  if (!name) return 0;
  if (!strcmp(name, "reader.open") || !strcmp(name, "reader")) return kPermReader;
  if (!strcmp(name, "playback")) return kPermPlayback;
  if (!strcmp(name, "buttons")) return kPermButtons;
  if (!strcmp(name, "alarm")) return kPermAlarm;
  if (!strcmp(name, "haptic")) return kPermHaptic;
  if (!strcmp(name, "reader.engine")) return kPermReaderEngine;
  if (!strcmp(name, "reading.stats")) return kPermReadingStats;
  if (!strcmp(name, "home.books")) return kPermHomeBooks;
  return 0;
}

const char* claimKeyName(const uint32_t key) {
  switch (key) {
    case kClaimUp:
      return "up";
    case kClaimDown:
      return "down";
    case kClaimConfirm:
      return "confirm";
    default:
      return nullptr;
  }
}

uint32_t claimKeyBit(const char* name) {
  if (!name) return 0;
  for (auto k : kLogicalKeys)
    if (!strcmp(claimKeyName(k), name)) return k;
  return 0;
}

Vm::Impl* implOf(lua_State* L) { return *static_cast<Vm::Impl**>(lua_getextraspace(L)); }

void logf(Vm::Impl& im, const char* fmt, ...) {
  char line[224];
  va_list args;
  va_start(args, fmt);
  vsnprintf(line, sizeof(line), fmt, args);
  va_end(args);
  im.sys->log(line);
}

void growDirty(Vm::Impl& im, int x, int y, int w, int h) {
  if (w <= 0 || h <= 0) return;
  if (!im.drew) {
    im.dirty = Rect{x, y, w, h};
    im.drew = true;
    return;
  }
  const int x2 = x + w > im.dirty.x + im.dirty.w ? x + w : im.dirty.x + im.dirty.w;
  const int y2 = y + h > im.dirty.y + im.dirty.h ? y + h : im.dirty.y + im.dirty.h;
  im.dirty.x = x < im.dirty.x ? x : im.dirty.x;
  im.dirty.y = y < im.dirty.y ? y : im.dirty.y;
  im.dirty.w = x2 - im.dirty.x;
  im.dirty.h = y2 - im.dirty.y;
}

namespace {

// Every allocation of the session: counted against limits.heapBytes and served
// by the host's heap (PSRAM on the boards, never internal RAM).
void* allocFn(void* ud, void* ptr, size_t osize, size_t nsize) {
  auto* im = static_cast<Vm::Impl*>(ud);
  const size_t old = ptr ? osize : 0;
  if (nsize == 0) {
    if (ptr) {
      im->sys->heapFree(ptr);
      im->heapUsed -= old;
    }
    return nullptr;
  }
  if (nsize > old && im->heapUsed - old + nsize > im->limits.heapBytes) return nullptr;
  void* p = im->sys->heapRealloc(ptr, nsize);
  if (!p) return nullptr;
  im->heapUsed = im->heapUsed - old + nsize;
  if (im->heapUsed > im->heapPeak) im->heapPeak = im->heapUsed;
  return p;
}

// Runs every kHookStep VM instructions. Once a budget is spent (or the host
// wants the app gone) it raises on every following instruction, so a script
// cannot swallow the stop with pcall.
void hookFn(lua_State* L, lua_Debug*) {
  Vm::Impl* im = implOf(L);
  if (!im->killed) {
    im->used += kHookStep;
    const char* why = nullptr;
    const uint32_t wall = im->budget > im->limits.instructions ? im->limits.wallMs * 2 : im->limits.wallMs;
    if (im->used > im->budget)
      why = "instruction budget exceeded";
    else if (im->sys->monotonicMs() - im->startedMs - im->hostMs > wall)
      why = "time budget exceeded";
    else if (!im->stopping && (im->exitRequested || im->sys->exitRequested()))
      why = "exit";
    if (!why) return;
    im->killed = true;
    snprintf(im->killReason, sizeof(im->killReason), "%s", why);
    lua_sethook(L, hookFn, LUA_MASKCOUNT, 1);
  }
  luaL_error(L, "bobo: %s", im->killReason);
}

int messageHandler(lua_State* L) {
  const char* msg = lua_tostring(L, 1);
  if (!msg) {
    if (luaL_callmeta(L, 1, "__tostring") && lua_type(L, -1) == LUA_TSTRING) {
      msg = lua_tostring(L, -1);
    } else {
      msg = lua_pushfstring(L, "(error object is a %s value)", luaL_typename(L, 1));
    }
  }
  Vm::Impl* im = implOf(L);
  if (im->killed && !strcmp(im->killReason, "exit")) return 1;  // not an error
  luaL_traceback(L, L, msg, 1);
  // The log keeps the whole traceback; the error page shows the message only.
  const char* trace = lua_tostring(L, -1);
  logf(*im, "%s: %.200s", im->appId, trace ? trace : msg);
  lua_pop(L, 1);
  lua_pushstring(L, msg);
  return 1;
}

void resetBudget(Vm::Impl& im, const uint32_t instructions) {
  im.budget = instructions;
  im.used = 0;
  im.killed = false;
  im.killReason[0] = '\0';
  im.startedMs = im.sys->monotonicMs();
  im.hostMs = 0;
  im.inCallback = true;
  lua_sethook(im.L, hookFn, LUA_MASKCOUNT, static_cast<int>(kHookStep));
}

// Calls the function under `nargs` arguments at the top of the stack.
int protectedCall(Vm::Impl& im, const int nargs, const int nresults, const uint32_t instructions) {
  lua_State* L = im.L;
  const int base = lua_gettop(L) - nargs;
  lua_pushcfunction(L, messageHandler);
  lua_insert(L, base);
  resetBudget(im, instructions);
  const int status = lua_pcall(L, nargs, nresults, base);
  lua_remove(L, base);
  im.inCallback = false;
  const uint32_t ms = im.sys->monotonicMs() - im.startedMs;
  im.stats.lastInstructions = im.used;
  im.stats.lastMs = ms;
  if (im.used > im.stats.maxInstructions) im.stats.maxInstructions = im.used;
  if (ms > im.stats.maxMs) im.stats.maxMs = ms;
  ++im.stats.callbacks;
  return status;
}

// Pushes app[name] when it is a function.
bool pushCallback(Vm::Impl& im, const char* name) {
  lua_State* L = im.L;
  lua_rawgeti(L, LUA_REGISTRYINDEX, im.appRef);
  lua_getfield(L, -1, name);
  lua_remove(L, -2);
  if (lua_isfunction(L, -1)) return true;
  lua_pop(L, 1);
  return false;
}

const char* swipeName(const int dx, const int dy) {
  if (dx < 0) return "left";
  if (dx > 0) return "right";
  if (dy < 0) return "up";
  return "down";
}

void setInt(lua_State* L, const char* field, const lua_Integer v) {
  lua_pushinteger(L, v);
  lua_setfield(L, -2, field);
}
void setStr(lua_State* L, const char* field, const char* v) {
  lua_pushstring(L, v);
  lua_setfield(L, -2, field);
}
void setBool(lua_State* L, const char* field, const bool v) {
  lua_pushboolean(L, v);
  lua_setfield(L, -2, field);
}

// First region (last registered wins: drawn on top) containing (x, y).
const Region* hitTest(const Vm::Impl& im, const int x, const int y) {
  for (int i = im.regionCount - 1; i >= 0; --i) {
    const Rect& r = im.regions[i].rect;
    if (x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h) return &im.regions[i];
  }
  return nullptr;
}

// Builds the Lua event table for `event`.
void pushEvent(Vm::Impl& im, const Event& event) {
  lua_State* L = im.L;
  lua_createtable(L, 0, 6);
  switch (event.type) {
    case Event::Type::Key: {
      if (event.claimedKey) {
        // API 8: a borrowed key, with its gesture. A bind() of up / down still renames it.
        const char* name = claimKeyName(event.claimedKey);
        const char* gesture = event.gesture == 4 ? "double" : event.gesture == 2 ? "long" : "short";
        if (event.gesture != 4 && (event.claimedKey == kClaimUp || event.claimedKey == kClaimDown)) {
          const Key src = event.claimedKey == kClaimUp ? Key::Up : Key::Down;
          const Gesture g = event.gesture == 2 ? Gesture::Long : Gesture::Short;
          for (const auto& b : im.bindings) {
            // A legacy bind may have a legacy action (e.g. left). It still applies
            // to plain events, but must never rename a borrowed key outside its ABI.
            if (b.used && b.source == src && b.gesture == g && claimKeyBit(keyName(b.action))) {
              setStr(L, "source", name);
              name = keyName(b.action);
              break;
            }
          }
        }
        setStr(L, "type", "key");
        setStr(L, "key", name);  // dispatch filtered unknown claim bits before entering Lua
        setStr(L, "gesture", gesture);
        setBool(L, "long", event.gesture == 2);
        setBool(L, "claimed", true);
        break;
      }
      Key key = event.key;
      const Gesture gesture = event.longPress ? Gesture::Long : Gesture::Short;
      bool mapped = false;
      for (const auto& b : im.bindings) {
        if (b.used && b.source == event.key && b.gesture == gesture) {
          key = b.action;
          mapped = true;
          break;
        }
      }
      setStr(L, "type", "key");
      setStr(L, "key", keyName(key));
      setBool(L, "long", mapped ? false : event.longPress);
      if (mapped) setStr(L, "source", keyName(event.key));
      break;
    }
    case Event::Type::Tap:
    case Event::Type::LongTap: {
      const bool isLong = event.type == Event::Type::LongTap;
      if (const Region* r = hitTest(im, event.x, event.y)) {
        setStr(L, "type", "action");
        setStr(L, "id", r->id);
        setInt(L, "index", r->index);
        setBool(L, "long", isLong);
      } else {
        setStr(L, "type", isLong ? "long_tap" : "tap");
      }
      setInt(L, "x", event.x);
      setInt(L, "y", event.y);
      break;
    }
    case Event::Type::Swipe:
      setStr(L, "type", "swipe");
      setStr(L, "dir", swipeName(event.dx, event.dy));
      setInt(L, "x", event.x);
      setInt(L, "y", event.y);
      break;
    case Event::Type::Redraw:
      setStr(L, "type", "redraw");
      break;
    case Event::Type::Resume:
      setStr(L, "type", "resume");
      break;
    case Event::Type::Suspend:
      setStr(L, "type", "suspend");
      break;
    case Event::Type::Alarm:
      setStr(L, "type", "alarm");
      setInt(L, "id", event.id);
      break;
    case Event::Type::Reader:
      setStr(L, "type", "reader");
      setInt(L, "handle", event.id);
      setStr(L, "outcome", event.value == 0 ? "done" : event.value == 1 ? "closed" : "failed");
      if (event.extra >= 0) setInt(L, "percent", event.extra);
      break;
    case Event::Type::Playback:
      setStr(L, "type", "playback");
      setInt(L, "handle", event.id);
      setInt(L, "state", event.value);
      break;
    case Event::Type::Text:
      setStr(L, "type", "text");
      setBool(L, "ok", event.value != 0);
      if (event.value && event.text) setStr(L, "value", event.text);
      break;
  }
}

}  // namespace

Vm::Vm(System& system, Canvas& canvas) : system_(system), canvas_(canvas) {}

Vm::~Vm() { stop(); }

void Vm::fail(const ErrorKind kind, const char* message) {
  if (errorKind_ == ErrorKind::None) {
    errorKind_ = kind;
    snprintf(error_, sizeof(error_), "%s", message ? message : "");
  }
}

void Vm::close() {
  if (!impl_) return;
  lastStats_ = stats();
  if (impl_->L) lua_close(impl_->L);
  impl_->L = nullptr;
  Impl* im = impl_;
  impl_ = nullptr;
  im->~Impl();
  system_.heapFree(im);
}

bool Vm::findRegion(const char* id, const int index, Rect& out) const {
  if (!impl_ || !id) return false;
  for (int i = impl_->regionCount - 1; i >= 0; --i) {
    const Region& r = impl_->regions[i];
    if (!strcmp(r.id, id) && (index < 0 || r.index == index)) {
      out = r.rect;
      return true;
    }
  }
  return false;
}

Stats Vm::stats() const {
  if (!impl_) return lastStats_;
  Stats s = impl_->stats;
  s.heapUsed = impl_->heapUsed;
  s.heapPeak = impl_->heapPeak;
  s.heapLimit = impl_->limits.heapBytes;
  return s;
}

// After a callback: classifies a failure and closes the session on any error,
// a spent budget or an exit request.
bool Vm::finishCallback(const int status) {
  Impl& im = *impl_;
  lua_State* L = im.L;
  if (status == LUA_OK && !im.killed && !im.exitRequested) return true;
  if (im.exitRequested || (im.killed && !strcmp(im.killReason, "exit"))) {
    if (status != LUA_OK) lua_pop(L, 1);
    exited_ = true;
    // A clean bobo.exit(): stop() gets its chance to save.
    if (pushCallback(im, "stop")) {
      im.exitRequested = false;
      im.stopping = true;
      const int s = protectedCall(im, 0, 0, im.limits.instructions / 4 + 1);
      if (s != LUA_OK) lua_pop(L, 1);
    }
    close();
    return false;
  }
  if (im.killed) {
    if (status != LUA_OK) lua_pop(L, 1);
    fail(ErrorKind::Budget, im.killReason);
  } else if (status == LUA_ERRMEM) {
    lua_pop(L, 1);
    fail(ErrorKind::Memory, "not enough memory (app heap limit)");
  } else {
    const char* msg = lua_tostring(L, -1);
    fail(ErrorKind::Runtime, msg ? msg : "error");
    lua_pop(L, 1);
  }
  logf(im, "%s: session ended: %s", im.appId, error_);
  close();
  return false;
}

bool Vm::start(const Manifest& manifest, const char* source, size_t bytes, const Limits& limits) {
  stop();
  exited_ = false;
  errorKind_ = ErrorKind::None;
  error_[0] = '\0';
  if (!source || bytes == 0 || bytes > kMaxSourceBytes) {
    fail(ErrorKind::Source, "main.lua must be 1..65536 bytes");
    return false;
  }
  if (memchr(source, 0, bytes) || (bytes >= 4 && !memcmp(source, LUA_SIGNATURE, 4))) {
    fail(ErrorKind::Source, "main.lua must be Lua source text (no bytecode, no NUL)");
    return false;
  }
  if (bytes >= 3 && !memcmp(source, "\xEF\xBB\xBF", 3)) {  // UTF-8 BOM
    source += 3;
    bytes -= 3;
  }
  void* mem = system_.heapRealloc(nullptr, sizeof(Impl));
  if (!mem) {
    fail(ErrorKind::Memory, "no memory for the app");
    return false;
  }
  impl_ = new (mem) Impl();
  Impl& im = *impl_;
  im.owner = this;
  im.sys = &system_;
  im.canvas = &canvas_;
  im.limits = limits;
  im.api = manifest.api;
  im.permissions = manifest.permissions;
  im.hasBook = !manifest.bookPath.empty();
  snprintf(im.appId, sizeof(im.appId), "%s", manifest.id.c_str());
  const uint64_t seed = system_.entropy64();
  im.L = lua_newstate(allocFn, &im, static_cast<unsigned>(seed ^ (seed >> 32)));
  if (!im.L) {
    fail(ErrorKind::Memory, "no memory for the Lua state");
    close();
    return false;
  }
  lua_State* L = im.L;
  *static_cast<Impl**>(lua_getextraspace(L)) = &im;
  installApi(L);  // sandboxed libraries + bobo.*
  lua_newtable(L);
  im.regionIdsRef = luaL_ref(L, LUA_REGISTRYINDEX);

  const int loaded = luaL_loadbufferx(L, source, bytes, "=main.lua", "t");
  if (loaded != LUA_OK) {
    const char* msg = lua_tostring(L, -1);
    fail(loaded == LUA_ERRMEM ? ErrorKind::Memory : ErrorKind::Load, msg ? msg : "syntax error");
    logf(im, "%s: load failed: %s", im.appId, error_);
    close();
    return false;
  }
  int status = protectedCall(im, 0, 1, limits.startInstructions);
  if (status != LUA_OK || im.killed || im.exitRequested) return finishCallback(status) && false;
  if (!lua_istable(L, -1)) {
    lua_pop(L, 1);
    fail(ErrorKind::Load, "main.lua must return a table {start=, event=, stop=}");
    close();
    return false;
  }
  im.appRef = luaL_ref(L, LUA_REGISTRYINDEX);
  logf(im, "%s: loaded %u bytes, heap %u B", im.appId, static_cast<unsigned>(bytes),
       static_cast<unsigned>(im.heapUsed));
  if (pushCallback(im, "start")) {
    // API 8: start(ctx) - ctx.book = {path, ref} (opened as reading engine), ctx.open_ref (from its
    // home-page entry). Apps written for API 7 ignore the argument.
    lua_createtable(L, 0, 2);
    if (!manifest.bookPath.empty()) {
      lua_createtable(L, 0, 2);
      setStr(L, "path", manifest.bookPath.c_str());
      setStr(L, "ref", manifest.ref.c_str());
      lua_setfield(L, -2, "book");
    } else if (manifest.fromHome) {
      setStr(L, "open_ref", manifest.ref.c_str());
    }
    status = protectedCall(im, 1, 0, limits.startInstructions);
    if (!finishCallback(status)) return false;
  }
  return true;
}

bool Vm::dispatch(const Event& event) {
  if (!impl_) return false;
  Impl& im = *impl_;
  lua_State* L = im.L;
  if (event.type == Event::Type::Key) {
    if (event.claimedKey && !claimKeyName(event.claimedKey)) return true;  // never publish a retired/unknown bit
    if (!event.claimedKey && im.api >= 8 && !claimKeyBit(keyName(event.key))) return true;
  }
  // Lifecycle hooks have their own optional functions.
  const char* hook = event.type == Event::Type::Resume ? "resume" : event.type == Event::Type::Suspend ? "suspend" : nullptr;
  if (hook) {
    if (pushCallback(im, hook)) return finishCallback(protectedCall(im, 0, 0, im.limits.instructions));
    return true;
  }
  if (!pushCallback(im, "event")) return true;
  pushEvent(im, event);
  (void)L;
  return finishCallback(protectedCall(im, 1, 0, im.limits.instructions));
}

int32_t Vm::nextTimerMs() {
  if (!impl_) return -1;
  const uint32_t now = system_.monotonicMs();
  int32_t best = -1;
  for (const auto& t : impl_->timers) {
    if (!t.active) continue;
    const int32_t left = static_cast<int32_t>(t.due - now);
    const int32_t wait = left < 0 ? 0 : left;
    if (best < 0 || wait < best) best = wait;
  }
  return best;
}

bool Vm::runTimers() {
  for (int guard = 0; impl_ && guard < kMaxTimers; ++guard) {
    Impl& im = *impl_;
    const uint32_t now = system_.monotonicMs();
    Timer* due = nullptr;
    for (auto& t : im.timers)
      if (t.active && static_cast<int32_t>(now - t.due) >= 0 && (!due || static_cast<int32_t>(t.due - due->due) < 0))
        due = &t;
    if (!due) return true;
    due->active = false;
    const int id = due->id;
    if (!pushCallback(im, "event")) continue;
    lua_State* L = im.L;
    lua_createtable(L, 0, 2);
    setStr(L, "type", "timer");
    setInt(L, "id", id);
    if (!finishCallback(protectedCall(im, 1, 0, im.limits.instructions))) return false;
  }
  return impl_ != nullptr;
}

void Vm::stop() {
  if (!impl_) return;
  Impl& im = *impl_;
  im.stopping = true;  // the host's exit request must not cut stop() short
  if (im.L && im.appRef != LUA_NOREF && pushCallback(im, "stop")) {
    const int status = protectedCall(im, 0, 0, im.limits.instructions / 4 + 1);
    if (status != LUA_OK) lua_pop(im.L, 1);
  }
  close();
}

}  // namespace bobolua
