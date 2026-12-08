#include "LocalPlaybackOutput.h"

#include <bobo/storage.h>
#include <bobo/mem.h>
#include <bobo/os.h>
#include <bobo/audio.h>
#include <algorithm>
#include <cstring>
#include <new>

#include "BluetoothAudio.h"
#include "ai/AudioUtil.h"
#include "ai/VoiceAudio.h"

namespace bobo::audio::playback {
namespace {
constexpr auto purpose = voice::VoiceAudio::Purpose::SystemPlayback;
constexpr size_t chunk = 320;
}  // namespace
struct alignas(LocalDecoder) LocalPlaybackOutput::Run final : Reader {
  bobo::storage::File file;
  LocalDecoder* decoder = nullptr;  // trailing in the same allocation for SD only
  voice::Resampler resampler{16000, 16000};
  Grant* grant = nullptr;
  StationInput* station = nullptr;
  unsigned inputRate = 0;
  uint64_t cursor = UINT64_MAX, submitted = 0, delivered = 0, audible = 0;
  int64_t observedAt = 0;
  uint32_t run = 0, startMs = 0, outRate = 0;
  bool lease = false, eof = false, headset = false;
  int16_t mono[chunk], bus[chunk * 6 + 2];  // max supported ratio: 8 kHz file -> 48 kHz bus
  size_t at = 0, count = 0;

