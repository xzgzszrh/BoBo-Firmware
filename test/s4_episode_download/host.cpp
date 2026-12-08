#include "media/EpisodeCache.h"
#include "media/EpisodeDownload.h"
#include "media/ResolvedSource.h"

#include <fstream>
#include <iostream>
#include <iterator>

using namespace media::podcast;
using bobo::svc::Result;
namespace {
std::atomic<bool> cancelled{false};
const std::string id = "episode." + std::string(64, 'a'), other = "episode." + std::string(64, 'b');
std::string tone, codec = "mp3", url = "https://audio.example.org/file.mp3";
const std::string root = "/.bobo/episodes/", prefix = "HTTP/1.1 200 OK\r\nContent-Type: audio/mpeg\r\n";
void serve(const std::string& body) { sim::p.wire = prefix + "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body; }
Result download(const std::string& s = id) { return downloadEpisode(s, fake::generation, cancelled); }
Result verify(VerifiedEpisode& out, const std::string& s = id) {
  return verifyCachedEpisode(bobocloud::accountKey(), s, fake::generation, cancelled, out);
}
void balanced() {
  assert(!sim::p.sockets && !sim::p.allocations && fake::opens == fake::closes);
}
std::array<uint8_t, 32> hash(const std::string& content) {
  crypto::Sha256 sha;
  std::array<uint8_t, 32> h;
  assert(sha.update(content.data(), content.size()) && sha.finish(h.data()));
  return h;
}
}  // namespace
// Only the fixed-origin cloud exchange is doubled; exercise the production resolver response parser.
bobo::svc::Result bobocloud::requestMediaSource(const std::string& s, uint32_t g, media::sources::detail::Destination out) {
  ++fake::resolveCalls;
  assert(g == fake::generation && fake::confirmed && !fake::owner.empty());
  return media::sources::detail::decode(s, "{\"id\":\"" + s + "\",\"url\":\"" + url + "\",\"codec\":\"" + codec + "\"}", out);
}
namespace {
void transaction() {
  VerifiedEpisode out;
  fake::put(root + "e0.part", "foreign temp");
  fake::put(root + "e1.mp3", "foreign bytes");
  fake::put("/Music/mine.mp3", "mine");
  assert(verify(out) == Result::NotFound && !out.path[0]);
  assert(downloadEpisode(id, fake::generation + 1, cancelled) == Result::Denied);
  fake::confirmed = false;
  assert(download() == Result::Denied && verify(out) == Result::Denied);
  fake::confirmed = true;
  for (const auto& s : {url, std::string("/Music/a.mp3"), std::string("radio.a"), id + "/../x", id + '\0'})
    assert(download(s) == Result::Invalid);
  assert(!fake::resolveCalls && !sim::p.dns && !fake::wifiCalls);
  serve(tone);
  sim::p.fragment = 1;
  assert(download() == Result::Ok);
  assert(sim::p.request == "GET /file.mp3 HTTP/1.1\r\nHost: audio.example.org\r\nAccept: audio/mpeg\r\nConnection: close\r\n\r\n");
  fake::online = false;
  assert(download() == Result::Ok && verify(out) == Result::Ok);
  assert(fake::resolveCalls == 1 && fake::wifiCalls == 1 && sim::p.writes == 1);
  assert(out.bytes == tone.size() && out.sha256 == hash(tone) && out.path == root + "e2.mp3");
  const auto path = std::string(out.path);
  {
    HalFile file;
    assert(openVerifiedEpisode("id:A", id, fake::generation, cancelled, file, out) == Result::Ok);
    fake::put(path, std::string(tone.size(), 'x')); // same path now names different bytes
    char first[4];
    assert(file.read(first, 4) == 4 && !memcmp(first, tone.data(), 4)); // exact handle, rewound
    assert(openVerifiedEpisode("id:A", id, fake::generation, cancelled, file, out) == Result::Invalid);
  }
  assert(verify(out) == Result::Invalid && !out.path[0] && !out.bytes);
  const auto previous = fake::nvs;
  fake::online = true;
  // All these failures keep the same committed receipt and do not unlink foreign or old data.
  for (int fault = 0; fault < 9; ++fault) {
    sim::p.noMem = fault == 0;
    fake::shortWrite = fault == 1;
    fake::badClose = fault == 2;
    fake::badFlush = fault == 3;
    fake::renameFault = fault == 4;
    fake::onWrite = [fault]() { if (fault == 5) cancelled = true; if (fault == 6) ++fake::generation; };
    fake::noFlash = fault == 7;
    fake::commitFault = fault == 8;
    assert(download() != Result::Ok && fake::nvs == previous);
    balanced();
    cancelled = false;
    assert(fake::disk.find(root + "e3.part") == fake::disk.end());
    assert(fake::disk.at(root + "e0.part")->bytes == "foreign temp" && fake::disk.at(path)->bytes[0] == 'x');
  }
  fake::onWrite = {}; fake::commitFault = false;
  assert(download() == Result::Ok && verify(out) == Result::Ok && out.path != path && fake::nvs.size() == 1);
  fake::confirmed = false;
  assert(verify(out) == Result::Denied);
  fake::confirmed = true;
  fake::owner = "B"; ++fake::generation;
  assert(verify(out) == Result::NotFound && !out.path[0]);
  assert(verifyCachedEpisode("id:A", id, fake::generation, cancelled, out) == Result::Denied);
  fake::owner = "A"; ++fake::generation;
  assert(verify(out, other) == Result::NotFound);
  fake::nvs.clear(); // SD copied intact to a device without the internal receipts
  assert(verify(out) == Result::NotFound && !out.path[0]);
  assert(fake::disk.at("/Music/mine.mp3")->bytes == "mine" && fake::disk.at(root + "e1.mp3")->bytes == "foreign bytes");
}
void protocol() {
  for (std::string response : {
         prefix + "\r\n" + tone, prefix + "Content-Length: 0\r\n\r\n", prefix + "Content-Length: 33554433\r\n\r\n",
         prefix + "Content-Length: 45\r\nContent-Length: 45\r\n\r\n", prefix + "Transfer-Encoding: chunked\r\n\r\n",
         prefix + "Content-Length: 2\r\n\r\nxxx", prefix + std::string(5000, 'x'),
         prefix + "Content-Length: 900000\r\n\r\n" + tone,
         std::string("HTTP/1.1 302 Found\r\nLocation: https://other.tld/a\r\n\r\n"),
         std::string("HTTP/1.1 200 OK\r\nContent-Type: audio/aac\r\nContent-Length: 4\r\n\r\nxxxx")}) {
    sim::p.wire = std::move(response);
    assert(download() != Result::Ok && fake::nvs.empty() && fake::disk.empty());
  }
  for (const auto& body : {std::string("#EXTM3U\nfile.mp3"), tone.substr(0, tone.size()-1), tone + "junk", std::string("ID3\x04\x00\x00\x7f\x7f\x7f\x7f", 10)}) {
    serve(body); assert(download() != Result::Ok && fake::nvs.empty() && fake::disk.empty());
  }
  serve(tone);
  sim::p.fragment = 1;
  sim::p.wire += 'x'; // excess in a separately delivered TLS record after the declared body
  assert(download() == Result::Invalid && fake::nvs.empty() && fake::disk.empty());
  serve(tone);
  sim::p.fragment = 2048;
  sim::p.want = true;
  assert(download() == Result::Io && sim::p.ms == 6000);
  sim::p.want = false;
  const auto sent = sim::p.writes;
  sim::p.actual = "8.8.4.4";
  assert(download() == Result::Denied && sim::p.writes == sent);
  sim::p.actual = "8.8.8.8"; sim::p.verify = 9;
  assert(download() == Result::Denied && sim::p.writes == sent);
  sim::p.verify = 0; sim::p.answers = {"8.8.8.8", "10.1.2.3"};
  assert(download() == Result::Denied && sim::p.writes == sent);
  sim::p.answers = {"8.8.8.8"};
  sim::p.onHandshake = [] { cancelled = true; };
  assert(download() == Result::Denied && sim::p.writes == sent);
  cancelled = false; sim::p.onHandshake = [] { ++fake::generation; };
  assert(download() == Result::Denied && sim::p.writes == sent);
  sim::p.onHandshake = [] { sim::p.ms += 240000; };
  assert(download() == Result::Io && sim::p.writes == sent);
  sim::p.onHandshake = nullptr;
  codec = "aac";
  assert(download() == Result::Unsupported && sim::p.writes == sent);
  codec = "mp3"; url = "https://audio.local/file.mp3";
  assert(download() != Result::Ok && sim::p.writes == sent);
}
void space() {
  serve(tone);
  fake::free = 0;
  assert(download() == Result::NoSpace && fake::nvs.empty());
  fake::free = 1ull << 32;
  fake::put(root + "e7.part", "foreign");
  fake::disk.at(root + "e7.part")->reported = 128u << 20;
  assert(download() == Result::NoSpace && fake::nvs.empty());
  fake::disk.clear();
  for (int i = 0; i < 8; ++i) fake::put(root + "e" + std::to_string(i) + ".part", "mine");
  assert(download() == Result::NoSpace && fake::nvs.empty() && fake::disk.size() == 8);
  fake::disk.clear();
  // Four maximum receipts on the previous card. Swapping to an empty card is not a quota refund.
  for (unsigned i = 0; i < 4; ++i) {
    cache::Receipt r{hash(std::to_string(i)), hash(tone), cache::kFileLimit, i};
    fake::nvs["ep1r" + std::to_string(i)].assign(reinterpret_cast<const char*>(&r), sizeof(r));
  }
  assert(download() == Result::NoSpace && fake::disk.empty() && fake::nvs.size() == 4);
  fake::nvs.clear();
  // Model a commit with an indeterminate return: if the new NVS key did land it refers only
  // to a complete, verified, immutable file. No destructive rollback on ambiguous error.
  fake::commitFault = fake::ambiguousCommit = true;
  assert(download() == Result::Io);
  VerifiedEpisode out;
  assert(verify(out) == Result::Ok && out.sha256 == hash(tone));
  fake::nvs.begin()->second.pop_back();
  assert(verify(out) == Result::Io && !out.path[0] && download() == Result::Io);
}
void fence(const std::string& which) {
  serve(tone);
  if (which == "fence-setup") {
    sim::p.onHandshake = [] { revokeEpisodeIO(); assert(episodeCardIdle()); };
    assert(download() == Result::Denied && !sim::p.writes);
  } else if (which == "fence-body") {
    sim::p.fragment = 32;
    fake::onCreate = [] { sim::p.want = true; };
    fake::onTick = [] { revokeEpisodeIO(); assert(!episodeCardIdle()); };
    assert(download() == Result::Denied && sim::p.ms == 1 && fake::nvs.empty() && fake::disk.empty());
  } else {
    assert(download() == Result::Ok);
    fake::onRead = [] { revokeEpisodeIO(); assert(!episodeCardIdle()); };
    HalFile f;
    VerifiedEpisode out;
    assert(openVerifiedEpisode("id:A", id, fake::generation, cancelled, f, out) == Result::Denied && !f && !out.path[0]);
  }
  assert(episodeCardIdle());
  int cardCalls = fake::cardCalls;
  VerifiedEpisode out;
  assert(download() == Result::Denied && verify(out) == Result::Denied && fake::cardCalls == cardCalls);
}
}  // namespace
int main(int argc, char** argv) {
  assert(argc == 3);
  sim::reset();
  std::ifstream f(argv[2], std::ios::binary);
  tone.assign(std::istreambuf_iterator<char>(f), {}); assert(tone.size() > 512);
  // Keep the real fixture's initial ID3 header once; repeat the elementary stream across SD pages.
  assert(tone.compare(0, 3, "ID3") == 0);
  size_t tag = 0;
  for (size_t i = 6; i < 10; ++i) tag = tag * 128 + uint8_t(tone[i]);
  const auto elementary = tone.substr(10 + tag);
  assert(!elementary.empty());
  while (tone.size() <= 3 * cache::kChunk) tone += elementary;
  const std::string test = argv[1];
  if (test == "transaction") transaction();
  else if (test == "protocol") protocol();
  else if (test == "space") space();
  else fence(test);
  balanced();
  std::cout << "PASS " << test << '\n';
}
