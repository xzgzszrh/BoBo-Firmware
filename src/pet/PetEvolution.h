#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

// The pet's evolution is decided by the cloud (云端升级).
// The device keeps accumulating affection
// and habit statistics offline; rules::levelFor(affection) is only the level the
// pet is *eligible* for. The level and form the pet actually has are what the
// server last decided (from the summary the device reports in a check-in), and
// "pending level-up" = eligible > confirmed. Plain C++ (host-tested).
namespace pet::evolution {

inline constexpr size_t kFormMax = 16;  // longest id + NUL ("clockwork" = 9)

struct Form {
  const char* id;
  uint8_t stage;       // 1..4: the 1-2-4-8 tree
  const char* parent;  // "" for the root
};

// The forms: 团子; 书团, 话团; 书卷, 夜猫, 嫩芽, 话匣;
// 学士, 笔者, 夜枭, 星猫, 园丁, 发条, 耳机兔, 歌鸟.
inline constexpr Form kForms[] = {
    {"dango", 1, ""},          {"bookling", 2, "dango"},  {"chatling", 2, "dango"},
    {"scholar", 3, "bookling"}, {"night", 3, "bookling"},  {"sprout", 3, "chatling"},
    {"voice", 3, "chatling"},   {"graduate", 4, "scholar"}, {"writer", 4, "scholar"},
    {"owl", 4, "night"},        {"starcat", 4, "night"},    {"gardener", 4, "sprout"},
    {"clockwork", 4, "sprout"}, {"bunny", 4, "voice"},      {"songbird", 4, "voice"},
};
inline constexpr uint8_t kMaxLevel = 6;

// Stage of a level: Lv.0-1 -> 1, Lv.2 -> 2, Lv.3-4 -> 3, Lv.5-6 -> 4.
inline uint8_t stageForLevel(uint8_t level) { return level <= 1 ? 1 : level == 2 ? 2 : level <= 4 ? 3 : 4; }

inline const Form* find(const char* id) {
  if (!id) return nullptr;
  for (const auto& f : kForms)
    if (!std::strcmp(f.id, id)) return &f;
  return nullptr;
}
inline int indexOf(const char* id) {
  const Form* f = find(id);
  return f ? static_cast<int>(f - kForms) : -1;
}

// A server decision the device accepts: a known form of the stage that matches the level.
// Lineage is the server's business (it may correct a branch); the device only refuses
// nonsense (unknown id, a stage-4 form at Lv.2, levels past 6).
inline bool validDecision(uint8_t level, const char* form) {
  const Form* f = find(form);
  return f && level <= kMaxLevel && f->stage == stageForLevel(level);
}

}  // namespace pet::evolution
