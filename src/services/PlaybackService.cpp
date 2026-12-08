#include "PlaybackService.h"

#include <algorithm>
#include <cstdlib>

namespace bobo::svc {
namespace {
using View = std::string_view;

bool lowerOrDigit(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }

// Reject malformed/overlong names before a FAT decoder can interpret their bytes differently.
bool utf8(View s) {
  size_t i = 0;
  while (i < s.size()) {
    const auto lead = static_cast<unsigned char>(s[i++]);
    if (lead < 0x80) continue;
    if (lead < 0xc2 || lead > 0xf4) return false;
    const size_t n = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
    if (s.size() - i < n) return false;
    const auto second = static_cast<unsigned char>(s[i]);
    if ((lead == 0xe0 && second < 0xa0) || (lead == 0xed && second >= 0xa0) ||
        (lead == 0xf0 && second < 0x90) || (lead == 0xf4 && second >= 0x90)) return false;
    for (size_t j = 0; j < n; ++j)
      if ((static_cast<unsigned char>(s[i++]) & 0xc0) != 0x80) return false;
  }
  return true;
}

// Deliberately narrow M1 subset: canonical /Music/... (including UTF-8 file names) or an HTTPS URL with
// unreserved path characters. No decoding/normalization here and no second interpretation by the sink.
bool mediaPath(View path, bool local) {
  while (!path.empty()) {
    const auto slash = path.find('/');
    const auto part = path.substr(0, slash);
    if (part.empty() || part.front() == '.' || part.front() == ' ' || part.back() == '.' || part.back() == ' ')
      return false;
    for (const unsigned char c : part) {
      if (local) {
        if (c < 32 || c == 127 || View("\\:*?\"<>|~%").find(static_cast<char>(c)) != View::npos) return false;
      } else if (!lowerOrDigit(c) && !(c >= 'A' && c <= 'Z') && c != '-' && c != '_' && c != '.' && c != '~') {
        return false;
      }
    }
    if (slash == View::npos) return true;
    path.remove_prefix(slash + 1);
  }
  return false;
}

bool dnsName(View name) {
  if (name.size() > 253 || name.find('.') == View::npos) return false;
  while (!name.empty()) {
    const auto dot = name.find('.');
    const auto label = name.substr(0, dot);
    if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-') return false;
    for (const char c : label)
      if (!lowerOrDigit(c) && c != '-') return false;
    if (dot == View::npos) return label.front() >= 'a' && label.front() <= 'z';
    name.remove_prefix(dot + 1);
  }
  return false;
}

}  // namespace

Result validatePlaybackMedia(const PlaybackMedia& m) {
  if (m.kind == MediaKind::Sd) {
    constexpr View root = "/Music/";
    if (m.locator.size() > 255 || m.locator.substr(0, root.size()) != root) return Result::Denied;
    return utf8(m.locator) && mediaPath(m.locator.substr(root.size()), true) ? Result::Ok : Result::Invalid;
  }
  if (m.kind != MediaKind::Https) return Result::Unsupported;
  constexpr View scheme = "https://";
  if (m.locator.size() > 512 || m.locator.substr(0, scheme.size()) != scheme) return Result::Invalid;
  const View rest = m.locator.substr(scheme.size());
  const auto slash = rest.find('/');
  const View host = rest.substr(0, slash);
  if (!dnsName(host) || slash == View::npos || !mediaPath(rest.substr(slash + 1), false)) return Result::Invalid;
  return host == m.allowedHttpsHost ? Result::Ok : Result::Denied;
}

PlaybackService::~PlaybackService() { clearSession(); }

Result PlaybackService::resolve(MediaRef ref, PlaybackMedia& media) const {
  if (!ref) return Result::Invalid;
  const auto r = catalog_.resolve(owner_, ref, media);
  media.ref = ref;
  return r == Result::Ok ? validatePlaybackMedia(media) : r;
}

Result PlaybackService::play(OwnerId owner, const MediaRef* refs, size_t count, PlaybackId& id, size_t first,
                             uint32_t positionMs) {
  id = 0;
  if (!owner || !refs || !count || first >= count) return Result::Invalid;
  if (count > kMaxTracks) return Result::NoSpace;
  if (!output_) return Result::Unsupported;
  if (state_.session || voiceBusy_) return Result::Busy;
  queue_ = static_cast<MediaRef*>(alloc_(sizeof(MediaRef) * count));
  if (!queue_) return Result::NoSpace;
  owner_ = owner;
  positionMs_ = positionMs;
  state_.index = static_cast<uint16_t>(first);
  std::copy_n(refs, count, queue_);
  state_.count = static_cast<uint16_t>(count);
  // Validate the entire queue BEFORE acquiring hardware; resolve the selected track last, immediately before open.
  Result r = Result::Ok;
  for (size_t i = 0; i < count && r == Result::Ok; ++i) {
    PlaybackMedia media{};
    if (i != first) r = resolve(queue_[i], media);
  }
  if (r == Result::Ok) r = startCurrent();
  if (r != Result::Ok) {
    clearSession();
    return r;
  }
  state_.session = id = run_;  // First run's ticket also names the session across pause/skip.
  return Result::Ok;
}

Result PlaybackService::startCurrent() {
  PlaybackMedia media{};
  const auto r = resolve(queue_[state_.index], media);
  return r == Result::Ok ? startChecked(media) : r;
}

Result PlaybackService::startChecked(const PlaybackMedia& media) {
  if (serial_ == INT32_MAX) return Result::NoSpace;  // Do not wrap a stale run or API 7 handle into validity.
  PlaybackRoute route = PlaybackRoute::None;
  const auto r = output_->start(media, positionMs_, ++serial_, route);
  if (r != Result::Ok) return r;
  if (route != PlaybackRoute::Speaker && route != PlaybackRoute::Headset) {
    output_->release();
    return Result::NotReady;
  }
  run_ = serial_;
  state_.route = route;
  state_.phase = PlaybackPhase::Playing;
  return Result::Ok;
}

void PlaybackService::park(PlaybackPhase phase) {
  if (run_) positionMs_ = output_->release();
  run_ = 0;
  state_.route = PlaybackRoute::None;
  state_.phase = phase;
}

void PlaybackService::clearSession() {
  park(PlaybackPhase::Idle);
  state_ = {};
  dealloc_(queue_);
  queue_ = nullptr;
  owner_ = positionMs_ = 0;
  detached_ = false;
  // Focus belongs to the system, not to this playlist. Neither focus nor ticket history is reset here.
}

Result PlaybackService::authorize(OwnerId owner, PlaybackId id) const {
  if (!owner || !id) return Result::Invalid;
  if (owner != owner_ || detached_) return Result::Denied;
  return id == state_.session ? Result::Ok : Result::NotFound;
}

Result PlaybackService::query(OwnerId owner, PlaybackId id, PlaybackSnapshot& out) const {
  const auto r = authorize(owner, id);
  out = r == Result::Ok ? state_ : PlaybackSnapshot{};
  return r;
}

Result PlaybackService::control(OwnerId owner, PlaybackId id, PlaybackCommand cmd, size_t index) {
  const auto r = authorize(owner, id);
  return r == Result::Ok ? systemControl(id, cmd, index) : r;
}

void PlaybackService::ownerExited(OwnerId owner) {
  if (owner && owner == owner_) detached_ = true;
}

bool PlaybackService::queued(MediaRef ref) const {
  return queue_ && std::find(queue_, queue_ + state_.count, ref) != queue_ + state_.count;
}

Result PlaybackService::revoke(OwnerId owner, PlaybackId expected) {
  if (!owner || !expected) return Result::Invalid;
  if (owner != owner_ || expected != state_.session) return Result::NotFound;
  clearSession();
  return Result::Ok;
}

Result PlaybackService::systemControl(PlaybackId id, PlaybackCommand cmd, size_t index) {
  if (!id) return Result::Invalid;
  if (id != state_.session) return Result::NotFound;
  switch (cmd) {
    case PlaybackCommand::Stop:
      clearSession();
      return Result::Ok;
    case PlaybackCommand::Pause:
      park(PlaybackPhase::Paused);  // Also cancels an interruption's auto-resume, without releasing twice.
      return Result::Ok;
    case PlaybackCommand::Resume:
      if (voiceBusy_) return Result::Busy;  // A rejected explicit resume is not queued.
      return run_ ? Result::Ok : startCurrent();
    case PlaybackCommand::Select: {
      if (index >= state_.count) return Result::Invalid;
      if (index == state_.index) return Result::Ok;
      PlaybackMedia media{};
      const auto r = resolve(queue_[index], media);
      if (r != Result::Ok) return r;  // Rejected selection doesn't disturb what the user was hearing.
      const bool wasPlaying = run_ != 0;
      park(PlaybackPhase::Paused);
      state_.index = static_cast<uint16_t>(index);
      positionMs_ = 0;
      return wasPlaying ? startChecked(media) : Result::Ok;
    }
  }
  return Result::Invalid;
}

Result PlaybackService::setVoiceUse(bool assistant, bool capsule) {
  const bool busy = assistant || capsule;
  if (voiceBusy_ == busy) return Result::Ok;
  voiceBusy_ = busy;
  if (busy && run_) park(PlaybackPhase::Interrupted);
  if (!busy && state_.phase == PlaybackPhase::Interrupted) {
    // Only this phase carries permission to resume the SAME selection. Consume it even on backend failure.
    state_.phase = PlaybackPhase::Paused;
    return startCurrent();
  }
  return Result::Ok;
}

Result PlaybackService::outputEnded(uint32_t run, Result cause) {
  if (!run || run != run_) return Result::NotFound;
  park(PlaybackPhase::Paused);
  if (cause != Result::Ok) return cause;
  if (state_.index + 1 == state_.count) {
    clearSession();
    return Result::Ok;
  }
  ++state_.index;
  positionMs_ = 0;
  return startCurrent();
}

}  // namespace bobo::svc
