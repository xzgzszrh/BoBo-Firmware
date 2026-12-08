#include "AppPermissions.h"

#include <cstring>

namespace apps::perms {
namespace {

constexpr Info kTable[kCount] = {
    {"reader.open", kReaderOpen, 7},   {"playback", kPlayback, 7},           {"buttons", kButtons, 7},
    {"alarm", kAlarm, 7},              {"haptic", kHaptic, 7},               {"reader.engine", kReaderEngine, 8},
    {"reading.stats", kReadingStats, 8}, {"home.books", kHomeBooks, 8},
};

constexpr int kVersion = 1;

}  // namespace

const Info* table() { return kTable; }

const Info* find(const char* name) {
  if (!name) return nullptr;
  if (!strcmp(name, "reader")) return &kTable[0];  // API 7 draft alias
  for (const Info& info : kTable)
    if (!strcmp(info.name, name)) return &info;
  return nullptr;
}

uint32_t bitFor(const char* name) {
  const Info* info = find(name);
  return info ? info->bit : 0;
}

const char* name(const uint32_t bit) {
  for (const Info& info : kTable)
    if (info.bit == bit) return info.name;
  return "";
}

bool looksLikeName(const char* entry) {
  if (!entry || !(entry[0] >= 'a' && entry[0] <= 'z')) return false;
  size_t n = 0;
  for (const char* p = entry; *p; ++p, ++n) {
    const char c = *p;
    if (n >= kMaxNameBytes) return false;
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return false;
  }
  return true;
}

void classify(const char* const* entries, const size_t count, Declared& out) {
  out = Declared{};
  for (size_t i = 0; i < count; ++i) {
    const char* entry = entries[i];
    if (!entry || !entry[0]) continue;
    if (!looksLikeName(entry)) {
      out.text.emplace_back(entry);
      continue;
    }
    const uint32_t b = bitFor(entry);
    if (b)
      out.mask |= b;
    else
      out.unknown.emplace_back(entry);
  }
}

void classify(JsonVariantConst permissions, Declared& out) {
  out = Declared{};
  for (JsonVariantConst p : permissions.as<JsonArrayConst>()) {
    // API 7 light apps may write {"name": "..."} objects.
    const char* entry = p.is<const char*>() ? p.as<const char*>() : (p["name"] | "");
    if (!entry || !entry[0]) continue;
    if (!looksLikeName(entry)) {
      out.text.emplace_back(entry);
      continue;
    }
    const uint32_t b = bitFor(entry);
    if (b)
      out.mask |= b;
    else
      out.unknown.emplace_back(entry);
  }
}

bool acceptable(const Declared& declared, const int api, std::string& why) {
  if (api < 8 || declared.unknown.empty()) return true;
  why = "unknown permission \"" + declared.unknown.front() + "\"";
  return false;
}

uint32_t OffTable::off(const std::string& id) const {
  for (const auto& e : entries_)
    if (e.first == id) return e.second;
  return 0;
}

bool OffTable::set(const std::string& id, const uint32_t mask) {
  for (auto it = entries_.begin(); it != entries_.end(); ++it) {
    if (it->first != id) continue;
    if (it->second == mask) return false;
    if (mask)
      it->second = mask;
    else
      entries_.erase(it);
    return true;
  }
  if (!mask) return false;
  entries_.emplace_back(id, mask);
  return true;
}

bool OffTable::fromJson(JsonVariantConst doc) {
  entries_.clear();
  if ((doc["v"] | 0) != kVersion) return false;
  JsonObjectConst apps = doc["apps"].as<JsonObjectConst>();
  if (apps.isNull()) return false;
  for (JsonPairConst app : apps) {
    uint32_t mask = 0;
    for (JsonVariantConst n : app.value()["off"].as<JsonArrayConst>()) mask |= bitFor(n | "");
    if (mask) entries_.emplace_back(app.key().c_str(), mask);
  }
  return true;
}

void OffTable::toJson(JsonDocument& doc) const {
  doc.clear();
  doc["v"] = kVersion;
  JsonObject apps = doc["apps"].to<JsonObject>();
  for (const auto& e : entries_) {
    JsonArray off = apps[e.first].to<JsonObject>()["off"].to<JsonArray>();
    for (const Info& info : kTable)
      if (e.second & info.bit) off.add(info.name);
  }
}

}  // namespace apps::perms
