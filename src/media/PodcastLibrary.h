#pragma once

#include <ArduinoJson.h>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace media::podcast {
constexpr unsigned kPageSize = 5, kMaxMarks = 256;
constexpr size_t kStateBytes = 24 * 1024;
enum class Kind { None, Show, Radio, Episode };
Kind kindOf(std::string_view id);

// Empty selection: shows and stations. A show selects only its own episodes.
// Never put a locator (URL, codec, SD path or grant) in a UI row.
struct Row {
  std::string id, title;
  uint32_t value = 0;  // subscribed/favourite, or absolute seconds
};
struct Page {
  Row parent, rows[kPageSize];
  unsigned count = 0;
  bool more = false;
};
bool list(const JsonDocument& catalog, JsonObjectConst marks, const std::string& selection, unsigned offset, Page& out);

enum class Change { Unchanged, Updated, Invalid, Full };
Change setMark(JsonObject marks, const std::string& id, uint32_t value);

// Two committed slots per account. Absent and unreadable must be distinguished;
// replace() may destroy the INACTIVE slot, but never the last committed state.
enum class Read { Missing, Ok, Error };
struct Slots {
  virtual Read read(unsigned slot, JsonDocument& doc) = 0;
  virtual bool replace(unsigned slot, const JsonDocument& doc) = 0;

 protected:
  ~Slots() = default;
};
class LocalState {
 public:
  explicit LocalState(ArduinoJson::Allocator* alloc) : doc_(alloc) {}
  bool load(Slots& disk, const std::string& scope);
  JsonObjectConst marks() const { return doc_["marks"].as<JsonObjectConst>(); }
  Change save(Slots& disk, const std::string& id, uint32_t absolute);

 private:
  JsonDocument doc_;
  int active_ = -1;
  bool ready_ = false;
};
}  // namespace media::podcast
