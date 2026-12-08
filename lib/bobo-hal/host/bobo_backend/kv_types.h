// bobo-hal host backend: <bobo/kv.h> types, with the ESP32 values (Err like esp_err_t, the NVS error codes),
// so test output and converted code read the same as on the device.
#pragma once

#include <cstdint>

namespace bobo::storage::kv {

using Handle = uint32_t;
enum Mode : int { ReadOnly = 0, ReadWrite = 1 };
using Err = int;
inline constexpr Err kOk = 0;
inline constexpr Err kNotFound = 0x1102;  // ESP_ERR_NVS_NOT_FOUND
inline constexpr Err kNoSpace = 0x1105;   // ESP_ERR_NVS_NOT_ENOUGH_SPACE

}  // namespace bobo::storage::kv
