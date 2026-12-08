// bobo-hal ESP32 backend for <bobo/kv_store.h>: Store is Arduino-ESP32's Preferences (NVS underneath, the
// same entries the handle functions of <bobo/kv.h> see). Nothing is wrapped: a converted call site is the
// Preferences call it was.
#pragma once

#include <Preferences.h>

namespace bobo::storage::kv {
using Store = ::Preferences;
}  // namespace bobo::storage::kv
