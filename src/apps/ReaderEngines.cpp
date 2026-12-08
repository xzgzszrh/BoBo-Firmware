#include "ReaderEngines.h"

#include <algorithm>
#include <cstring>

#include "AppPermissions.h"

namespace apps::engines {
namespace {

constexpr const char* kKnown[] = {"epub", "txt", "md", "cbz", "cbr", "zip", "pdf", "mobi", "azw3", "fb2"};
constexpr int kVersion = 1;

size_t utf8Chars(const char* s) {
  size_t n = 0;
  for (; s && *s; ++s)
    if ((static_cast<unsigned char>(*s) & 0xC0) != 0x80) ++n;
  return n;
}

}  // namespace

bool knownFormat(const char* format) {
  if (!format) return false;
  for (const char* k : kKnown)
    if (!strcmp(k, format)) return true;
  return false;
}

FormatMask formatBit(std::string_view format) {
  for (size_t i = 0; i < std::size(kKnown); ++i)
    if (format == kKnown[i]) return static_cast<FormatMask>(1u << i);
  return 0;
}

bool systemFormat(std::string_view format) {
  // ReaderActivity: reflowable books and CBZ. A plain ZIP is not a CBZ.
  return format == "epub" || format == "txt" || format == "md" || format == "cbz";
}

bool engineOnly(std::string_view format) { return !systemFormat(format) && formatBit(format) != 0; }

std::string formatOf(std::string_view path) {
  const size_t slash = path.find_last_of('/');
  const size_t dot = path.find_last_of('.');
  if (dot == std::string::npos || (slash != std::string::npos && dot < slash) || dot + 1 >= path.size()) return "";
  if (path.size() - dot - 1 > 8) return "";
  std::string ext(path.substr(dot + 1));
  for (char& c : ext)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return ext;
}

std::string formatLabel(std::string_view format) {
  std::string label(format);
  for (char& c : label)
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  return label;
}

bool bookFileListed(std::string_view name, FormatMask enabled) {
  const auto format = formatOf(name);
  if (format == "txt" && name.size() >= 12 && formatLabel(name.substr(0, 12)) == "CRASH_REPORT") return false;
  return systemFormat(format) || (enabled & formatBit(format));
}

bool parseBlock(JsonVariantConst manifest, bool& present, Block& out, std::string& why) {
  out = Block{};
  JsonVariantConst block = manifest["reader"];
  present = !block.isNull();
  if (!present) return true;
  if (!block.is<JsonObjectConst>()) {
    why = "reader: must be an object";
    return false;
  }
  JsonArrayConst formats = block["formats"].as<JsonArrayConst>();
  if (formats.isNull() || formats.size() == 0 || formats.size() > kMaxFormats) {
    why = "reader.formats: 1..8 formats";
    return false;
  }
  for (JsonVariantConst f : formats) {
    const char* format = f | "";
    if (!knownFormat(format)) {
      why = std::string("reader.formats: unsupported format \"") + format + "\"";
      return false;
    }
    if (std::find(out.formats.begin(), out.formats.end(), format) != out.formats.end()) {
      why = std::string("reader.formats: \"") + format + "\" twice";
      return false;
    }
    out.formats.emplace_back(format);
  }
  out.name = block["name"] | "";
  out.description = block["description"] | "";
  if (utf8Chars(out.name.c_str()) > kMaxNameChars) {
    why = "reader.name: at most 24 characters";
    return false;
  }
  if (utf8Chars(out.description.c_str()) > kMaxDescriptionChars) {
    why = "reader.description: at most 80 characters";
    return false;
  }
  return true;
}

std::string Choices::get(const std::string& format) const {
  for (const auto& e : entries_)
    if (e.first == format) return e.second;
  return "";
}

bool Choices::set(const std::string& format, const std::string& appId) {
  for (auto it = entries_.begin(); it != entries_.end(); ++it) {
    if (it->first != format) continue;
    if (it->second == appId) return false;
    if (appId.empty())
      entries_.erase(it);
    else
      it->second = appId;
    return true;
  }
  if (appId.empty()) return false;
  entries_.emplace_back(format, appId);
  return true;
}

bool Choices::forgetApp(const std::string& appId) {
  const size_t before = entries_.size();
  entries_.erase(std::remove_if(entries_.begin(), entries_.end(), [&](const auto& e) { return e.second == appId; }),
                 entries_.end());
  return entries_.size() != before;
}

bool Choices::fromJson(JsonVariantConst doc) {
  entries_.clear();
  if ((doc["v"] | 0) != kVersion) return false;
  JsonObjectConst formats = doc["formats"].as<JsonObjectConst>();
  if (formats.isNull()) return false;
  for (JsonPairConst f : formats) {
    const char* app = f.value() | "";
    if (knownFormat(f.key().c_str()) && app[0]) entries_.emplace_back(f.key().c_str(), app);
  }
  return true;
}

void Choices::toJson(JsonDocument& doc) const {
  doc.clear();
  doc["v"] = kVersion;
  JsonObject formats = doc["formats"].to<JsonObject>();
  for (const auto& e : entries_) formats[e.first] = e.second;
}

bool Candidate::handles(const std::string& format) const {
  return std::find(formats.begin(), formats.end(), format) != formats.end();
}

FormatMask usableFormats(const std::vector<Candidate>& candidates) {
  FormatMask result = 0;
  for (const auto& c : candidates)
    if (c.usable)
      for (const auto& f : c.formats) result |= formatBit(f);
  return result;
}

std::vector<std::string> formatsWithEngines(const std::vector<Candidate>& candidates) {
  const FormatMask enabled = usableFormats(candidates);
  std::vector<std::string> result;
  for (const auto f : kKnown)
    if (enabled & formatBit(f)) result.emplace_back(f);
  return result;
}

Decision pick(const std::string& format, const std::string& wanted, const std::string& saved,
              const std::vector<Candidate>& candidates) {
  const bool native = systemFormat(format);
  if (native && wanted == kSystem) return {Route::System, {}};
  if (!knownFormat(format.c_str())) return {Route::Unavailable, {}};
  const Candidate* first = nullptr;
  bool multiple = false, hasSaved = false;
  for (const auto& c : candidates) {
    if (!c.usable || !c.handles(format)) continue;
    if (c.appId == wanted) return {Route::App, wanted};
    if (c.appId == saved) hasSaved = true;
    if (first) multiple = true;
    else first = &c;
  }
  if (hasSaved) return {Route::App, saved};
  if (native) return {Route::System, {}};
  if (!first) return {Route::Unavailable, {}};
  if (multiple) return {Route::Choose, {}};
  return {Route::App, first->appId};
}

}  // namespace apps::engines

namespace apps::manifest {

bool check(JsonVariantConst doc, std::string& why) {
  const int api = doc["api"] | 1;
  perms::Declared declared;
  perms::classify(doc["permissions"], declared);
  if (!perms::acceptable(declared, api, why)) return false;
  bool present = false;
  engines::Block block;
  if (!engines::parseBlock(doc, present, block, why)) return false;
  if (present && api < 8) {
    why = "reader: needs \"api\": 8";
    return false;
  }
  if (present && !(declared.mask & perms::kReaderEngine)) {
    why = "reader: declare the \"reader.engine\" permission";
    return false;
  }
  return true;
}

}  // namespace apps::manifest
