// bobo-hal ESP32 backend: <bobo/kv.h> types and constants are NVS's own (nvs_handle_t, nvs_open_mode_t,
// esp_err_t and its values).
#pragma once

#include <esp_err.h>
#include <nvs.h>

namespace bobo::storage::kv {

using Handle = ::nvs_handle_t;
using Mode = ::nvs_open_mode_t;
inline constexpr Mode ReadOnly = NVS_READONLY;
inline constexpr Mode ReadWrite = NVS_READWRITE;
using Err = ::esp_err_t;
inline constexpr Err kOk = ESP_OK;
inline constexpr Err kNotFound = ESP_ERR_NVS_NOT_FOUND;
inline constexpr Err kNoSpace = ESP_ERR_NVS_NOT_ENOUGH_SPACE;

}  // namespace bobo::storage::kv