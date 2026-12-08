// bobo-hal: the small key-value store for settings and state.
// Files are <bobo/storage.h>.
//
// One store, two ways in. Both read and write the same entries: namespace (<= 15 chars) + key (<= 15 chars)
// -> a typed value (u8/i8/u16/i16/u32/i32/u64/i64, string, blob), as ESP-IDF NVS defines them.
//   1. The handle functions below (the NVS shape; ESP32: the nvs_* call of the same name, always inlined).
//   2. Store, the object form: <bobo/kv_store.h> (ESP32: Arduino Preferences itself).
//
// Types and constants come from the backend (<bobo_backend/kv_types.h>):
//   Handle   an open namespace                     Mode   ReadOnly / ReadWrite
//   Err      result code: kOk, kNotFound (no such namespace in ReadOnly mode, no such key), kNoSpace (store
//            full); any other value is a failure. errName() turns it into text for a log line.
// Backends: ESP32 = NVS (partition "nvs", 20 KiB), untranslated (Handle = nvs_handle_t, Mode =
// nvs_open_mode_t, Err = esp_err_t; static_asserts in esp32/bobo_backend/kv.h). SiFli = the "settings"
// partition. Host =
// an in-memory store (weak defaults in lib/bobo-hal/host/bobo_hal_host.cpp; a test may define its own).
// The wrappers add no allocation, copy or lock of their own; the store
// itself is thread-safe (one namespace handle per task).
#pragma once

#include <bobo/hal.h>
#include <bobo_backend/kv_types.h>

#include <cstddef>
#include <cstdint>

namespace bobo::storage::kv {

// Opens namespace `ns` (ReadWrite creates it). Close every handle that opened.
BOBO_INLINE Err open(const char* ns, Mode mode, Handle* out);
BOBO_INLINE void close(Handle h);
// Makes the writes of this handle durable (power-loss safe once it returns kOk).
BOBO_INLINE Err commit(Handle h);

BOBO_INLINE Err get_u8(Handle h, const char* key, uint8_t* out);
BOBO_INLINE Err get_i8(Handle h, const char* key, int8_t* out);
BOBO_INLINE Err get_u16(Handle h, const char* key, uint16_t* out);
BOBO_INLINE Err get_i16(Handle h, const char* key, int16_t* out);
BOBO_INLINE Err get_u32(Handle h, const char* key, uint32_t* out);
BOBO_INLINE Err get_i32(Handle h, const char* key, int32_t* out);
BOBO_INLINE Err get_u64(Handle h, const char* key, uint64_t* out);
BOBO_INLINE Err get_i64(Handle h, const char* key, int64_t* out);
BOBO_INLINE Err set_u8(Handle h, const char* key, uint8_t value);
BOBO_INLINE Err set_i8(Handle h, const char* key, int8_t value);
BOBO_INLINE Err set_u16(Handle h, const char* key, uint16_t value);
BOBO_INLINE Err set_i16(Handle h, const char* key, int16_t value);
BOBO_INLINE Err set_u32(Handle h, const char* key, uint32_t value);
BOBO_INLINE Err set_i32(Handle h, const char* key, int32_t value);
BOBO_INLINE Err set_u64(Handle h, const char* key, uint64_t value);
BOBO_INLINE Err set_i64(Handle h, const char* key, int64_t value);
// Strings include their terminating NUL in *length. out == nullptr: *length receives the size needed.
BOBO_INLINE Err get_str(Handle h, const char* key, char* out, size_t* length);
BOBO_INLINE Err set_str(Handle h, const char* key, const char* value);
// out == nullptr: *length receives the stored size; a stored value longer than *length is an error.
BOBO_INLINE Err get_blob(Handle h, const char* key, void* out, size_t* length);
BOBO_INLINE Err set_blob(Handle h, const char* key, const void* value, size_t length);
BOBO_INLINE Err erase_key(Handle h, const char* key);
BOBO_INLINE Err erase_all(Handle h);  // every key of the namespace
BOBO_INLINE const char* errName(Err e);

}  // namespace bobo::storage::kv

#include <bobo_backend/kv.h>
