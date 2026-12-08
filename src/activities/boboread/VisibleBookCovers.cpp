#include "VisibleBookCovers.h"

namespace boboread {
void VisibleBookCovers::beginFrame() {
  for (auto& slot : slots_) slot.visible = false;
  pending_ = false;
}

const std::string& VisibleBookCovers::resolve(size_t i, const std::string& book, int width, int height) {
  if (i >= covers::CoverJobs::kMaxRequests) {
    static const std::string empty;
    return empty;
  }
  if (i >= slots_.size()) slots_.resize(i + 1);
  auto& s = slots_[i];
  if (s.request.bookPath != book || s.request.width != width || s.request.height != height) {
    s.request = {book, width, height};
    const auto target = covers::CoverJobs::pathFor(s.request);
    s.bitmap = covers::CoverJobs::cachedPath(s.request);
    s.state = target.empty() || target == s.bitmap ? State::Done : State::Missing;
  }
  s.visible = true;
  pending_ |= s.state == State::Missing;
  return s.bitmap;
}

bool VisibleBookCovers::poll(uint32_t now) {
  bool changed = false;
  if (token_ && covers::CoverJobs::poll(token_)) {
    for (auto& slot : slots_) {
      if (slot.state != State::Submitted) continue;
      auto path = covers::CoverJobs::cachedPath(slot.request);
      changed |= slot.visible && path != slot.bitmap;
      slot.bitmap = std::move(path);
      slot.state = State::Done;  // a book without art must not start an endless task
    }
  }
  if (!token_ && pending_ && (!retry_ || now - lastAttempt_ >= 1500)) {
    std::vector<covers::Request> batch;
    for (const auto& slot : slots_)
      if (slot.visible && slot.state == State::Missing) batch.push_back(slot.request);
    if (!batch.empty()) token_ = covers::CoverJobs::start(batch.data(), batch.size());
    pending_ = retry_ = !batch.empty() && !token_;
    lastAttempt_ = now;
    if (token_)
      for (auto& slot : slots_)
        if (slot.visible && slot.state == State::Missing) slot.state = State::Submitted;
  }
  return changed;
}

void VisibleBookCovers::clear() {
  if (token_) covers::CoverJobs::cancel(token_);
  token_ = 0;
  pending_ = retry_ = false;
  slots_.clear();
}
}  // namespace boboread
