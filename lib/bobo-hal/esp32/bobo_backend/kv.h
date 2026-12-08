// bobo-hal ESP32 backend for <bobo/kv.h>: NVS. Every function is the nvs_* call of the same name, always
// inlined; Handle, Mode and Err are NVS's own types and values (kv_types.h). Included at the end of <bobo/kv.h>.
#pragma once

#include <esp_err.h>
#include <nvs.h>

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace bobo::storage::kv {

BOBO_INLINE Err open(const char* ns, const Mode mode, Handle* out) { return nvs_open(ns, mode, out); }
BOBO_INLINE void close(const Handle h) { nvs_close(h); }
BOBO_INLINE Err commit(const Handle h) { return nvs_commit(h); }

BOBO_INLINE Err get_u8(const Handle h, const char* key, uint8_t* out) { return nvs_get_u8(h, key, out); }
BOBO_INLINE Err get_i8(const Handle h, const char* key, int8_t* out) { return nvs_get_i8(h, key, out); }
BOBO_INLINE Err get_u16(const Handle h, const char* key, uint16_t* out) { return nvs_get_u16(h, key, out); }
BOBO_INLINE Err get_i16(const Handle h, const char* key, int16_t* out) { return nvs_get_i16(h, key, out); }
BOBO_INLINE Err get_u32(const Handle h, const char* key, uint32_t* out) { return nvs_get_u32(h, key, out); }
BOBO_INLINE Err get_i32(const Handle h, const char* key, int32_t* out) { return nvs_get_i32(h, key, out); }
BOBO_INLINE Err get_u64(const Handle h, const char* key, uint64_t* out) { return nvs_get_u64(h, key, out); }
BOBO_INLINE Err get_i64(const Handle h, const char* key, int64_t* out) { return nvs_get_i64(h, key, out); }
BOBO_INLINE Err set_u8(const Handle h, const char* key, const uint8_t v) { return nvs_set_u8(h, key, v); }
BOBO_INLINE Err set_i8(const Handle h, const char* key, const int8_t v) { return nvs_set_i8(h, key, v); }
BOBO_INLINE Err set_u16(const Handle h, const char* key, const uint16_t v) { return nvs_set_u16(h, key, v); }
BOBO_INLINE Err set_i16(const Handle h, const char* key, const int16_t v) { return nvs_set_i16(h, key, v); }
BOBO_INLINE Err set_u32(const Handle h, const char* key, const uint32_t v) { return nvs_set_u32(h, key, v); }
BOBO_INLINE Err set_i32(const Handle h, const char* key, const int32_t v) { return nvs_set_i32(h, key, v); }
BOBO_INLINE Err set_u64(const Handle h, const char* key, const uint64_t v) { return nvs_set_u64(h, key, v); }
BOBO_INLINE Err set_i64(const Handle h, const char* key, const int64_t v) { return nvs_set_i64(h, key, v); }
BOBO_INLINE Err get_str(const Handle h, const char* key, char* out, size_t* length) {
  return nvs_get_str(h, key, out, length);
}
BOBO_INLINE Err set_str(const Handle h, const char* key, const char* value) { return nvs_set_str(h, key, value); }
BOBO_INLINE Err get_blob(const Handle h, const char* key, void* out, size_t* length) {
  return nvs_get_blob(h, key, out, length);
}
BOBO_INLINE Err set_blob(const Handle h, const char* key, const void* value, const size_t length) {
  return nvs_set_blob(h, key, value, length);
}
BOBO_INLINE Err erase_key(const Handle h, const char* key) { return nvs_erase_key(h, key); }
BOBO_INLINE Err erase_all(const Handle h) { return nvs_erase_all(h); }
BOBO_INLINE const char* errName(const Err e) { return esp_err_to_name(e); }

}  // namespace bobo::storage::kv

// Compile-time proof that the values are NVS's own (no code or data is emitted).
static_assert(std::is_same_v<bobo::storage::kv::Handle, nvs_handle_t>, "Handle is nvs_handle_t");
static_assert(std::is_same_v<bobo::storage::kv::Err, esp_err_t>, "Err is esp_err_t");
static_assert(bobo::storage::kv::ReadOnly == NVS_READONLY && bobo::storage::kv::ReadWrite == NVS_READWRITE,
              "modes are NVS's");
static_assert(bobo::storage::kv::kOk == ESP_OK && bobo::storage::kv::kNotFound == ESP_ERR_NVS_NOT_FOUND &&
                  bobo::storage::kv::kNoSpace == ESP_ERR_NVS_NOT_ENOUGH_SPACE,
              "error values are ESP-IDF's");
