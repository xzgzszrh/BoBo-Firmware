#pragma once

#include <cstdint>

namespace pet {

enum class Face : uint8_t { Neutral, Happy, Sad, Surprised, Sleepy, Thinking, Angry, Love, Count };

// Call on the main task. Render tasks draw a snapshot, never drive a timer.
void showFace(Face face);
void showEmotion(const char* token);
Face currentFace();

}  // namespace pet
