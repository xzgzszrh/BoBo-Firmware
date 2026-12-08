// bobo.state: the app's local key/value store (API7.md §4). One file in the
// app's private data folder, rewritten whole on every change (write to a
// temporary file, then replace), mirrored in a registry table. Local first:
// nothing here touches the network; S2 replication is the host's business.
//
// File format (UTF-8 text): "bobokv1\n" then one "key\tvalue\n" per entry,
// value escaped (\\ \n \t \r \0).
#include <string.h>

#include "LuaInternal.h"

namespace bobolua {
namespace {

constexpr const char* kFile = "kv.txt";
constexpr const char* kMagic = "bobokv1\n";
constexpr size_t kFileCap = 2 * kMaxStoreBytes + 1024;  // escaping at most doubles a value

Vm::Impl& I(lua_State* L) { return *implOf(L); }

int failWith(lua_State* L, const int status) {
  lua_pushnil(L);
  lua_pushstring(L, statusName(status));
  return 2;
}

// Parses the file text into the table at the top of the stack.
bool parse(lua_State* L, const char* p, const size_t n, size_t& bytes, size_t& keys) {
  const size_t magic = strlen(kMagic);
  if (n < magic || memcmp(p, kMagic, magic) != 0) return false;
  size_t i = magic;
  luaL_Buffer b;
  while (i < n) {
    const char* tab = static_cast<const char*>(memchr(p + i, '\t', n - i));
    if (!tab) return false;
    const size_t keyLen = static_cast<size_t>(tab - (p + i));
    if (!validKey(p + i, keyLen)) return false;
    lua_pushlstring(L, p + i, keyLen);
    i += keyLen + 1;
    luaL_buffinit(L, &b);
    bool ended = false;
    while (i < n) {
      const char c = p[i++];
      if (c == '\n') {
        ended = true;
        break;
      }
      if (c != '\\') {
        luaL_addchar(&b, c);
        continue;
      }
      if (i >= n) return false;
      const char e = p[i++];
      luaL_addchar(&b, e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e == '0' ? '\0' : e);
    }
    if (!ended) return false;
    luaL_pushresult(&b);
    size_t valueLen = 0;
    lua_tolstring(L, -1, &valueLen);
    if (valueLen > kMaxValueBytes) return false;
    bytes += keyLen + valueLen;
    ++keys;
    lua_rawset(L, -3);
  }
  return true;
}

// Pushes the store table, loading the file on first use. False (nothing
// pushed) when the file exists but cannot be read: an I/O error, distinct
// from an unset key.
bool pushStore(lua_State* L) {
  Vm::Impl& im = I(L);
  if (im.storeLoaded) {
    lua_rawgeti(L, LUA_REGISTRYINDEX, im.storeRef);
    return true;
  }
  if (im.storeBroken) return false;
  char* buf = static_cast<char*>(lua_newuserdatauv(L, kFileCap, 0));
  size_t len = 0;
  const System::FileResult r = im.sys->readFile(kFile, buf, kFileCap, len);
  lua_newtable(L);
  size_t bytes = 0, keys = 0;
  if (r == System::FileResult::Error || (r == System::FileResult::Ok && !parse(L, buf, len, bytes, keys))) {
    lua_pop(L, 2);
    im.storeBroken = true;
    logf(im, "%s: state store unreadable", im.appId);
    return false;
  }
  lua_remove(L, -2);  // the buffer
  lua_pushvalue(L, -1);
  im.storeRef = luaL_ref(L, LUA_REGISTRYINDEX);
  im.storeLoaded = true;
  im.storeBytes = bytes;
  im.storeKeys = keys;
  return true;
}

bool special(const char c) { return c == '\\' || c == '\n' || c == '\t' || c == '\r' || c == '\0'; }

size_t escapedLen(const char* s, const size_t n) {
  size_t out = n;
  for (size_t i = 0; i < n; ++i) out += special(s[i]);
  return out;
}

size_t putEscaped(char* out, const char* s, const size_t n) {
  size_t at = 0;
  for (size_t i = 0; i < n; ++i) {
    const char c = s[i];
    if (!special(c)) {
      out[at++] = c;
      continue;
    }
    out[at++] = '\\';
    out[at++] = c == '\n' ? 'n' : c == '\t' ? 't' : c == '\r' ? 'r' : c == '\0' ? '0' : '\\';
  }
  return at;
}

// Writes the table at absolute index `idx` to the file: sizes first, then one
// buffer in the VM heap (keys and values stay anchored by the table).
bool save(lua_State* L, const int idx) {
  size_t total = strlen(kMagic);
  lua_pushnil(L);
  while (lua_next(L, idx)) {
    size_t kl = 0, vl = 0;
    lua_tolstring(L, -2, &kl);
    const char* v = lua_tolstring(L, -1, &vl);
    total += kl + 2 + escapedLen(v, vl);
    lua_pop(L, 1);
  }
  char* out = static_cast<char*>(lua_newuserdatauv(L, total ? total : 1, 0));
  size_t at = strlen(kMagic);
  memcpy(out, kMagic, at);
  lua_pushnil(L);
  while (lua_next(L, idx)) {
    size_t kl = 0, vl = 0;
    const char* k = lua_tolstring(L, -2, &kl);
    const char* v = lua_tolstring(L, -1, &vl);
    memcpy(out + at, k, kl);
    at += kl;
    out[at++] = '\t';
    at += putEscaped(out + at, v, vl);
    out[at++] = '\n';
    lua_pop(L, 1);
  }
  const bool ok = I(L).sys->writeFile(kFile, out, at);
  lua_pop(L, 1);
  return ok;
}

const char* checkKey(lua_State* L, const int idx) {
  size_t len = 0;
  const char* key = luaL_checklstring(L, idx, &len);
  return validKey(key, len) ? key : nullptr;
}

// Sets (value != nil) or deletes key; reverts the table when the write fails.
int change(lua_State* L, const char* key, const int valueIdx) {
  Vm::Impl& im = I(L);
  size_t valueLen = 0;
  const char* value = nullptr;
  if (valueIdx) {
    const int t = lua_type(L, valueIdx);
    if (t != LUA_TSTRING && t != LUA_TNUMBER && t != LUA_TBOOLEAN) return failWith(L, kInvalid);
    if (t == LUA_TBOOLEAN) {
      lua_pushstring(L, lua_toboolean(L, valueIdx) ? "true" : "false");
      lua_replace(L, valueIdx);
    }
    value = lua_tolstring(L, valueIdx, &valueLen);
    if (valueLen > kMaxValueBytes) return failWith(L, kLimit);
  }
  if (!pushStore(L)) return failWith(L, kIo);
  const int store = lua_gettop(L);
  lua_getfield(L, store, key);
  const bool had = !lua_isnil(L, -1);
  size_t oldLen = 0;
  if (had) lua_tolstring(L, -1, &oldLen);
  const int oldIdx = lua_gettop(L);
  const size_t keyLen = strlen(key);
  const size_t newBytes = im.storeBytes - (had ? keyLen + oldLen : 0) + (value ? keyLen + valueLen : 0);
  const size_t newKeys = im.storeKeys - (had ? 1 : 0) + (value ? 1 : 0);
  if (value && (newBytes > kMaxStoreBytes || newKeys > kMaxKeys)) {
    lua_settop(L, store - 1);
    return failWith(L, kLimit);
  }
  if (!value && !had) {  // deleting nothing
    lua_settop(L, store - 1);
    lua_pushboolean(L, 1);
    return 1;
  }
  if (value)
    lua_pushvalue(L, valueIdx);
  else
    lua_pushnil(L);
  lua_setfield(L, store, key);
  if (!save(L, store)) {
    lua_pushvalue(L, oldIdx);  // nil when the key was new
    lua_setfield(L, store, key);
    lua_settop(L, store - 1);
    return failWith(L, kIo);
  }
  im.storeBytes = newBytes;
  im.storeKeys = newKeys;
  lua_settop(L, store - 1);
  lua_pushboolean(L, 1);
  return 1;
}

}  // namespace

bool validKey(const char* key, const size_t len) {
  if (!key || len < 1 || len > 96) return false;
  const auto lowerDigit = [](const char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
  if (!lowerDigit(key[0])) return false;
  for (size_t i = 1; i < len; ++i)
    if (!lowerDigit(key[i]) && key[i] != '.' && key[i] != '_' && key[i] != '-') return false;
  return true;
}

// state.get(key) -> value | nil (unset) | nil, "io"
int storeGet(lua_State* L) {
  const char* key = checkKey(L, 1);
  if (!key) return failWith(L, kInvalid);
  if (!pushStore(L)) return failWith(L, kIo);
  lua_getfield(L, -1, key);
  return 1;
}

// state.set(key, value) -> true | nil, reason; value nil deletes.
int storeSet(lua_State* L) {
  const char* key = checkKey(L, 1);
  if (!key) return failWith(L, kInvalid);
  lua_settop(L, 2);
  return change(L, key, lua_isnil(L, 2) ? 0 : 2);
}

int storeDelete(lua_State* L) {
  const char* key = checkKey(L, 1);
  if (!key) return failWith(L, kInvalid);
  return change(L, key, 0);
}

// state.keys([prefix]) -> sorted array | nil, "io"
int storeKeys(lua_State* L) {
  size_t prefixLen = 0;
  const char* prefix = luaL_optlstring(L, 1, "", &prefixLen);
  if (!pushStore(L)) return failWith(L, kIo);
  const int store = lua_gettop(L);
  lua_newtable(L);
  int n = 0;
  lua_pushnil(L);
  while (lua_next(L, store)) {
    lua_pop(L, 1);
    size_t kl = 0;
    const char* k = lua_tolstring(L, -1, &kl);
    if (kl >= prefixLen && !memcmp(k, prefix, prefixLen)) {
      lua_pushvalue(L, -1);
      lua_rawseti(L, store + 1, ++n);
    }
  }
  // Sorted, so apps get a stable order.
  lua_getglobal(L, "table");
  lua_getfield(L, -1, "sort");
  lua_remove(L, -2);
  lua_pushvalue(L, store + 1);
  lua_call(L, 1, 0);
  return 1;
}

}  // namespace bobolua
