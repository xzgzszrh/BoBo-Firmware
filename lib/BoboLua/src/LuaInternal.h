#pragma once
// Internal state of a light-app session (BoboLua.h). Lives in the VM heap
// (System::heapRealloc): nothing here comes from the global heap, so a 3.97"
// board keeps its internal RAM.

#include <BoboLua.h>

// Before the Lua headers: the ESP toolchains' <limits.h> hides LLONG_MAX from
// C++, and luaconf.h needs it to pick 64-bit integers.
#include <climits>

extern "C" {
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
}

namespace bobolua {

constexpr uint32_t kHookStep = 1000;   // instructions between budget checks
constexpr int kMaxBindings = 8;
constexpr size_t kMaxIdBytes = 32;    // action / region ids
constexpr size_t kMaxTextBytes = 4096;  // one text argument

enum class Gesture : uint8_t { Short, Long };

struct Region {
  Rect rect;
  char id[kMaxIdBytes];
  int index;
};

struct Binding {
  Key source;
  Gesture gesture;
  Key action;
  bool used;
};

struct Timer {
  int id;
  uint32_t due;
  bool active;
};

struct Vm::Impl {
  Vm* owner = nullptr;
  System* sys = nullptr;
  Canvas* canvas = nullptr;
  lua_State* L = nullptr;
  Limits limits;
  int api = 7;  // app.json target, not the firmware's kApiLevel
  uint32_t permissions = 0;
  bool hasBook = false;  // API 8: opened with a book as reading engine (bobo.book)
  char appId[64] = {};

  // Heap accounting (the allocator refuses past limits.heapBytes).
  size_t heapUsed = 0;
  size_t heapPeak = 0;

  // Budget of the running callback.
  uint32_t budget = 0;
  uint32_t used = 0;
  uint32_t startedMs = 0;
  uint32_t hostMs = 0;  // time the callback spent waiting in System::commit (not the app's)
  bool inCallback = false;
  bool killed = false;
  bool exitRequested = false;  // bobo.exit()
  bool stopping = false;       // running stop(): exit requests no longer cut it
  char killReason[64] = {};

  int appRef = LUA_NOREF;      // the table main.lua returned
  int regionIdsRef = LUA_NOREF;

  Timer timers[kMaxTimers] = {};
  int nextTimerId = 1;

  Region regions[kMaxRegions] = {};
  int regionCount = 0;

  Binding bindings[kMaxBindings] = {};

  // Local key/value store, mirrored in a registry table once loaded.
  int storeRef = LUA_NOREF;
  bool storeLoaded = false;
  bool storeBroken = false;  // the file exists but could not be read
  size_t storeBytes = 0;
  size_t storeKeys = 0;

  // Dirty area since the last commit, for a whole-screen commit().
  bool drew = false;
  Rect dirty;

  Stats stats;
};

Vm::Impl* implOf(lua_State* L);

// LuaApi.cpp: installs the `bobo` table and the sandboxed standard library.
void installApi(lua_State* L);
// LuaStore.cpp
int storeGet(lua_State* L);
int storeSet(lua_State* L);
int storeDelete(lua_State* L);
int storeKeys(lua_State* L);
bool validKey(const char* key, size_t len);

// Small helpers shared by the bindings.
void growDirty(Vm::Impl& im, int x, int y, int w, int h);
void logf(Vm::Impl& im, const char* fmt, ...);

}  // namespace bobolua
