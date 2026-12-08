// test/bobo_net_host http: bobo::net::HttpClient / bobo::net::fetch (= freeink-sdk SecureNet's header-only
// SecureHttpClient / fetchResumable, the code all three chips share) over a scripted transport.
// TLS itself is not on the host: SecureClient below is a stand-in that applies the same trust decisions as
// SecureNet/src/SecureClient.cpp (setCACert = exactly those roots, fail closed when they do not load; default =
// the bundle; host name checked unless setInsecure()) to a fake chain the scripted peer "presents". What is under
// test is that the HTTP layer above it fails closed - no request byte leaves on a refused handshake, no silent
// fallback to another trust or to http - and its timeouts, cancel, redirect and Range rules.
#include <bobo/net_http.h>

#include <cassert>
#include <cstdio>
#include <set>
#include <string>
#include <type_traits>

static_assert(std::is_same_v<bobo::net::HttpClient, freeink::SecureHttpClient>);
static_assert(std::is_same_v<bobo::net::TlsClient, freeink::SecureClient>);

// ---- SecureClient stand-in ---------------------------------------------------------------------------------
namespace {
const std::set<std::string>& bundleRoots() {  // a few of the Mozilla roots in the ESP-IDF bundle
  static const std::set<std::string> roots{"ISRG Root X1", "ISRG Root X2", "DigiCert Global Root G2",
                                           "GlobalSign Root R3"};
  return roots;
}
int handshakes = 0;
}  // namespace

namespace freeink {
SecureClient::~SecureClient() { stop(); }
void SecureClient::setCACert(const char* rootCA) {
  _rootCA = rootCA;
  _insecure = false;
}
void SecureClient::setCABundle() {
  _rootCA = nullptr;
  _insecure = false;
}
void SecureClient::setInsecure() { _insecure = true; }
bool SecureClient::abortRequested() {
  if (_shouldAbort && _shouldAbort()) _aborted = true;
  return _aborted;
}
int SecureClient::connect(IPAddress, uint16_t) { return 0; }
int SecureClient::connectWithMethod(const char*, uint16_t, void*, const char*) { return 0; }
int SecureClient::connect(const char* host, uint16_t port) {
  _aborted = false;
  _connected = false;
  if (abortRequested()) return 0;
  if (!_transport.connect(host, port)) return 0;
  if (abortRequested()) {
    _transport.stop();
    return 0;
  }
  ++handshakes;
  const Peer& peer = FakeNet::last();
  bool trusted = _insecure;
  if (!trusted) {
    if (_rootCA) {
      const std::string pem = _rootCA;
      // wolfSSL_CTX_load_verify_buffer failing = "CA load failed": fail closed, never fall back to the bundle.
      const bool loads = pem.find("-----BEGIN CERTIFICATE-----") != std::string::npos;
      trusted = loads && pem.find(peer.root) != std::string::npos;
    } else {
      trusted = bundleRoots().count(peer.root) != 0;
    }
    const std::string name = peer.certHost.empty() ? std::string(host) : peer.certHost;
    trusted = trusted && name == host;  // wolfSSL_check_domain_name
  }
  if (!trusted) {
    _transport.stop();
    return 0;
  }
  _connected = true;
  return 1;
}
size_t SecureClient::write(uint8_t b) { return _connected ? _transport.write(b) : 0; }
size_t SecureClient::write(const uint8_t* buf, size_t size) { return _connected ? _transport.write(buf, size) : 0; }
int SecureClient::available() { return _connected ? _transport.available() : 0; }
int SecureClient::read() { return _connected ? _transport.read() : -1; }
int SecureClient::read(uint8_t* buf, size_t size) { return _connected ? _transport.read(buf, size) : -1; }
int SecureClient::peek() { return _connected ? _transport.peek() : -1; }
void SecureClient::flush() {}
void SecureClient::stop() {
  _transport.stop();
  _connected = false;
}
uint8_t SecureClient::connected() { return _connected && _transport.connected(); }
bool SecureClient::tls13Available() { return true; }
}  // namespace freeink

