#include <atomic>
#include <fstream>
#include <iostream>
#include <iterator>
#include <thread>

#include "audio/LocalDecoder.h"
#include "media/RadioPcmPipe.h"
#include "media/RadioProtocol.h"
#include "platform.h"

using namespace media::radio;
using bobo::svc::MediaKind;
using sim::p;
constexpr PlaybackMedia grant{MediaKind::Https, "https://audio.example.org/live/station", "audio.example.org", 27};
constexpr auto ok = Result::Ok;
struct Capture : SystemOutput {
  bool allow = true, stall = false;
  std::vector<unsigned> epochs;
  std::string bytes;
  Result permit(uint32_t run, MediaRef ref) override { return allow && run == 1 && ref == 27 ? ok : Result::Denied; }
  bool acceptsAdts() const override { return true; }
  Result pcm(uint32_t, unsigned, const int16_t*, size_t, size_t&) override {
    assert(false);
    return Result::Invalid;
  }
  Result adts(uint32_t run, unsigned epoch, const uint8_t* data, size_t len) override {
    assert(run == 1 && allow);
    if (stall) return Result::Busy;
    epochs.push_back(epoch);
    bytes.append(reinterpret_cast<const char*>(data), len);
    return ok;
  }
};
std::string adts(unsigned n, int marker = 77) {
  assert(n >= 8 && n <= 8191);
  std::string s(n, char(marker));  // valid frame boundaries, intentionally NOT a decodable AAC payload
  const uint8_t h[]{255, 241, 80, uint8_t(128 | (n >> 11)), uint8_t(n >> 3), uint8_t((n << 5) | 31), 252};
  memcpy(s.data(), h, 7);
  return s;
}
std::string reply(const std::string& body, bool mp3 = false, bool length = true) {
  return std::string("HTTP/1.0 200 OK\r\nContent-Type: ") + (mp3 ? "audio/mpeg" : "Audio/AAC") + "\r\n" +
         (length ? "Content-Length: " + std::to_string(body.size()) + "\r\n" : "") + "\r\n" + body;
}
void policy() {
  sim::reset();
  Stream stream;
  Capture out;
  for (const auto* url :
       {"http://audio.example.org/live", "https://other.example.org/live", "https://1.2.3.4/a",
        "https://audio.example.org./a", "https://audio.example.org:443/a", "https://audio.example.org/%61",
        "https://audio.example.org/a?key=secret", "https://u@audio.example.org/a", "https://audio.example.org/../a",
        "https://audio.example.org/a#b", "https://audio.example.org/a\r\nX: 2"}) {
    auto g = grant;
    g.locator = url;
    assert(stream.start(1, g, Codec::Mp3, out) != ok);
  }
  auto g = grant;
  g.allowedHttpsHost = "x.local";
  g.locator = "https://x.local/a";
  assert(stream.start(1, g, Codec::Mp3, out) != ok);
  g = grant;
  g.ref = 0;
  assert(stream.start(1, g, Codec::Mp3, out) != ok);
  p.noMem = true;
  assert(stream.start(1, grant, Codec::Mp3, out) == Result::NoSpace);
  p.noMem = false;
  PcmPipe noAac;
  assert(noAac.bind(1, grant.ref) == ok);
  assert(stream.start(1, grant, Codec::Adts, noAac) == Result::Unsupported);
  noAac.unbind(1);
  assert(!p.writes && !p.opened && !p.dns && !p.allocations);
  for (const char* blocked : {"0.1.2.3", "10.1.2.3", "100.127.9.9", "127.0.0.2", "169.254.169.254", "172.31.4.5",
                              "192.168.1.1", "192.0.0.9", "192.0.2.3", "192.88.99.1", "198.19.2.3", "198.51.100.1",
                              "203.0.113.9", "224.1.2.3", "239.2.3.4", "255.255.255.255", "9.10.2.191"}) {
    p.answers = {"8.8.8.8", blocked};
    assert(stream.start(1, grant, Codec::Adts, out) == ok && stream.pump(1) == Result::Denied);
    assert(!p.writes && !p.opened && !p.allocations);
  }
  for (int cause = 0; cause != 8; ++cause) {
    sim::reset();
    if (cause == 0) p.handshake = -1;
    if (cause == 1) p.verify = 4;
    if (cause == 2) p.issuer.valid_to.year = 2025;
    if (cause == 3) p.leaf.valid_from.year = 2027;
    if (cause == 4) p.noCert = true;
    if (cause == 5) p.actual = "8.8.4.4";  // mismatch despite both addresses being public
    if (cause == 6) p.epoch = 0;
    if (cause == 7)
      p.onHandshake = [] {
        p.answers = {"127.0.0.1"};
        p.actual = "127.0.0.1";
      };
    assert(stream.start(1, grant, Codec::Adts, out) == ok);
    assert(stream.pump(1) == (cause == 6 ? Result::NotReady : Result::Denied));
    assert(!p.writes && !p.sockets && !p.allocations && p.dns == (cause != 6));
  }
}
void framing() {
  for (std::string bad :
       {"HTTP/1.1 302 Found\r\nLocation: https://audio.example.org/new\r\n\r\n",
        "HTTP/1.1 301 Moved\r\nLocation: http://127.0.0.1/\r\n\r\n",
        "HTTP/1.1 206 Partial\r\nContent-Type: audio/aac\r\n\r\n",
        "HTTP/1.1 200 OK\r\nContent-Type: audio/mpeg\r\n\r\n",
        "HTTP/1.1 200 OK\r\ncontent-type: audio/aac\r\nIcy-MetaInt: 42\r\n\r\n",
        "HTTP/1.1 200 OK\r\nContent-Type: audio/aac\r\n transfer-encoding: junk\r\n\r\n",
        "HTTP/1.1 200 OK\r\nContent-Type: audio/aac\r\nTransfer-Encoding: chunked\r\n\r\n",
        "HTTP/1.1 200 OK\r\nContent-Type: audio/aac\r\nContent-Encoding: gzip\r\n\r\n",
        "HTTP/1.1 200 OK\r\nContent-Type: audio/aac\r\nContent-Length: 1\r\nContent-Length: 3\r\n\r\n",
        "HTTP/1.1 200 OK\r\nContent-Type: audio/aac\r\nContent-Length: 1\r\n\r\nab"}) {
    sim::reset();
    Stream s;
    Capture out;
    p.wire = bad;
    assert(s.start(1, grant, Codec::Adts, out) == ok && s.pump(1) == ok && s.pump(1) != ok);
    assert(p.dns == 1 && p.writes == 1 && out.bytes.empty() && !p.sockets && !p.allocations);
  }
  sim::reset();
  Stream s;
  Capture out;
  p.wire.assign(4200, 'A');
  assert(s.start(1, grant, Codec::Adts, out) == ok && s.pump(1) == ok);
  assert(s.pump(1) == ok && s.pump(1) == ok && s.pump(1) == Result::Invalid);
  sim::reset();
  p.wire = reply(std::string(20000, 'a'));
  assert(s.start(1, grant, Codec::Adts, out) == ok);
  auto rc = ok;
  for (int i = 0; i < 100 && rc == ok; ++i) rc = s.pump(1);
  assert(rc == Result::Invalid && out.bytes.empty() && p.writes == 1);
}
void flowAndRetry() {
  sim::reset();
  Capture out;
  Stream s;
  std::string frames;
  for (int i = 0; i < 145; ++i) frames += adts(443 + i * 17, i);
  p.wire = reply(frames);
  out.stall = true;
  assert(s.start(1, grant, Codec::Adts, out) == ok && !p.dns && s.pump(1) == ok);
  assert(p.request ==
         "GET /live/station HTTP/1.0\r\nHost: audio.example.org\r\nAccept: audio/aac, audio/aacp, "
         "audio/vnd.dlna.adts\r\nIcy-MetaData: 0\r\nConnection: close\r\n\r\n");
  for (int i = 0; i < 23; ++i) {
    p.ms += 5;
    assert(s.pump(1) == ok);
  }
  const auto bounded = p.at;
  assert(bounded > 32000 && bounded < 34000);
  assert(s.pump(1) == ok && p.at == bounded);
  out.stall = false;
  for (int i = 0; i < 1000 && out.bytes.size() < frames.size(); ++i) {
    ++p.ms;
    assert(s.pump(1) == ok);
  }
  assert(out.bytes == frames && out.epochs.size() == 145 && p.writes == 1);
  s.stop(1);

  sim::reset();
  out = {};
  p.ms = UINT32_MAX - 300;
  p.fragment = 3;
  const auto frame = adts(71);
  p.wire = reply(frame + frame.substr(0, 10), false, false);
  assert(s.start(1, grant, Codec::Adts, out) == ok);
  for (int i = 0; i < 3; ++i) {
    assert(s.pump(1) == ok && p.writes == i + 1 && p.dns == i + 1);
    while (p.at != p.wire.size()) assert(s.pump(1) == ok);
    const auto rc = s.pump(1);  // EOF, 10 bytes of a truncated frame must never reach next connection
    assert(out.epochs.back() == unsigned(i) && out.bytes.size() == frame.size() * (i + 1));
    if (i == 2) {
      assert(rc == Result::Io);
      break;
    }
    assert(rc == ok && !p.sockets);
    p.ms += i ? 2999 : 999;
    assert(s.pump(1) == ok && p.writes == i + 1);
    ++p.ms;
  }
  assert(s.pump(1) == Result::NotFound && p.writes == 3 && !p.allocations);

  sim::reset();
  out = {};
  p.want = true;
  assert(s.start(1, grant, Codec::Adts, out) == ok && s.pump(1) == ok);
  p.ms += 6000;
  assert(s.pump(1) == ok && !p.sockets);  // header deadline
  p.ms += 1000;
  p.answers = {"192.168.99.1"};
  assert(s.pump(1) == Result::Denied && p.dns == 2 && p.writes == 1);  // retry rechecks DNS

  sim::reset();
  p.wire = reply(frame);
  out.stall = true;
  assert(s.start(1, grant, Codec::Adts, out) == ok && s.pump(1) == ok && s.pump(1) == ok);
  p.ms += 3000;
  assert(s.pump(1) == Result::Busy && out.bytes.empty() && p.writes == 1);
}
struct MemoryFile : bobo::audio::playback::Reader {
  std::string bytes;
  bool readAt(uint64_t off, void* dst, size_t n) override {
    if (off > bytes.size() || n > bytes.size() - off) return false;
    memcpy(dst, bytes.data() + off, n);
    return true;
  }
};
void mp3(const char* tone) {
  using namespace bobo::audio::playback;
  std::ifstream file(tone, std::ios::binary);
  assert(file);
  MemoryFile f;
  f.bytes.assign(std::istreambuf_iterator<char>(file), {});
  LocalDecoder ref;
  assert(ref.open(f, f.bytes.size(), Format::Mp3, 0) == ok);
  int16_t buf[127];
  size_t n;
  unsigned hz;
  std::vector<int16_t> expected, got;
  do {
    assert(ref.read(buf, 127, n) == ok);
    expected.insert(expected.end(), buf, buf + n);
  } while (n);
  assert(expected.size() > 3 * 22050 && *std::max_element(expected.begin(), expected.end()) > 1000);
  sim::reset();
  p.fragment = 13;
  p.wire = reply(f.bytes, true);
  PcmPipe pipe;
  Stream stream;
  assert(pipe.bind(51, grant.ref) == ok && stream.start(51, grant, Codec::Mp3, pipe) == ok && !p.writes);
  for (int i = 0; got.size() < expected.size() && i < 4000; ++i) {
    assert(stream.pump(51) == ok);
    ++p.ms;
    assert(pipe.pull(51, buf, 127, n, hz) == ok && (!n || hz == 22050));
    got.insert(got.end(), buf, buf + n);
  }
  assert(got == expected && p.writes == 1);
  pipe.unbind(51);
  assert(stream.pump(51) == Result::Denied && !p.allocations);
  std::cout << "MP3: " << got.size() << " mono frames match reference PCM at 22050 Hz\n";
}
void preempt() {
  sim::reset();
  Stream s;
  PcmPipe pipe;
  assert(pipe.bind(3, grant.ref) == ok && pipe.bind(4, grant.ref) == Result::Busy);
  assert(s.start(3, grant, Codec::Mp3, pipe) == ok);
  // Schedule worker completion AFTER the engine has revoked & replaced its ticket.
  p.handshake = 0;
  assert(s.pump(3) == ok && p.dns == 1 && !p.writes);
  int16_t sample = 3;
  size_t n;
  unsigned hz;
  assert(pipe.pcm(3, 16000, &sample, 1, n) == ok && n == 1);
  std::atomic<bool> replaced{false};
  std::thread worker([&] {
    while (!replaced.load()) std::this_thread::yield();
    size_t wrote;
    assert(pipe.pcm(3, 16000, &sample, 1, wrote) == Result::Denied && !wrote);
    pipe.unbind(3);
    assert(s.pump(3) == Result::Denied);
  });
  pipe.unbind(3);
  assert(pipe.bind(3, grant.ref) == Result::Denied && pipe.bind(4, grant.ref) == ok);
  replaced = true;
  worker.join();
  assert(!p.writes && !p.sockets);
  assert(pipe.pull(4, &sample, 1, n, hz) == ok && !n);
  p.handshake = 1;
  assert(s.start(4, grant, Codec::Mp3, pipe) == ok);
  s.stop(3);
  assert(s.pump(3) == Result::NotFound && s.pump(4) == ok && p.writes == 1);
  s.stop(4);
  pipe.unbind(4);

  // A revoke during the handshake is checked before the first byte of HTTP.
  sim::reset();
  struct Late : Capture {
    Result permit(uint32_t, MediaRef) override { return p.opened ? Result::Denied : ok; }
  } late;
  assert(s.start(1, grant, Codec::Adts, late) == ok && s.pump(1) == Result::Denied && !p.writes);
}
int main(int argc, char** argv) {
  assert(argc == 2);
  policy();
  framing();
  flowAndRetry();
  mp3(argv[1]);
  preempt();
  sim::reset();
  std::cout << "radio policy, HTTP, ADTS transport, ring/backpressure, retry, PCM handoff and revoke passed (offline "
               "doubles)\n";
}
