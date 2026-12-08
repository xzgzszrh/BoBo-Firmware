// See check_core.h. checker.lua, json.lua, lua-api.json and the font's glyph list are compiled in
// (gen_sources.py writes check_assets.inc from app-sdk/tools/luasim/checker/ and app-sdk/ai/).
#include "check_core.h"

#include <climits>
#include <cstdlib>
#include <cstring>
#include <string>

extern "C" {
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
}

#include "check_assets.inc"  // kCheckerLua, kJsonLua, kLuaApiJson, kBaseGlyphs

namespace luasim {
namespace {

constexpr size_t kHeapCap = 64u << 20;          // the checker's own state (not the app's 1 MiB)
constexpr int kInstructionCap = 400000000;      // a pathological source cannot hang the caller

struct Arena {
  size_t used = 0;
};

void* alloc(void* ud, void* ptr, size_t osize, size_t nsize) {
  auto* a = static_cast<Arena*>(ud);
  const size_t old = ptr ? osize : 0;
  if (nsize == 0) {
    std::free(ptr);
    a->used -= old;
    return nullptr;
  }
  if (nsize > old && a->used - old + nsize > kHeapCap) return nullptr;
  void* p = std::realloc(ptr, nsize);
  if (p) a->used = a->used - old + nsize;
  return p;
}

int g_steps = 0;
void hook(lua_State* L, lua_Debug*) {
  if (++g_steps > kInstructionCap / 100000) luaL_error(L, "checker: instruction cap");
}

std::string errorReport(const std::string& why) {
  std::string o = "{\"ok\":false,\"issues\":[{\"level\":\"error\",\"code\":\"lua_checker\",\"message\":\"";
  for (const char c : why) o += (c == '"' || c == '\\') ? std::string("\\") + c : (c == '\n' ? std::string("\\n") : std::string(1, c));
  return o + "\",\"line\":null}],\"summary\":{}}";
}

int traceback(lua_State* L) {
  luaL_traceback(L, L, lua_tostring(L, 1), 1);
  return 1;
}

bool loadChunk(lua_State* L, const char* code, const char* name) {
  return luaL_loadbufferx(L, code, std::strlen(code), name, "t") == LUA_OK;
}

}  // namespace

std::string checkSource(const std::string& source, const std::string& manifestJson, const std::string& apiJson) {
  Arena arena;
  lua_State* L = lua_newstate(alloc, &arena, 0x5EED);
  if (!L) return errorReport("no memory");
  luaL_requiref(L, LUA_GNAME, luaopen_base, 1);
  luaL_requiref(L, LUA_STRLIBNAME, luaopen_string, 1);
  luaL_requiref(L, LUA_TABLIBNAME, luaopen_table, 1);
  luaL_requiref(L, LUA_MATHLIBNAME, luaopen_math, 1);
  luaL_requiref(L, LUA_UTF8LIBNAME, luaopen_utf8, 1);
  lua_settop(L, 0);
  g_steps = 0;
  lua_sethook(L, hook, LUA_MASKCOUNT, 100000);
  std::string out;
  // json = <json.lua>; checker = <checker.lua>(json)
  if (!loadChunk(L, kJsonLua, "=json.lua") || lua_pcall(L, 0, 1, 0) != LUA_OK) {
    out = errorReport(std::string("json.lua: ") + lua_tostring(L, -1));
  } else if (!loadChunk(L, kCheckerLua, "=checker.lua")) {
    out = errorReport(std::string("checker.lua: ") + lua_tostring(L, -1));
  } else {
    lua_pushvalue(L, -2);  // json module
    if (lua_pcall(L, 1, 1, 0) != LUA_OK) {
      out = errorReport(std::string("checker.lua: ") + lua_tostring(L, -1));
    } else {
      // checker.run(source, manifestJson, apiJson, baseGlyphs) -> report json
      lua_pushcfunction(L, traceback);
      const int handler = lua_gettop(L);
      lua_getfield(L, -2, "run");
      lua_pushlstring(L, source.data(), source.size());
      lua_pushlstring(L, manifestJson.data(), manifestJson.size());
      if (apiJson.empty()) lua_pushstring(L, kLuaApiJson);
      else lua_pushlstring(L, apiJson.data(), apiJson.size());
      lua_pushstring(L, kBaseGlyphs);
      if (lua_pcall(L, 4, 1, handler) != LUA_OK) {
        out = errorReport(std::string("checker: ") + (lua_tostring(L, -1) ? lua_tostring(L, -1) : "error"));
      } else {
        size_t n = 0;
        const char* s = lua_tolstring(L, -1, &n);
        out = s ? std::string(s, n) : errorReport("checker returned nothing");
      }
    }
  }
  lua_close(L);
  return out;
}

}  // namespace luasim
