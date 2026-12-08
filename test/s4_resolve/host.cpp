// Run with run.sh. Exercise the real resolver, cloud transaction, URL policy, HTTP parser
// and Wire. Only the radio, TLS backend, account state and fallible exchange allocation are fake.
#include <http_parser.h>

#include <atomic>
#include <cassert>
#include <memory>
#include <mutex>
#include <string>

#include "../s4_radio/platform.h"
#include "network/BoBoCloudOrigin.h"
#include "media/RadioWire.h"
#include "media/ResolvedSource.h"
#include "network/BoBoCloud.h"

namespace bobocloud {
std::mutex netMutex, stateMutex;
std::atomic<uint32_t> accountGen{1};
std::atomic<bool> busy{false};
Status state;
std::string token;
bool tokenLoaded;
constexpr unsigned WIFI_WAIT_MS = 15000;
}  // namespace bobocloud
int leases;
void (*onJoin)();
bool allowWifi;
namespace bobo::net {
struct Lease {
  Lease(bool, bool user) { assert(user); ++leases; }
  bool wait(unsigned) {
    if (onJoin) onJoin();
    return allowWifi;
  }
};
struct Transfer {
  ~Transfer() {}
};
}  // namespace bobo::net
namespace bobo::time {
unsigned millis() { return sim::p.ms; }
}
void (*onDelay)();
namespace bobo::os {
void sleep_ticks(unsigned ticks) {
  sim::p.ms += ticks * 10;
  if (onDelay) onDelay();
}
}  // namespace bobo::os
template <class T>
auto makeUniqueNoThrow() {
  return std::unique_ptr<T>(sim::p.noMem ? nullptr : new (std::nothrow) T());
}
namespace support {
void wipe(void* p, size_t n) { memset(p, 0, n); }
}  // namespace support
namespace bobocloud {
#include "cloud-transaction.inc"
}

