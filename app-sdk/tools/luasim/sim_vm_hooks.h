#pragma once
// Force-included (-include) into lib/BoboLua/src/LuaVm.cpp by the simulator build only. The runtime's
// message handler logs the traceback cut at 200 bytes (the device log line); the simulator also wants the
// whole Lua stack for its error report, so the one luaL_traceback call there goes through
// luasim_traceback, which calls the real luaL_traceback and keeps a copy of the full text. The function-like
// macro does not touch lauxlib.h's declaration (written `(luaL_traceback)`). No production code changes.
#ifdef __cplusplus
extern "C" {
#endif
struct lua_State;
void luasim_traceback(struct lua_State* L, struct lua_State* L1, const char* msg, int level);
#ifdef __cplusplus
}
#endif
#define luaL_traceback(L, L1, msg, level) luasim_traceback(L, L1, msg, level)
