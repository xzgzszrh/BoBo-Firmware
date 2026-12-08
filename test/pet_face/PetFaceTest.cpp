#include <cassert>
#include <chrono>
#include <initializer_list>
#include <thread>

#include "pet/PetFace.h"

int main() {
  using pet::Face;
  assert(pet::currentFace() == Face::Neutral);
  const char* tokens[] = {"neutral", "laughing", "crying", "shocked", "relaxed", "confused", "angry", "loving"};
  for (unsigned i = 0; i < static_cast<unsigned>(Face::Count); ++i) {
    pet::showEmotion(tokens[i]);
    assert(pet::currentFace() == static_cast<Face>(i));
  }
  for (auto token : {"not-a-face", "", "Happy"}) {
    pet::showFace(Face::Angry);
    pet::showEmotion(token);
    assert(pet::currentFace() == Face::Neutral);
  }
  pet::showEmotion(nullptr);
  pet::showFace(Face::Count);
  assert(pet::currentFace() == Face::Neutral);
  pet::showEmotion("thinking");
  pet::showEmotion("happy");
  assert(pet::currentFace() == Face::Happy);
  std::this_thread::sleep_for(std::chrono::milliseconds(3050));
  assert(pet::currentFace() == Face::Neutral);
}
