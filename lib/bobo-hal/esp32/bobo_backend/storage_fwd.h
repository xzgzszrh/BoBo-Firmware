// bobo-hal ESP32 backend: bobo::storage::File is HalFile (lib/hal/HalStorage.h) itself.
#pragma once

class HalFile;

namespace bobo::storage {
using File = ::HalFile;
}  // namespace bobo::storage
