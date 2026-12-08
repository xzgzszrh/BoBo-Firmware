#pragma once

#include <vector>

#include "reading/CoverJobs.h"

namespace boboread {
// Activity-local view of the last painted page. Both buffered-input loop() and
// render() hold RenderLock. The worker only receives copies of requests.
class VisibleBookCovers {
 public:
  void beginFrame();
  const std::string& resolve(size_t index, const std::string& book, int width, int height);
  bool poll(uint32_t now);  // true only if a newly available bitmap needs painting
  void clear();

 private:
  enum class State : uint8_t { Missing, Submitted, Done };
  struct Slot {
    covers::Request request{};
    std::string bitmap;
    State state = State::Missing;
    bool visible = false;
  };
  std::vector<Slot> slots_;
  uint32_t token_ = 0, lastAttempt_ = 0;
  bool pending_ = false, retry_ = false;
};
}  // namespace boboread