// ---- helpers -------------------------------------------------------------------------------------------------
namespace {
using bobo::net::FetchOptions;
using bobo::net::FetchResult;
using bobo::net::FetchSink;
using bobo::net::HttpClient;

const char* kPinWeRead = "-----BEGIN CERTIFICATE-----\nDigiCert Global Root G2\n-----END CERTIFICATE-----\n";
const char* kPinSupport =
    "-----BEGIN CERTIFICATE-----\nISRG Root X1\n-----END CERTIFICATE-----\n"
    "-----BEGIN CERTIFICATE-----\nGlobalSign Root R3\n-----END CERTIFICATE-----\n";

void reset(std::initializer_list<Peer> peers) {
  FakeNet::peers().assign(peers.begin(), peers.end());
  FakeNet::requests().clear();
  FakeNet::hosts().clear();
  handshakes = 0;
  delayHook() = nullptr;
}
Peer ok(const std::string& body, const std::string& root = "ISRG Root X1") {
  Peer p;
  p.reply = "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
  p.root = root;
  return p;
}
bool sent(size_t i, const std::string& part) {
  return i < FakeNet::requests().size() && FakeNet::requests()[i].find(part) != std::string::npos;
}
size_t bytesSent() {
  size_t n = 0;
  for (const auto& r : FakeNet::requests()) n += r.size();
  return n;
}

void trust() {
  // Default trust: the bundle, with the host name checked.
  reset({ok("hello")});
  {
    HttpClient http;
    assert(http.begin("https://cloud.example/api/x"));
    assert(http.GET() == 200 && http.getString() == "hello");
  }
  // A pinned root set (WeRead's per-host roots) against a peer whose chain ends elsewhere: refused, nothing sent,
  // and no second attempt with the bundle.
  reset({ok("secret", "ISRG Root X1"), ok("secret")});
  {
    HttpClient http;
    http.setCACert(kPinWeRead);
    assert(http.begin("https://i.weread.qq.com/book"));
    http.addHeader("Authorization", "Bearer weread-token");
    assert(http.GET() == -1 && handshakes == 1 && bytesSent() == 0 && FakeNet::peers().size() == 1);
  }
  // The same pin against the right chain works.
  reset({ok("ok", "DigiCert Global Root G2")});
  {
    HttpClient http;
    http.setCACert(kPinWeRead);
    assert(http.begin("https://i.weread.qq.com/book") && http.GET() == 200);
  }
  // Roots that do not load fail closed (never "no roots = trust anything", never the bundle instead).
  reset({ok("x")});
  {
    HttpClient http;
    http.setCACert("garbage");
    assert(http.begin("https://support.example/upload") && http.GET() == -1 && bytesSent() == 0);
  }
  // A multi-root pin (support uploads) accepts any of its roots, nothing else.
  reset({ok("a", "GlobalSign Root R3"), ok("b", "DigiCert Global Root G2")});
  {
    HttpClient http;
    http.setCACert(kPinSupport);
    http.setReuse(false);
    assert(http.begin("https://support.example/a") && http.GET() == 200);
    assert(http.begin("https://support.example/b") && http.GET() == -1);
  }
  // An untrusted private CA, and a valid chain for another host name: refused.
  reset({ok("x", "Private CA")});
  {
    HttpClient http;
    assert(http.begin("https://nas.local/sync") && http.GET() == -1 && bytesSent() == 0);
  }
  Peer other = ok("x");
  other.certHost = "evil.example";
  reset({other});
  {
    HttpClient http;
    assert(http.begin("https://cloud.example/") && http.GET() == -1 && bytesSent() == 0);
  }
  // setInsecure() only when a caller asks (KOReader sync to a user's own server).
  reset({ok("ok", "Private CA")});
  {
    HttpClient http;
    http.setInsecure();
    assert(http.begin("https://nas.local/sync") && http.GET() == 200);
  }
  std::puts("PASS http/trust");
}

void timeouts() {
  // Silence before the status line: -1 once the per-socket-op timeout passes, not before, not much after.
  Peer silent = ok("never");
  silent.stallAfter = 0;
  reset({silent});
  {
    HttpClient http;
    http.setTimeout(1000);
    const unsigned long t0 = millis();
    assert(http.begin("https://cloud.example/x") && http.GET() == -1);
    const unsigned long spent = millis() - t0;
    assert(spent >= 1000 && spent < 1100);
  }
  // A body that stalls half way: the status is returned, the body is marked incomplete after the timeout.
  Peer half = ok("0123456789");
  half.stallAfter = half.reply.size() - 5;
  reset({half});
  {
    HttpClient http;
    http.setTimeout(2000);
    std::string got;
    const unsigned long t0 = millis();
    assert(http.begin("https://cloud.example/f"));
    const int status = http.GET([&](const uint8_t* d, size_t n) {
      got.append(reinterpret_cast<const char*>(d), n);
      return true;
    });
    assert(status == 200 && !http.responseComplete() && got == "01234");
    assert(millis() - t0 >= 2000 && millis() - t0 < 2100);
  }
  // A refused TCP connect fails at once.
  Peer refused;
  refused.refuse = true;
  reset({refused});
  {
    HttpClient http;
    const unsigned long t0 = millis();
    assert(http.begin("https://cloud.example/x") && http.GET() == -1 && millis() == t0);
  }
  std::puts("PASS http/timeouts");
}

void cancel() {
  // Cancelled before the handshake: nothing is sent, aborted() tells it from a failure.
  reset({ok("x")});
  {
    HttpClient http;
    assert(http.begin("https://cloud.example/x"));
    const int status = http.GET([](const uint8_t*, size_t) { return true; }, [] { return true; });
    assert(status == -1 && http.aborted() && bytesSent() == 0);
  }
  // Cancelled while a stalled body is being waited for: returns within a poll step, not after the timeout.
  Peer half = ok("0123456789");
  half.stallAfter = half.reply.size() - 5;
  reset({half});
  {
    HttpClient http;
    http.setTimeout(60000);
    bool stop = false;
    const unsigned long t0 = millis();
    delayHook() = [&](unsigned long now) {
      if (now - t0 >= 300) stop = true;
    };
    assert(http.begin("https://cloud.example/f"));
    http.GET([](const uint8_t*, size_t) { return true; }, [&] { return stop; });
    assert(http.aborted() && !http.responseComplete() && millis() - t0 < 400);
    delayHook() = nullptr;
  }
  // The consumer stops the body (a full card, a closed page): callbackAborted(), not complete.
  reset({ok("0123456789")});
  {
    HttpClient http;
    assert(http.begin("https://cloud.example/f"));
    http.GET([](const uint8_t*, size_t) { return false; });
    assert(http.callbackAborted() && !http.responseComplete());
  }
  std::puts("PASS http/cancel");
}

void redirects() {
  Peer moved;
  moved.reply = "HTTP/1.1 302 Found\r\nLocation: https://other.example/y\r\nContent-Length: 0\r\n\r\n";
  // Default: a 3xx is the answer; nothing is followed.
  reset({moved, ok("followed")});
  {
    HttpClient http;
    assert(http.begin("https://cloud.example/x") && http.GET() == 302 && handshakes == 1);
  }
  // Following never steps https down to http unless the caller allows it.
  Peer down;
  down.reply = "HTTP/1.1 302 Found\r\nLocation: http://cloud.example/plain\r\nContent-Length: 0\r\n\r\n";
  reset({down, ok("plain")});
  {
    HttpClient http;
    http.setFollowRedirects(5);
    assert(http.begin("https://cloud.example/x") && http.GET() == 302 && FakeNet::hosts().size() == 1);
  }
  reset({down, ok("plain")});
  {
    HttpClient http;
    http.setFollowRedirects(5);
    http.setAllowRedirectDowngrade(true);
    assert(http.begin("https://cloud.example/x") && http.GET() == 200 && http.getString() == "plain");
  }
  // fetch(): credentials only while the hop stays on the starting scheme://host:port.
  reset({moved, ok("body")});
  {
    std::string got;
    FetchSink sink;
    sink.write = [&](const uint8_t* d, size_t n) {
      got.append(reinterpret_cast<const char*>(d), n);
      return true;
    };
    const FetchResult r = bobo::net::fetch(
        "https://cloud.example/x", FetchOptions{},
        [](HttpClient& h, bool sameOrigin) {
          if (sameOrigin) h.addHeader("Authorization", "Bearer device-token");
        },
        sink);
    assert(r.complete && got == "body" && sent(0, "Authorization:") && !sent(1, "Authorization:"));
  }
  std::puts("PASS http/redirects");
}

void streaming() {
  // A download cut short resumes with Range on a fresh connection; the sink sees each byte once, in order.
  Peer cut = ok("0123456789");
  cut.stallAfter = cut.reply.size() - 5;
  Peer rest;
  rest.reply = "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes 5-9/10\r\nContent-Length: 5\r\n\r\n56789";
  reset({cut, rest});
  {
    std::string got;
    size_t writes = 0;
    FetchSink sink;
    sink.write = [&](const uint8_t* d, size_t n) {
      ++writes;
      got.append(reinterpret_cast<const char*>(d), n);
      return true;
    };
    const FetchResult r = bobo::net::fetch(
        "https://cdn.example/font.bin", FetchOptions{}, [](HttpClient& h, bool) { h.setTimeout(1000); }, sink);
    assert(r.complete && r.bytes == 10 && r.total == 10 && got == "0123456789" && writes == 2);
    assert(sent(1, "Range: bytes=5-") && handshakes == 2);
  }
  // Cancel during a resumable fetch: aborted, not complete, the sink keeps what it has.
  Peer slow = ok("0123456789");
  slow.stallAfter = slow.reply.size() - 8;
  reset({slow});
  {
    bool stop = false;
    delayHook() = [&](unsigned long) { stop = true; };
    FetchSink sink;
    sink.write = [](const uint8_t*, size_t) { return true; };
    const FetchResult r = bobo::net::fetch(
        "https://cdn.example/f", FetchOptions{}, [](HttpClient& h, bool) { h.setTimeout(5000); }, sink,
        [&] { return stop; });
    assert(r.aborted && !r.complete && r.bytes == 2);
    delayHook() = nullptr;
  }
  // A body larger than the 2 KiB read chunk arrives in chunks straight from the socket buffer.
  const std::string big(5000, 'z');
  reset({ok(big)});
  {
    size_t writes = 0, bytes = 0;
    HttpClient http;
    assert(http.begin("https://cdn.example/big"));
    assert(http.GET([&](const uint8_t*, size_t n) {
      ++writes;
      bytes += n;
      assert(n <= 2048);
      return true;
    }) == 200);
    assert(bytes == big.size() && writes == 3 && http.responseComplete() && http.getString().empty());
  }
  std::puts("PASS http/streaming");
}
}  // namespace

int main() {
  trust();
  timeouts();
  cancel();
  redirects();
  streaming();
  return 0;
}