using bobo::svc::Result;
using media::sources::Resolved;
using std::string;
using namespace bobocloud;
const string radioId = "radio.0-sample_1", episodeId = "episode." + string(64, 'b');
const string url = "https://audio.example.org/Sample/live_v2~1";
string body(const string& id, const string& u = url, const string& codec = "mp3") {
  return "{\"url\":\"" + u + "\",\n\"id\": \"" + id + "\", \"codec\":\"" + codec + "\"}\r\n";
}
string response(const string& bytes) {
  return "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(bytes.size()) +
         "\r\n\r\n" + bytes;
}
void reset(const string& bytes = body(radioId)) {
  sim::reset();
  sim::p.host = "resolve.example.test";
  sim::p.wire = response(bytes);
  sim::p.fragment = 7;
  accountGen = 19;
  state = {};
  state.liveOwnerId = state.registered = state.bound = state.lastCheckinOk = tokenLoaded = true;
  state.ownerId = "fixture";
  token = "bobo_dev_offline_placeholder";
  allowWifi = true;
  leases = 0;
  busy = false;
  onJoin = nullptr;
}
void run(const string& id, Result expected, const string& expectedUrl = url) {
  Resolved out{"previous", "previous"};
  out.url.reserve(512);
  out.host.reserve(253);
  assert(media::sources::resolve(id, 19, out) == expected);
  if (expected == Result::Ok) {
    assert(out.url == expectedUrl && out.host == expectedUrl.substr(8, expectedUrl.find('/', 8) - 8));
    assert(sim::p.writes == 1 && sim::p.dns == 1);
    assert(sim::p.request ==
           "GET /api/device/v1/media/resolve?id=" + id +
               " HTTP/1.1\r\nHost: resolve.example.test\r\nAuthorization: Bearer "
               "bobo_dev_offline_placeholder\r\nAccept: application/json\r\nConnection: close\r\n\r\n");
    assert(out.url.find(token) == string::npos);
  } else
    assert(out.url.empty() && out.host.empty());
  assert(sim::p.sockets == 0);
}
void invalidJson(const string& s) {
  reset(s);
  run(radioId, Result::Invalid);
}
int main(int argc, char** argv) {
  assert(argc == 2 && origin::configured);
  reset();
  if (string(argv[1]) == "unlisted") {
    // Even a live account may not send a bearer to a configured but unlisted origin.
    run(radioId, Result::Denied);
    assert(!leases && !sim::p.dns && !sim::p.writes);
    puts("s4_resolve: unlisted fixture denied before Wi-Fi/DNS/write");
    return 0;
  }
  run(radioId, Result::Ok);
  for (const auto& id : {episodeId, "radio." + string(48, 'z')}) {
    reset(body(id));
    run(id, Result::Ok);
  }
  const auto fullUrl = url + string(512 - url.size(), 'm');
  reset(body(radioId, fullUrl));
  run(radioId, Result::Ok, fullUrl);
  for (const auto& id :
       std::vector<string>{"", "show.a", "radio.", "radio._z", "radio.Upper", "radio.a/b", "radio.a&id=x", "radio.a%20",
                           "radio." + string(49, 'a'), "episode." + string(64, 'F'), episodeId.substr(1),
                           episodeId + "a", string("radio.a\0x", 9), url}) {
    reset();
    run(id, Result::Invalid);
    assert(!leases && !sim::p.dns);
  }
  for (int i = 0; i < 8; ++i) {
    reset();
    if (!i) state.registered = false;
    if (i == 1) state.bound = false;
    if (i == 2) state.lastCheckinOk = false;
    if (i == 3) state.ownerId.clear();
    if (i == 4) token.clear();
    if (i == 5) tokenLoaded = false;
    if (i == 6) ++accountGen;
    if (i == 7) accountGen = 0;
    run(radioId, Result::Denied);
    assert(!leases && !sim::p.dns);
  }
  reset();
  state.liveOwnerId = false;
  run(radioId, Result::Denied);
  assert(!leases && !sim::p.dns);
  reset();
  onJoin = [] { ++accountGen; };
  run(radioId, Result::Denied);
  assert(!sim::p.dns);
  reset();
  allowWifi = false;
  run(radioId, Result::Io);
  assert(!sim::p.writes);
  reset();
  busy = true;
  run(radioId, Result::Busy);
  assert(!sim::p.writes);
  reset();
  sim::p.noMem = true;
  run(radioId, Result::NoSpace);
  assert(!sim::p.writes);
  for (const auto& t : {token + "\r\nX-Bad: 1", "bobo_dev_" + string(300, 'x'), string("bobo_at_other")}) {
    reset();
    token = t;
    run(radioId, Result::Denied);
    assert(!sim::p.dns);
  }
  reset();
  sim::p.onHandshake = [] { ++accountGen; };
  run(radioId, Result::Denied);
  assert(!sim::p.writes);
  reset();
  sim::p.onHandshake = [] { state.bound = false; };
  run(radioId, Result::Denied);
  assert(!sim::p.writes);
  reset();
  sim::p.epoch = 0;
  run(radioId, Result::NotReady);
  assert(!sim::p.writes);
  for (int i = 0; i < 6; ++i) {
    reset();
    if (!i) sim::p.verify = 1;
    if (i == 1) sim::p.noCert = true;
    if (i == 2) sim::p.issuer.valid_to.year = 2025;
    if (i == 3) sim::p.actual = "8.8.4.4";
    if (i == 4) sim::p.answers = {"127.0.0.1"};
    if (i == 5) sim::p.handshake = -1;
    run(radioId, Result::Denied);
    assert(!sim::p.writes);
  }
  for (int code : {301, 302, 307, 308, 401, 403, 404, 429, 503}) {
    reset();
    sim::p.wire = "HTTP/1.1 " + std::to_string(code) +
                  " status\r\nLocation: https://other.example.org/\r\nContent-Length: 0\r\n\r\n";
    run(radioId, code == 404   ? Result::NotFound
                 : code == 429 ? Result::Busy
                 : code == 503 ? Result::Io
                               : Result::Denied);
    assert(sim::p.writes == 1 && sim::p.dns == 1);
  }
  reset();
  sim::p.wire.pop_back();
  run(radioId, Result::Io);
  reset();
  sim::p.want = true;
  onDelay = [] {
    ++accountGen;
    sim::p.want = false;
    onDelay = nullptr;
  };
  run(radioId, Result::Denied);
  assert(sim::p.writes == 1);  // revoked during reply, never publish
  reset();
  sim::p.want = true;
  run(radioId, Result::Io);
  reset();
  sim::p.wire = "HTTP/1.1 200 OK\r\n\r\n" + body(radioId);
  run(radioId, Result::Invalid);
  reset();
  sim::p.wire = "HTTP/1.1 200 OK\r\nX: " + string(8200, 'a') + "\r\n\r\n";
  run(radioId, Result::Invalid);
  invalidJson(string(1025, ' '));
  const auto json = body(radioId);
  char hex[20];
  snprintf(hex, sizeof hex, "%zx", json.size());
  reset();
  sim::p.wire = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n" + string(hex) + "\r\n" + json + "\r\n0\r\n\r\n";
  run(radioId, Result::Ok);
  sim::p.wire.erase(sim::p.wire.size() - 2);
  run(radioId, Result::Io);
  reset();
  sim::p.wire = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n401\r\n" + string(1025, ' ') + "\r\n0\r\n\r\n";
  run(radioId, Result::Invalid);
  for (const char* s : {"", "{}", "[]", "null", "{\"id\":null}", "{id:1}", "{\"codec\":\"mp3\"}"}) invalidJson(s);
  for (const string& bad :
       {json + "{}", json + string("\0", 1), json.substr(0, 12), "{\"id\":\"other\"," + json.substr(1),
        "{\"extra\":\"\"," + json.substr(1), body("radio.other"), body(radioId, url + "\\u0000")})
    invalidJson(bad);
  reset(body(radioId, url, "aac"));
  run(radioId, Result::Unsupported);
  for (const char* s : {"http://a.co/one", "https://A.co/x", "https://user@a.co/x", "https://a.co:443/x",
                        "https://a.co/x?x=1", "https://a.co/x#f", "https://a.co/x%2fsub", "https://a.co/x/../y",
                        "https://a.co//y", "https://a.co/abc.", "https://a.co/", "https://single/x", "https://.co/x",
                        "https://bad-.co/x", "https://127.0.0.1/x", "https://[::1]/x"})
    invalidJson(body(radioId, s));
  invalidJson(body(radioId, fullUrl + "a"));
  invalidJson(body(radioId, "https://" + string(64, 'a') + ".co/x"));
  reset(body(radioId, "https://xn--sample.co/x"));
  run(radioId, Result::Unsupported);
  const string chars = "https://a.co/A0z-._~b/sub/MP3";
  reset(body(radioId, chars));
  run(radioId, Result::Ok, chars);
  for (const char* s : {"https://a.local/x", "https://a.internal/x", "https://a.onion/x", "https://a.invalid/x"}) {
    reset(body(radioId, s));
    run(radioId, Result::Denied);
  }
  reset(body(radioId, fullUrl));
  media::sources::FixedResolved fixed{};
  assert(media::sources::resolve(radioId, 19, fixed) == Result::Ok);
  assert(fullUrl == fixed.url && string(fixed.host) == "audio.example.org");
  ++accountGen;
  assert(media::sources::resolve(radioId, 19, fixed) == Result::Denied && !fixed.url[0] && !fixed.host[0]);
  reset();
  Resolved small{};
#ifdef __cpp_exceptions
  assert(media::sources::resolve(radioId, 19, small) == Result::Ok);
#else
  assert(media::sources::resolve(radioId, 19, small) == Result::NoSpace && small.url.empty() && small.host.empty());
#endif
  puts("s4_resolve: offline transaction, TLS admission and response cases passed");
}
