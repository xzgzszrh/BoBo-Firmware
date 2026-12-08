// bobo-hal: bobo::storage::kv::Store, the object form of the key-value store in <bobo/kv.h> (same entries).
//
//   bobo::storage::kv::Store prefs;          // one namespace at a time, usually a local
//   if (prefs.begin("bobo", readOnly)) { ... prefs.end(); }
//
// Members (the contract; ESP32: Store is Arduino's Preferences class itself, so nothing is wrapped):
//   bool begin(const char* ns, bool readOnly = false)   false: no such namespace (read-only) or no store
//   void end()
//   bool isKey(const char* key); bool remove(const char* key); bool clear()   clear(): every key of ns
//   bool getBool(key, bool def = false)                 size_t putBool(key, bool)
//   uint8_t getUChar(key, uint8_t def = 0)              size_t putUChar(key, uint8_t)
//   uint32_t getULong(key, uint32_t def = 0)            size_t putULong(key, uint32_t)
//   int32_t getLong(key, int32_t def = 0)               size_t putLong(key, int32_t)
//   <string> getString(key, const char* def)            size_t putString(key, const char* value)
//   Every put writes and commits at once (returns the bytes stored, 0 on failure). Values use the typed NVS
//   entries of <bobo/kv.h> (bool = u8, uchar = u8, ulong = u32, long = i32, string = str), so the handle
//   functions read what Store wrote and the other way round.
//   ESP32 for now: <string> is Arduino String; a SiFli Store returns a string type with c_str(),
//   length() and == / != against a C string.
#pragma once

#include <bobo/kv.h>

#include <bobo_backend/kv_store.h>