  bool readAt(uint64_t pos, void* dst, size_t n) override {
    if ((pos != cursor && !file.seek64(pos)) || file.read(dst, n) != int(n)) return false;
    cursor = pos + n;
    return true;
  }
  // Unlike a wall clock or a read offset, this can't run ahead of successful DMA writes. The module
  // has no DAC timestamp: allow the board's output delay (bobo::audio::outputDelayFrames).
  void observe() {
    const uint32_t delta = voice::voiceAudio().deliveredSamples() - uint32_t(delivered);
    const int64_t now = bobo::os::now_us_i64();
    if (delta) {
      delivered += delta;
      observedAt = now;
    }
    const uint64_t delayFrames = bobo::audio::outputDelayFrames(outRate);
    const uint64_t elapsedFrames = uint64_t(std::min<int64_t>(1000000, now - observedAt)) * outRate / 1000000;
    const uint64_t inFlight = delayFrames - std::min(delayFrames, elapsedFrames);
    audible = std::max(audible, delivered - std::min(delivered, inFlight));
  }
};

Result LocalPlaybackOutput::start(const PlaybackMedia& media, uint32_t ms, uint32_t run, PlaybackRoute& route) {
  route = PlaybackRoute::None;
  if (active_) return Result::Busy;
  const bool station = media.kind == MediaKind::Https;
  if ((!station && media.kind != MediaKind::Sd) || !voice::VoiceAudio::hasSpeaker()) return Result::Unsupported;
  if (station && (!openingStation || !openingCancelled || openingCancelled->load() || media.ref != stationRef ||
                  !openingStation->sameAccount() || openingStation->health() != Result::Ok)) return Result::Denied;
  auto* g = catalog_.find(media.ref);
  if (!station && (!g || media.locator != g->path())) return Result::Denied;
  void* mem = psram(sizeof(Run) + (station ? 0 : sizeof(LocalDecoder)));
  if (!mem) return Result::NoSpace;
  auto& r = *(active_ = new (mem) Run);
  if (station) {
    r.station = openingStation;
    r.station->retain();
  }
  if (!station) r.decoder = new (&r + 1) LocalDecoder;
  r.grant = g;
  r.startMs = ms;
  r.run = run;
  auto failed = [&](Result why) {
    close();
    return why;
  };
  Result rc = Result::Ok;
  if (!station) {
    rc = catalog_.openChecked(*g, r.file);
    if (rc != Result::Ok) return failed(rc);
    rc = r.decoder->open(r, g->stamp.size, formatOf(media.locator), ms, g->anchor);
    if (rc != Result::Ok) return failed(rc);
  }
  auto& audio = voice::voiceAudio();
  if (bt::mode() == bt::Mode::Speaker || audio.legacyReserved()) return failed(Result::Busy);
  if (!audio.begin(purpose)) return failed(audio.legacyReserved() ? Result::Busy : Result::NotReady);
  r.lease = true;
  r.outRate = audio.sampleRate();
  if (r.outRate < 8000 || r.outRate > 48000) return failed(Result::Unsupported);
  r.headset = audio.headsetRoute();
  r.observedAt = bobo::os::now_us_i64();
  // No Playing ticket for a silent decoder stub, a truncated first block, failed TX task or dead bus.
  const auto deadline = r.observedAt + 500000;
  while (!r.delivered && bobo::os::now_us_i64() < deadline) {
    bool ended = false;
    rc = pump(ended);
    if (rc != Result::Ok) return failed(rc);
    if (ended) return failed(Result::NotReady);
    if (!r.delivered) bobo::os::sleep_ms(4);
  }
  if (!r.delivered) return failed(Result::NotReady);
  if (g && r.decoder->durationMs()) g->duration = r.decoder->durationMs();
  route = r.headset ? PlaybackRoute::Headset : PlaybackRoute::Speaker;
  return Result::Ok;
}

Result LocalPlaybackOutput::pump(bool& ended) {
  ended = false;
  auto& r = *active_;
  auto& audio = voice::voiceAudio();
  auto admitted = [&] {
    if (!r.station) return Result::Ok;
    if (openingCancelled && openingCancelled->load()) return Result::Denied;
    return r.station->health();
  };
  if (const auto rc = admitted(); rc != Result::Ok) return rc;
  if (!audio.active() || !audio.txHealthy() ||
      (r.headset && (!bt::headsetConnected() || bt::mode() != bt::Mode::Headset)) ||
      (!r.headset && (bt::mode() == bt::Mode::Headset || bt::mode() == bt::Mode::Speaker)))
    return Result::NotReady;
  r.observe();
  // Bound both decoder lead and time per dispatch: a long playlist is not an excuse to delay revoke.
  const int64_t stopAt = bobo::os::now_us_i64() + 6000;
  while (r.submitted - r.delivered < r.outRate / 4 && !r.eof && bobo::os::now_us_i64() < stopAt) {
    if (r.at == r.count) {
      size_t n = 0;
      unsigned hz = r.decoder ? r.decoder->rate() : 0;
      const auto result = r.station ? r.station->pull(r.mono, chunk, n, hz) : r.decoder->read(r.mono, chunk, n);
      if (result != Result::Ok) return result;
      if (!n) {
        // No second producer/device. A starved live stream is not a completed local track.
        if (r.station && bobo::os::now_us_i64() - r.observedAt > 1000000) return Result::Io;
        r.eof = !r.station;
        break;
      }
      r.at = 0;
      if (hz < 8000 || hz > 48000) return Result::Unsupported;
      if (hz != r.inputRate) {
        r.inputRate = hz;
        r.resampler = voice::Resampler(hz, r.outRate);
      }
      if (r.outRate == hz) {
        memcpy(r.bus, r.mono, n * sizeof(int16_t));
        r.count = n;
      } else {
        r.count = r.resampler.process(r.mono, n, r.bus, sizeof(r.bus) / sizeof(r.bus[0]));
      }
    }
    if (r.count > r.at) {
      if (const auto rc = admitted(); rc != Result::Ok) return rc;  // including retained short writes
      const size_t wrote = audio.writeSpeaker(r.bus + r.at, r.count - r.at, 0, purpose);
      r.at += wrote;
      r.submitted += wrote;
      if (!wrote) break;  // retain unwritten PCM for the next tick
    }
  }
  if (r.submitted > r.delivered && bobo::os::now_us_i64() - r.observedAt > 1000000) return Result::Io;
  ended = r.eof && r.audible == r.submitted;
  return Result::Ok;
}
const char* LocalPlaybackOutput::stationTitle() const { return active_ && active_->station ? active_->station->title() : nullptr; }
uint32_t LocalPlaybackOutput::ticket() const { return active_ ? active_->run : 0; }
uint32_t LocalPlaybackOutput::positionMs() {
  if (!active_) return 0;
  auto& r = *active_;
  r.observe();
  return static_cast<uint32_t>(std::min<uint64_t>(UINT32_MAX, r.startMs + r.audible * 1000 / r.outRate));
}
uint32_t LocalPlaybackOutput::release() {
  const auto ms = positionMs();
  if (active_ && active_->grant) active_->grant->anchor = active_->decoder->anchorAt(ms);
  close();
  return ms;
}
void LocalPlaybackOutput::close() {
  if (!active_) return;
  if (active_->station) active_->station->silence();
  if (active_->lease) voice::voiceAudio().end(purpose);
  if (active_->station) active_->station->drop();
  if (active_->decoder) active_->decoder->~LocalDecoder();
  active_->~Run();  // close the exact checked file, even after partial initialization
  bobo::mem::free(active_);
  active_ = nullptr;
}
}  // namespace bobo::audio::playback
