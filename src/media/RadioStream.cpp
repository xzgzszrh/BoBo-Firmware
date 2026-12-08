#include "RadioStream.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <new>

#include "../../app-sdk/apps/music/src/third_party/minimp3/minimp3.h"  // implementation linked once by LocalDecoder.cpp
#include "RadioProtocol.h"
#include "RadioWire.h"

namespace media::radio {
namespace {
constexpr size_t kRing = 32 * 1024, kRead = 2048;
constexpr uint32_t kIdleMs = 8000, kHeadersMs = 6000, kSinkMs = 3000;
constexpr uint32_t backoff[] = {1000, 3000};  // per explicit run, NOT reset by a successful read

enum class Phase { Connect, Headers, Body, Drain, Backoff };
struct Ring {
  uint8_t data[kRing];
  size_t head = 0, used = 0;
  void push(const uint8_t* src, size_t n) {
    const size_t tail = (head + used) % kRing, first = std::min(n, kRing - tail);
    memcpy(data + tail, src, first);
    memcpy(data, src + first, n - first);
    used += n;
  }
  void peek(uint8_t* dst, size_t n) const {
    const size_t first = std::min(n, kRing - head);
    memcpy(dst, data + head, first);
    memcpy(dst + first, data, n - first);
  }
  void consume(size_t n) {
    head = (head + n) % kRing;
    used -= n;
  }
};
}  // namespace

struct Stream::Run {
  uint32_t id;
  MediaRef ref;
  SystemOutput& out;
  Codec codec;
  Run(uint32_t id, MediaRef ref, SystemOutput& out, Codec codec) : id(id), ref(ref), out(out), codec(codec) {}
  detail::Wire wire;
  Phase phase = Phase::Connect;
  unsigned retries = 0, hz = 0, emptyFrames = 0;
  uint32_t since = 0, lastWrite = 0;
  uint64_t remaining = 0;
  size_t headerSize = 0, skipped = 0, pcmAt = 0, pcmEnd = 0;
  bool primed = false, synced = false, blocked = false;
  char host[254], request[896], headers[4096];
  size_t requestSize = 0;
  Ring ring;
  uint8_t input[kRead], frame[8192];  // 13-bit ADTS frame length (MP3 maximum is smaller)
  mp3dec_t decoder{};
  int16_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];

  Result retry() {
    wire.close();
    if (!out.allowReconnect() || retries == sizeof(backoff) / sizeof(*backoff)) return Result::Io;
    ++retries;
    since = detail::clockMs();
    phase = Phase::Backoff;
    // A new GET is a new elementary stream; never splice partial frames, PCM or bit reservoirs.
    ring.head = ring.used = pcmAt = pcmEnd = headerSize = skipped = 0;
    emptyFrames = 0;
    primed = synced = blocked = false;
    mp3dec_init(&decoder);
    return Result::Ok;
  }

  Result open() {
    auto rc = wire.open(host);
    if (rc == Result::Busy) return Result::Ok;  // yield while TLS handshake is in progress
    if (rc == Result::Io) return retry();
    if (rc != Result::Ok) return rc;
    rc = wire.send(request, requestSize, out, id, ref);
    if (rc == Result::Io) return retry();
    if (rc != Result::Ok) return rc;
    since = detail::clockMs();
    phase = Phase::Headers;
    return Result::Ok;
  }

  void drain() {
    wire.close();
    phase = Phase::Drain;
  }
  Result receive() {
    if (phase == Phase::Drain) return Result::Ok;
    if (phase == Phase::Headers && detail::clockMs() - since >= kHeadersMs) return retry();
    const size_t cap = std::min(sizeof(input), kRing - ring.used);
    if (!cap) {
      since = detail::clockMs();
      return Result::Ok;
    }
    size_t n = 0;
    const auto rc = wire.read(input, cap, n);
    if (rc == Result::Busy) {
      if (phase == Phase::Body && detail::clockMs() - since >= kIdleMs) drain();
      return Result::Ok;
    }
    if (rc != Result::Ok && rc != Result::Io) return rc;
    if (rc == Result::Io || !n) {
      if (!out.allowReconnect()) return Result::Io;  // fail closed; no stale PCM across a lost live connection
      if (phase == Phase::Headers) return retry();
      drain();
      return Result::Ok;
    }
    if (n > cap) return Result::Invalid;
    size_t at = 0;
    while (phase == Phase::Headers && at < n) {
      if (headerSize == sizeof(headers)) return Result::Invalid;
      headers[headerSize++] = static_cast<char>(input[at++]);
      if (headerSize >= 4 && !memcmp(headers + headerSize - 4, "\r\n\r\n", 4)) {
        const auto result = detail::response({headers, headerSize}, codec, remaining);
        if (result != Result::Ok) return result;
        phase = Phase::Body;
      }
    }
    if (phase == Phase::Body) {
      since = detail::clockMs();
      const size_t count = n - at;
      if (count > remaining) return Result::Invalid;
      ring.push(input + at, count);
      if (remaining != UINT64_MAX && !(remaining -= count)) drain();
    }
    return Result::Ok;
  }

