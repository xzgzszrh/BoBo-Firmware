#pragma once

#include <ArduinoJson.h>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace media::catalog {
// Public metadata only. Never use a cached URL as an app grant or a trusted network destination.
constexpr size_t kMaxBytes = 512 * 1024, kMaxEntries = 2048, kPageSize = 16;
enum class Step { Failed, Unchanged, Staged, Published };
enum class Read { Ok, Torn, Error };
struct Slot { uint32_t generation = 0; bool complete = false; };
struct Store {
  // Absent or torn slots have generation zero. An I/O or allocation failure aborts the window.
  virtual bool inspect(int index, Slot& slot) = 0;
  virtual Read load(int index, JsonDocument& state) = 0;
  virtual bool write(int index, Slot slot, const JsonDocument& state) = 0;
 protected:
  ~Store() = default;
};
using Fetch = int (*)(std::string_view cursor, JsonDocument& reply);
// One writer, one page per window. Only an explicit epoch reset may cause a second GET.
Step advance(Store& store, Fetch fetch, ArduinoJson::Allocator* allocator);
bool latest(Store& store, JsonDocument& published);  // local read; staged pages are never visible
bool validCursor(std::string_view cursor);
}  // namespace media::catalog
