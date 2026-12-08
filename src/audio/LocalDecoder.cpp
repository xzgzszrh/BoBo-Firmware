// Use the music app's pinned CC0 decoder. Its ~16 KiB frame scratch belongs to the
// system decoder task's PSRAM stack, NOT a static allocation in internal DRAM.
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_SIMD
#include "LocalDecoder.h"

#include <algorithm>
#include <cstring>

namespace bobo::audio::playback {
namespace {
unsigned le16(const uint8_t* p) { return p[0] | (unsigned(p[1]) << 8); }
uint32_t le32(const uint8_t* p) { return le16(p) | (uint32_t(le16(p + 2)) << 16); }
uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
bool tag(const uint8_t* p, const char* four) { return !memcmp(p, four, 4); }
bool rateOk(unsigned rate) { return rate >= 8000 && rate <= 192000; }
}  // namespace

Format formatOf(std::string_view path) {
  if (path.size() < 4) return Format::Unsupported;
  char ext[4];
  for (size_t i = 0; i < 4; ++i) {
    const char c = path[path.size() - 4 + i];
    ext[i] = c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
  }
  return tag(reinterpret_cast<uint8_t*>(ext), ".wav")   ? Format::Wave
         : tag(reinterpret_cast<uint8_t*>(ext), ".mp3") ? Format::Mp3
                                                        : Format::Unsupported;
}

Result LocalDecoder::open(Reader& input, uint64_t size, Format fmt, uint32_t ms, Anchor hint) {
  file_ = &input;
  end_ = size;
  fmt_ = fmt;
  if (fmt == Format::Wave) return waveOpen(ms);
  if (fmt == Format::Mp3) return mp3Open(ms, hint);
  return Result::Unsupported;
}

Result LocalDecoder::waveOpen(uint32_t ms) {
  uint8_t h[16];
  if (end_ < 12 || !file_->readAt(0, h, 12)) return Result::Io;
  if (!tag(h, "RIFF") || !tag(h + 8, "WAVE")) return Result::Unsupported;
  const uint64_t riffEnd = 8ull + le32(h + 4);
  if (riffEnd > end_) return Result::Invalid;
  uint64_t cursor = 12;
  for (unsigned chunks = 0; chunks < 256 && cursor + 8 <= riffEnd; ++chunks) {
    if (!file_->readAt(cursor, h, 8)) return Result::Io;
    const uint32_t n = le32(h + 4);
    cursor += 8;
    if (n > riffEnd - cursor) return Result::Invalid;
    if (tag(h, "fmt ")) {
      if (n < 16 || !file_->readAt(cursor, h, 16)) return Result::Invalid;
      channels_ = le16(h + 2);
      rate_ = le32(h + 4);
      const auto bits = le16(h + 14);
      width_ = bits / 8;
      if (le16(h) != 1 || !channels_ || channels_ > 2 || !rateOk(rate_) || bits % 8 || width_ < 1 || width_ > 4 ||
          le16(h + 12) != width_ * channels_)
        return Result::Unsupported;
    } else if (tag(h, "data")) {
      if (!rate_ || !n) return Result::Invalid;
      const unsigned block = width_ * channels_;
      if (n % block) return Result::Invalid;
      const uint64_t frames = n / block, start = uint64_t(ms) * rate_ / 1000;
      if (start >= frames) return Result::Invalid;
      pos_ = cursor + start * block;
      end_ = cursor + n;
      duration_ = static_cast<uint32_t>(frames * 1000 / rate_);
      return Result::Ok;
    }
    cursor += uint64_t(n) + (n & 1);
  }
  return Result::Invalid;
}

Result LocalDecoder::mp3Open(uint32_t ms, Anchor hint) {
  uint8_t h[10];
  if (end_ < 10 || !file_->readAt(0, h, 10)) return Result::Io;
  if (!memcmp(h, "ID3", 3)) {
    if (h[3] < 2 || h[3] > 4 || ((h[6] | h[7] | h[8] | h[9]) & 128)) return Result::Invalid;
    pos_ = 10u + (unsigned(h[6]) << 21) + (unsigned(h[7]) << 14) + (unsigned(h[8]) << 7) + h[9];
    if (h[3] == 4 && (h[5] & 16)) pos_ += 10;
  }
  if (end_ >= 128 && file_->readAt(end_ - 128, h, 3) && !memcmp(h, "TAG", 3)) end_ -= 128;
  // The start of a granted song, or a checkpoint produced during a previous real decode.
  if (hint.byte && ms) {
    if (hint.byte < pos_ || hint.byte >= end_) return Result::Invalid;
    pos_ = hint.byte;
    nextFrame_ = hint.frame;
  }
  if (pos_ >= end_) return Result::Invalid;
  mp3dec_init(&mp3_);
  // Only warm the bit reservoir and overlap state locally. Never block a revocation behind a
  // minutes-long linear VBR seek. Cold arbitrary seeks without a matching checkpoint can fail.
  for (unsigned i = 0; i < 600; ++i) {
    const auto before = nextFrame_;
    const Result r = mp3Block();
    if (r != Result::Ok) return r;
    if (nextFrame_ == before) return Result::Invalid;
    const uint64_t target = uint64_t(ms) * rate_ / 1000;
    if ((!i && before > target) || target > before + uint64_t(rate_) * 6) return Result::Unsupported;
    if (target < nextFrame_) {
      if (!pcmCount_) return Result::Invalid;
      pcmAt_ = size_t(target - before);
      return Result::Ok;
    }
  }
  return Result::Invalid;
}

Result LocalDecoder::mp3Block() {
  pcmAt_ = pcmCount_ = 0;
  if (used_ - at_ < 4096 && pos_ < end_) {
    used_ -= at_;
    memmove(bytes_, bytes_ + at_, used_);
    at_ = 0;
    const size_t n = std::min<uint64_t>(sizeof(bytes_) - used_, end_ - pos_);
    if (!file_->readAt(pos_, bytes_ + used_, n)) return Result::Io;
    used_ += n;
    pos_ += n;
  }
  if (at_ == used_) return Result::Ok;
  const uint8_t* data = bytes_ + at_;
  mp3dec_frame_info_t info{};
  const int n = mp3dec_decode_frame(&mp3_, data, int(used_ - at_), pcm_, &info);
  if (info.layer != 3 || (info.channels != 1 && info.channels != 2) || !rateOk(info.hz) ||
      (rate_ && rate_ != unsigned(info.hz)) || info.frame_bytes <= info.frame_offset || info.frame_offset < 0 ||
      unsigned(info.frame_bytes) > used_ - at_)
    return Result::Invalid;
  const uint8_t* frame = data + info.frame_offset;
  const uint32_t nominal = (frame[1] & 8) ? 1152 : 576;
  if (nextFrame_ == 0) {
    // Xing/Info frame counts cover VBR too; don't invent a duration for unindexed MP3.
    const unsigned off = 4 + ((frame[1] & 1) ? 0 : 2) +
                         (nominal == 1152 ? (info.channels == 1 ? 17 : 32) : (info.channels == 1 ? 9 : 17));
    if (unsigned(info.frame_bytes - info.frame_offset) >= off + 12 &&
        (tag(frame + off, "Xing") || tag(frame + off, "Info")) && (be32(frame + off + 4) & 1)) {
      const uint64_t ms = uint64_t(be32(frame + off + 8)) * nominal * 1000 / unsigned(info.hz);
      if (ms <= UINT32_MAX) duration_ = static_cast<uint32_t>(ms);
    }
  }
  rate_ = info.hz;
  channels_ = info.channels;
  if (nextFrame_ >= nextAnchor_) {
    history_[slot_++ % 16] = {pos_ - used_ + at_ + unsigned(info.frame_offset), nextFrame_};
    nextAnchor_ = nextFrame_ + rate_ / 4;
  }
  at_ += info.frame_bytes;
  nextFrame_ += nominal;
  pcmCount_ = n;
  return Result::Ok;
}

Anchor LocalDecoder::anchorAt(uint32_t ms) const {
  const uint64_t target = uint64_t(ms) * rate_ / 1000;
  Anchor best{};
  for (const Anchor a : history_)
    if (a.frame + rate_ / 2 <= target && a.frame >= best.frame) best = a;
  return best;
}

Result LocalDecoder::read(int16_t* mono, size_t capacity, size_t& frames) {
  frames = 0;
  if (!capacity || !mono || !rate_) return Result::Invalid;
  if (fmt_ == Format::Wave) {
    const auto block = width_ * channels_;
    const size_t n = std::min<size_t>(std::min<uint64_t>((end_ - pos_) / block, sizeof(bytes_) / block), capacity);
    if (n && !file_->readAt(pos_, bytes_, n * block)) return Result::Io;
    pos_ += n * block;
    const uint8_t* p = bytes_;
    for (; frames < n; ++frames) {
      int sum = 0;
      for (unsigned c = 0; c < channels_; ++c, p += width_)
        sum += width_ == 1 ? (int(*p) - 128) * 256 : static_cast<int16_t>(le16(p + width_ - 2));
      mono[frames] = int16_t(sum / int(channels_));
    }
    return Result::Ok;
  }
  if (pcmAt_ == pcmCount_) {
    const auto before = nextFrame_;
    const auto r = mp3Block();
    if (r != Result::Ok || nextFrame_ == before) return r;
    if (!pcmCount_) return Result::Invalid;
  }
  frames = std::min(capacity, pcmCount_ - pcmAt_);
  for (size_t i = 0; i < frames; ++i) {
    const auto* p = pcm_ + (pcmAt_ + i) * channels_;
    mono[i] = channels_ == 1 ? p[0] : int16_t((int(p[0]) + p[1]) / 2);
  }
  pcmAt_ += frames;
  return Result::Ok;
}
}  // namespace bobo::audio::playback
