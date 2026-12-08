#include "PetFace.h"

#include <chrono>
#include <cstring>

namespace pet {
namespace {
using Clock = std::chrono::steady_clock;
constexpr auto kHold = std::chrono::seconds(3);
Face expression = Face::Neutral;
Clock::time_point until;

struct Mapping {
  const char* token;
  Face face;
};
constexpr Mapping kEmotions[] = {
    {"happy", Face::Happy},         {"laughing", Face::Happy},  {"funny", Face::Happy},
    {"confident", Face::Happy},     {"winking", Face::Happy},   {"cool", Face::Happy},
    {"delicious", Face::Happy},     {"sad", Face::Sad},         {"crying", Face::Sad},
    {"embarrassed", Face::Sad},     {"angry", Face::Angry},     {"surprised", Face::Surprised},
    {"shocked", Face::Surprised},   {"sleepy", Face::Sleepy},   {"relaxed", Face::Sleepy},
    {"thinking", Face::Thinking},   {"confused", Face::Thinking}, {"silly", Face::Happy},
    {"loving", Face::Love},         {"kissy", Face::Love},
};
}  // namespace

void showFace(Face face) {
  expression = face < Face::Count ? face : Face::Neutral;
  until = Clock::now() + kHold;
}

void showEmotion(const char* token) {
  if (token) {
    for (const auto& entry : kEmotions) {
      if (std::strcmp(token, entry.token) == 0) {
        showFace(entry.face);
        return;
      }
    }
  }
  showFace(Face::Neutral);
}

Face currentFace() { return Clock::now() < until ? expression : Face::Neutral; }

}  // namespace pet
