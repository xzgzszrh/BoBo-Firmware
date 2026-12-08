#pragma once

#include <ArduinoJson.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

// App permissions (API 8). An app declares
// them in app.json "permissions"; installing grants every declared one; the
// user can switch each off in 应用信息 (the off set lives on the device, in
// sdpaths::kAppPermsFile, and survives updates and reinstalls); every host call
// checks the effective set. The bits match bobolua::Permission.
//
// This part is portable (host tests compile it with ArduinoJson only); the
// card-backed store and the per-app cache are AppGrants.cpp.
namespace apps::perms {

enum : uint32_t {
  kReaderOpen = 1u << 0,    // "reader.open" (Lua)
  kPlayback = 1u << 1,      // "playback" (Lua)
  kButtons = 1u << 2,       // "buttons"
  kAlarm = 1u << 3,         // "alarm" (Lua)
  kHaptic = 1u << 4,        // "haptic" (Lua)
  kReaderEngine = 1u << 5,  // "reader.engine" (API 8)
  kReadingStats = 1u << 6,  // "reading.stats" (API 8)
  kHomeBooks = 1u << 7,     // "home.books" (API 8)
};
inline constexpr int kCount = 8;
inline constexpr size_t kMaxNameBytes = 32;

struct Info {
  const char* name;
  uint32_t bit;
  uint8_t since;  // API level that introduced the name
};
// kCount entries in bit order.
const Info* table();
// The permission a name stands for ("reader" is the API 7 draft alias of
// "reader.open"); nullptr when unknown.
const Info* find(const char* name);
uint32_t bitFor(const char* name);  // not bit(): Arduino.h has a bit() macro
const char* name(uint32_t bit);  // "" for none / several bits

// An entry of app.json "permissions" is a permission name when it has the
// shape of one (a lowercase letter, then lowercase letters, digits, '.', '_'
// or '-', at most kMaxNameBytes); anything else is free text for people
// (shown, never granted).
bool looksLikeName(const char* entry);

struct Declared {
  uint32_t mask = 0;                 // known names
  std::vector<std::string> unknown;  // name-shaped but not known
  std::vector<std::string> text;     // free text lines
};
void classify(const char* const* entries, size_t count, Declared& out);
void classify(JsonVariantConst permissions, Declared& out);

// The install rule: an API 8+ manifest must not name an unknown permission
// (API 1..7 manifests keep working: their unknown names are ignored). False
// with why = "unknown permission \"x\"".
bool acceptable(const Declared& declared, int api, std::string& why);

// The user's switched-off permissions, per app id: what the card file holds.
class OffTable {
 public:
  uint32_t off(const std::string& id) const;
  // True when it changed. A zero mask drops the app's entry.
  bool set(const std::string& id, uint32_t mask);
  size_t size() const { return entries_.size(); }
  void clear() { entries_.clear(); }
  // {"v": 1, "apps": {"<id>": {"off": ["buttons", ...]}}}. Unknown names in
  // the file are ignored; a malformed file reads as empty (returns false).
  bool fromJson(JsonVariantConst doc);
  void toJson(JsonDocument& doc) const;

 private:
  std::vector<std::pair<std::string, uint32_t>> entries_;
};

// What the app may use now.
inline uint32_t effective(const uint32_t declared, const uint32_t off) { return declared & ~off; }

}  // namespace apps::perms