  Result waitSink(bool progress) {
    const auto now = detail::clockMs();
    if (!blocked || progress) lastWrite = now;
    blocked = !progress;
    return blocked && now - lastWrite >= kSinkMs ? Result::Busy : Result::Ok;
  }
  Result output() {
    // Give a live station a small jitter cushion on each new connection, but drain a short final
    // response immediately. A slow/paused sink cannot grow the ring or overwrite unread audio.
    if (!primed && phase != Phase::Drain && ring.used < 4096) return Result::Ok;
    primed = true;
    unsigned scan = 0;
    for (unsigned work = 0; work < 6; ++work) {
      if (pcmAt != pcmEnd) {
        size_t written = 0;
        const size_t count = pcmEnd - pcmAt;
        const auto rc = out.pcm(id, hz, pcm + pcmAt, count, written);
        if (rc != Result::Ok) return rc;
        if (written > count) return Result::Invalid;
        pcmAt += written;
        if (pcmAt != pcmEnd) return waitSink(written != 0);
        blocked = false;
      }
      uint8_t h[7];
      size_t n = 0;
      while (ring.used >= sizeof(h)) {
        ring.peek(h, sizeof(h));
        n = detail::frameLength(codec, h);
        if (n) break;
        if (synced || ++skipped > 16384) return Result::Invalid;
        ring.consume(1);  // stations may start mid-frame; bound both search work and discarded bytes
        if (++scan >= 512) return Result::Ok;
      }
      if (!n || n > ring.used) return phase == Phase::Drain ? retry() : Result::Ok;
      ring.peek(frame, n);
      if (codec == Codec::Adts) {
        const auto rc = out.adts(id, retries, frame, n);
        if (rc == Result::Busy) return waitSink(false);
        if (rc != Result::Ok) return rc;
        blocked = false;
      } else {
        mp3dec_frame_info_t info{};
        const int samples = mp3dec_decode_frame(&decoder, frame, int(n), pcm, &info);
        if (info.layer != 3 || info.frame_bytes != int(n) || info.frame_offset || info.hz < 8000 || info.hz > 48000 ||
            (info.channels != 1 && info.channels != 2) || samples < 0 || samples > 1152)
          return Result::Invalid;
        if (!samples && ++emptyFrames > 12) return Result::Invalid;  // allow finite bit-reservoir priming
        if (samples) emptyFrames = 0;
        hz = unsigned(info.hz);
        if (info.channels == 2)
          for (int i = 0; i < samples; ++i) pcm[i] = int16_t((int(pcm[i * 2]) + pcm[i * 2 + 1]) / 2);
        pcmAt = 0;
        pcmEnd = size_t(samples);
      }
      ring.consume(n);
      synced = true;
    }
    return Result::Ok;
  }
  Result step() {
    const auto permit = out.permit(id, ref);
    if (permit != Result::Ok) return permit;
    if (phase == Phase::Backoff) {
      if (detail::clockMs() - since < backoff[retries - 1]) return Result::Ok;
      phase = Phase::Connect;
    }
    if (phase == Phase::Connect) return open();
    const auto rc = receive();
    return rc == Result::Ok && (phase == Phase::Body || phase == Phase::Drain) ? output() : rc;
  }
};

Stream::~Stream() {
  if (active_) stop(active_->id);
}
void Stream::stop(uint32_t run) {
  if (!active_ || active_->id != run) return;
  active_->wire.close();
  active_->~Run();
  detail::deallocate(active_);
  active_ = nullptr;
}
Result Stream::start(uint32_t run, const PlaybackMedia& grant, Codec codec, SystemOutput& output) {
  if (active_) return Result::Busy;
  if (!run || (codec != Codec::Mp3 && codec != Codec::Adts)) return Result::Invalid;
  detail::View host, path;
  auto rc = detail::endpoint(grant, host, path);
  if (rc != Result::Ok) return rc;
  rc = output.permit(run, grant.ref);
  if (rc != Result::Ok) return rc;
  if (codec == Codec::Adts && !output.acceptsAdts()) return Result::Unsupported;
  void* mem = detail::allocate(sizeof(Run));
  if (!mem) return Result::NoSpace;
  auto& r = *(active_ = new (mem) Run(run, grant.ref, output, codec));
  memcpy(r.host, host.data(), host.size());
  r.host[host.size()] = 0;
  const int n = snprintf(r.request, sizeof(r.request),
                         "GET %.*s HTTP/1.0\r\nHost: %s\r\nAccept: %s\r\nIcy-MetaData: 0\r\nConnection: close\r\n\r\n",
                         int(path.size()), path.data(), r.host,
                         codec == Codec::Mp3 ? "audio/mpeg" : "audio/aac, audio/aacp, audio/vnd.dlna.adts");
  if (n <= 0 || size_t(n) >= sizeof(r.request)) {
    stop(run);
    return Result::Invalid;
  }
  r.requestSize = size_t(n);
  mp3dec_init(&r.decoder);
  return Result::Ok;
}
Result Stream::pump(uint32_t run) {
  if (!active_ || active_->id != run) return Result::NotFound;
  const auto rc = active_->step();
  if (rc != Result::Ok) stop(run);
  return rc;
}
}  // namespace media::radio
