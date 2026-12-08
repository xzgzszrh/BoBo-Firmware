#pragma once

#include <cstdint>
#include <string_view>

namespace voice::events {

// The wire spelling, not the ordinal, is the stable identifier shared with the pet.
enum class Emotion : uint8_t {
  Neutral, Happy, Laughing, Funny, Sad, Angry, Crying, Loving, Embarrassed, Surprised, Shocked,
  Thinking, Winking, Cool, Relaxed, Delicious, Kissy, Confident, Sleepy, Silly, Confused, None
};
const char* token(Emotion emotion);
Emotion fromToken(std::string_view token);
// Only an assistant's own opening words. Unknown phrasing does not assert an emotion.
Emotion replyHint(std::string_view text);

// A display edge and a daily interaction candidate, never a transcript or a score.
struct Signals {
  Emotion face = Emotion::None;
  bool interaction = false;
};

// Which realtime response belongs to the current input. Keep stream compatibility
// with untagged frames, but only a full, matching ID can prove completion.
class ReplyFence {
 public:
  void newInput() { current_ = false; }
  bool open(std::string_view id);
  bool allows(std::string_view id) const { return id.empty() || !id_[0] || id == id_; }
  bool current() const { return current_; }
  bool finish(std::string_view id, std::string_view status) {
    if (!current_ || id.empty() || id != id_) return false;
    current_ = false;
    return status == "completed";
  }
 private:
  char id_[96] = {};
  bool current_ = false;
};

// Single conversation, guarded by the assistant's existing mutex. Replayed frames and
// streaming fragments are not interactions. Multiple undrained daily candidates coalesce.
class TurnEvents {
 public:
  void nextTurn() {
    user_ = false;
    finished_ = false;
    explicit_ = false;
    last_ = Emotion::None;
    pending_.face = Emotion::None;
  }
  void noteInput(bool nonempty) { if (!finished_) user_ |= nonempty; }
  void face(Emotion value, bool upstream) {
    if (finished_ || value == Emotion::None || (!upstream && explicit_)) return;
    explicit_ |= upstream;
    if (value == last_) return;
    last_ = pending_.face = value;
  }
  void completed(bool deliveredReply) {
    if (!finished_ && user_ && deliveredReply) pending_.interaction = true;
    finished_ = true;
  }
  void cancel() {
    finished_ = true;
    pending_.face = Emotion::None;
  }
  Signals take() {
    const auto value = pending_;
    pending_ = {};
    return value;
  }
 private:
  bool user_ = false;
  bool finished_ = false;
  bool explicit_ = false;
  Emotion last_ = Emotion::None;
  Signals pending_;
};

}  // namespace voice::events
