#pragma once

#include <Utf8.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

// Local preferences only. No account, connection, action to start a session or
// fallback. In particular editing the BoBo profile cannot enable the provider.
namespace voice::settings {
inline int parseProvider(const char* text) {
  return text && text[0] >= '0' && text[0] <= '2' && !text[1] ? text[0] - '0' : -1;
}

inline bool chooseProvider(uint8_t& active, int choice) {
  if (choice < 0 || choice > 2 || active == choice) return false;
  active = static_cast<uint8_t>(choice);  // Persisted voice::Route (0 = neither).
  return true;
}

inline const char* serviceSlug(const char* saved) { return *saved ? saved : "stepfun"; }

inline bool validServiceSlug(std::string_view slug) {
  return !slug.empty() && slug.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") ==
                              std::string_view::npos;
}

// The legacy empty id means StepFun. For damaged input retain an invalid id,
// NOT an empty id or a valid prefix that could dial a different service.
template <size_t N>
void loadServiceSlug(char (&out)[N], std::string_view raw) {
  static_assert(N >= 2);
  if (raw.size() >= N || (!raw.empty() && !validServiceSlug(raw))) raw = "?";
  if (!raw.empty()) std::memcpy(out, raw.data(), raw.size());
  out[raw.size()] = '\0';
}

template <class Prefs>
bool chooseService(Prefs& p, const std::string& slug, const std::string& name, uint8_t caps) {
  if (slug.size() >= sizeof(p.aiService) || !validServiceSlug(slug)) return false;
  if (slug != serviceSlug(p.aiService)) p.aiVoice[0] = p.aiVoiceName[0] = '\0';
  std::memcpy(p.aiService, slug.c_str(), slug.size() + 1);
  utf8CopyTruncated(p.aiServiceName, sizeof(p.aiServiceName), name.c_str());
  p.aiServiceCaps = caps;
  return true;
}

template <class Prefs>
bool chooseVoice(Prefs& p, const std::string& service, const std::string& id, const std::string& name) {
  if (service != serviceSlug(p.aiService) || id.size() >= sizeof(p.aiVoice) || id.find('\0') != std::string::npos)
    return false;
  std::memcpy(p.aiVoice, id.c_str(), id.size() + 1);
  utf8CopyTruncated(p.aiVoiceName, sizeof(p.aiVoiceName), id.empty() ? "" : name.c_str());
  return true;
}

struct AccountScope {
  std::string owner;  // Never a nickname, device MAC or token.
  uint32_t generation = 0;
  bool accepts(const AccountScope& current) const {
    return !owner.empty() && owner == current.owner && generation == current.generation;
  }
};
}  // namespace voice::settings
