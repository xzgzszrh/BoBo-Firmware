#pragma once

#include <ArduinoJson.h>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <string>
#include <utility>
#include <vector>

// Reading engines (API 8): installed apps
// that open a book format instead of the system reader. An engine declares
// app.json "reader": {"formats": [...], "name": "...", "description": "..."}
// plus the "reader.engine" permission; the user picks it per format in
// 设置 › 阅读 › 阅读引擎 (sdpaths::kReaderEnginesFile) or once from BoBo阅读's
// 打开方式. Portable part: host tests compile it with ArduinoJson only; the
// card file, the installed engines and the launch are AppEngines.cpp.
namespace apps::engines {

inline constexpr size_t kMaxFormats = 8;
inline constexpr size_t kMaxNameChars = 24;
inline constexpr size_t kMaxDescriptionChars = 80;

// A format an engine may declare (lowercase extension without the dot).
bool knownFormat(const char* format);
// Bits are stable: the library index stores the enabled engine-only subset.
using FormatMask = uint16_t;
FormatMask formatBit(std::string_view format);
bool systemFormat(std::string_view format);
bool engineOnly(std::string_view format);
std::string formatOf(std::string_view path);  // lowercase extension
std::string formatLabel(std::string_view format);  // uppercase extension for display
bool bookFileListed(std::string_view name, FormatMask enabled);

struct Block {
  std::vector<std::string> formats;
  std::string name;
  std::string description;
};
// app.json "reader": present = false when the manifest has none (ok). False
// with why ("reader.formats: ...") when it is malformed.
bool parseBlock(JsonVariantConst manifest, bool& present, Block& out, std::string& why);

// The user's per-format choice ("" = no preference).
class Choices {
 public:
  std::string get(const std::string& format) const;
  bool set(const std::string& format, const std::string& appId);  // true when it changed
  bool forgetApp(const std::string& appId);                       // its formats back to their defaults
  const std::vector<std::pair<std::string, std::string>>& entries() const { return entries_; }
  // {"v": 1, "formats": {"cbz": "<app id>"}}; a malformed file reads as empty.
  bool fromJson(JsonVariantConst doc);
  void toJson(JsonDocument& doc) const;

 private:
  std::vector<std::pair<std::string, std::string>> entries_;
};

// An installed app as a possible engine right now.
struct Candidate {
  std::string appId;
  bool usable = false;  // runnable on this board and "reader.engine" switched on
  std::vector<std::string> formats;
  std::string label;
  bool handles(const std::string& format) const;
};
FormatMask usableFormats(const std::vector<Candidate>& candidates);
std::vector<std::string> formatsWithEngines(const std::vector<Candidate>& candidates);

// An explicit one-time (or recent) engine outranks a saved preference. Only
// native formats fall back to System. Unknown/private paths are handled by
// the caller, not by this format-level policy.
inline constexpr const char* kSystem = "-";
enum class Route { System, App, Choose, Unavailable };
struct Decision {
  Route route;
  std::string appId;
};
Decision pick(const std::string& format, const std::string& wanted, const std::string& saved,
              const std::vector<Candidate>& candidates);

}  // namespace apps::engines

namespace apps::manifest {
// The API 8 install rules over a parsed app.json (§A.2, §C.1): unknown
// permission names (api >= 8), a malformed "reader" block, a "reader" block
// without "reader.engine" or below api 8. False with a developer-facing why.
bool check(JsonVariantConst doc, std::string& why);
}  // namespace apps::manifest
