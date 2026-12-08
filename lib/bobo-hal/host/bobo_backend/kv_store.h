// bobo-hal host backend for <bobo/kv_store.h>: Store is the test's Preferences stub (its <Preferences.h>), as
// on the device it is Arduino's Preferences.
#pragma once

#include <Preferences.h>

namespace bobo::storage::kv {
using Store = ::Preferences;
}  // namespace bobo::storage::kv
