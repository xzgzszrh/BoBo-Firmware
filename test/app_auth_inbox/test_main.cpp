#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "apps/AuthCallbackLease.h"
#include "apps/AuthCallbackMdns.h"
#include "apps/AuthCallbackNetwork.h"
#include "apps/AuthCallbackParser.h"
#include "apps/AuthCallbackSession.h"

using namespace apps::authcallback;
namespace {
unsigned checks = 0;
#define CHECK(x)                                                      \
  do {                                                                \
    ++checks;                                                         \
    if (!(x)) {                                                       \
      std::cerr << "check failed, line " << __LINE__ << ": " #x "\n"; \
      std::abort();                                                   \
    }                                                                 \
  } while (0)
constexpr char STATE[] = "0123456789abcdef";
constexpr char HOST[] = "Host: homeassistant.local:8123\r\n";

std::string request(const std::string& query, const std::string& headers = HOST) {
  return "GET /?" + query + " HTTP/1.1\r\n" + headers + "\r\n";
}
std::string success(const std::string& code = "sample-code") { return request("code=" + code + "&state=" + STATE); }
RequestKind kind(std::string wire, const std::string& state = STATE) {
  return parseRequest(wire.data(), wire.size(), state).kind;
}
void invalid(const std::string& wire) { CHECK(kind(wire) == RequestKind::Invalid); }

void parserTests() {
  size_t length = 99;
  CHECK(!stateLength(nullptr, length));
  CHECK(!stateLength("", length));
  CHECK(stateLength(STATE, length) && length == 16);
  CHECK(validState(std::string(128, 'A')));
  CHECK(!validState(std::string(129, 'A')));
  CHECK(!validState(std::string(15, 'A')));
  CHECK(validState("0123456789.-_~ABC"));
  for (unsigned i = 0; i < 256; ++i) {
    std::string state(16, 'A');
    state[7] = static_cast<char>(i);
    const bool safe = (i >= 'A' && i <= 'Z') || (i >= 'a' && i <= 'z') || (i >= '0' && i <= '9') || i == '.' ||
                      i == '-' || i == '_' || i == '~';
    CHECK(validState(state) == safe);
  }
  CHECK(sameState(STATE, STATE));
  CHECK(!sameState(STATE, "0123456789abcdeg"));
  CHECK(!sameState(STATE, "1123456789abcdef"));
  CHECK(!sameState(STATE, "0123456789abcdef0"));
  CHECK(kind(success()) == RequestKind::Code);
  CHECK(kind(request(std::string("state=") + STATE + "&code=abc")) == RequestKind::Code);
  CHECK(kind(request(std::string("error=access_denied&state=") + STATE)) == RequestKind::Denied);
  CHECK(kind(request(std::string("%63ode=abc&st%61te=") + STATE)) == RequestKind::Code);
  std::string encoded = success("a%2Bb%3Dc%26d%20e+f%25");
  auto decoded = parseRequest(encoded.data(), encoded.size(), STATE);
  CHECK(decoded.kind == RequestKind::Code && decoded.code == "a+b=c&d e f%");
  CHECK(kind(request(std::string("code=abc&state=") + STATE,
                     "hOsT:\tHOMEASSISTANT.LOCAL:8123 \t\r\nContent-Length: 0\r\n")) == RequestKind::Code);
  CHECK(kind(success(std::string(1023, 'c'))) == RequestKind::Code);
  invalid(success(std::string(1024, 'c')));
  std::string longest;
  for (unsigned i = 0; i < 1023; ++i) longest += "%41";
  CHECK(kind(success(longest)) == RequestKind::Code);
  invalid(success(longest + "%41"));
  const std::string longState(128, 'S');
  CHECK(kind(request("code=abc&state=" + longState), longState) == RequestKind::Code);

  const std::vector<std::string> badQueries = {"",
                                               "code=abc",
                                               std::string("state=") + STATE,
                                               std::string("code=&state=") + STATE,
                                               "code=abc&state=wrong",
                                               std::string("code=a&state=") + STATE + "&code=b",
                                               std::string("code=a&%63ode=b&state=") + STATE,
                                               std::string("code=a&state=") + STATE + "&st%61te=" + STATE,
                                               std::string("error=x&err%6fr=y&state=") + STATE,
                                               std::string("code=a&error=x&state=") + STATE,
                                               std::string("code=a&state=") + STATE + "&extra=1",
                                               std::string("code=a&state=") + STATE + "&",
                                               std::string("code=a&&state=") + STATE,
                                               std::string("code=a&state=") + STATE + "#fragment",
                                               std::string("Code=a&state=") + STATE,
                                               std::string("%2563ode=a&state=") + STATE,
                                               std::string("code=a&state=") + STATE + "%00",
                                               std::string("code=a&state=") + STATE + "%20",
                                               "error=denied&state=wrong",
                                               std::string("error=&state=") + STATE,
                                               std::string("code=a&state=") + STATE + ";ignored=1",
                                               std::string("code=a&=state=") + STATE};
  for (const auto& q : badQueries) invalid(request(q));
  for (const std::string value :
       {"%", "%0", "%gg", "%0g", "%g0", "%00", "%01", "%1f", "%7f", "%80", "%ff", "a#b", "a b"}) {
    invalid(success(value));
  }
  for (const std::string key : {"%", "%6", "%xz", "%00code", "code%0a"}) {
    invalid(request(key + "=a&state=" + STATE));
  }
  for (const std::string& headers :
       std::vector<std::string>{"",
                                "Host: other.local:8123\r\n",
                                "Host: homeassistant.local\r\n",
                                "Host: homeassistant.local:08123\r\n",
                                "Host: homeassistant.local:8123.\r\n",
                                "Host: homeassistant.local:8123@evil\r\n",
                                std::string(HOST) + HOST,
                                std::string(HOST) + "hOSt: homeassistant.local:8123\r\n",
                                std::string(HOST) + "Transfer-Encoding: chunked\r\n",
                                std::string(HOST) + "transfer-encoding:\r\n",
                                std::string(HOST) + "Content-Length: 1\r\n",
                                std::string(HOST) + "Content-Length: +0\r\n",
                                std::string(HOST) + "Content-Length: 00\r\n",
                                std::string(HOST) + "Content-Length: 0\r\nContent-Length: 0\r\n",
                                std::string(HOST) + "Expect: 100-continue\r\n",
                                std::string(HOST) + "Upgrade: websocket\r\n",
                                "Host : homeassistant.local:8123\r\n",
                                " Host: homeassistant.local:8123\r\n",
                                std::string(HOST) + " folded\r\n",
                                std::string(HOST) + "X: a\nb\r\n",
                                std::string(HOST) + "X: a\rb\r\n",
                                std::string(HOST) + "Bad(Name: x\r\n",
                                std::string(HOST) + "X: \x7f\r\n"}) {
    invalid(request(std::string("code=abc&state=") + STATE, headers));
  }
  std::string maxHeaders = HOST;
  maxHeaders += "X: " + std::string(HEADERS_MAX - maxHeaders.size() - 7, 'x') + "\r\n";
  CHECK(maxHeaders.size() + 2 == HEADERS_MAX);
  CHECK(kind(request(std::string("code=abc&state=") + STATE, maxHeaders)) == RequestKind::Code);
  invalid(request(std::string("code=abc&state=") + STATE, maxHeaders + "X: x\r\n"));
  for (const std::string first :
       {"POST /?", "get /?", "GET /callback?", "GET //?", "GET http://homeassistant.local:8123/?", "GET /%3f"}) {
    invalid(first + "code=abc&state=" + STATE + " HTTP/1.1\r\n" + HOST + "\r\n");
  }
  invalid("GET /?code=a&state=" + std::string(STATE) + " HTTP/1.0\r\n" + HOST + "\r\n");
  invalid(success() + "body");
  invalid(success() + success());
  std::string wire = success();
  for (size_t n = 0; n < wire.size(); ++n) invalid(wire.substr(0, n));
  for (unsigned c : {0u, 1u, 31u, 127u, 128u, 255u}) {
    invalid(success(std::string(1, static_cast<char>(c))));
    invalid(request(std::string("code=a&state=") + STATE, std::string(HOST) + "X:" + static_cast<char>(c) + "\r\n"));
  }
  std::string oversized(REQUEST_MAX + 1, 'a');
  invalid(oversized);
}

struct Mock final : Platform {
  uint32_t clock = 0;
  Network current{0x12345678, 0xffffff00, 1, 1};
  bool connected = true, watch = false, watchOK = true;
  int listenResult = 10, mdnsResult = 0, health = 0;
  Lease* lease = nullptr;
  bool ownsMdns = false;
  int mdnsStops = 0, watchStops = 0;
  int next = 11, client = -1;
  std::set<int> sockets;
  bool queued = false, readable = true, writable = true, finishReady = true, eof = false;
  std::string input, output;
  size_t offset = 0, readChunk = 9999, writeChunk = 9999;
  unsigned accepts = 0, reads = 0, writes = 0, finishes = 0;
  size_t readBytes = 0, writeBytes = 0;

  uint32_t now() override { return clock; }
  bool beginNetworkWatch() override {
    watch = true;
    return watchOK;
  }
  void endNetworkWatch() override {
    CHECK(watch);
    watch = false;
    ++watchStops;
  }
  bool network(Network& value) override {
    value = current;
    return connected;
  }
  int startListener(const Network&) override {
    if (listenResult >= 0) sockets.insert(listenResult);
    return listenResult;
  }
  int startMdns() override {
    if (mdnsResult < 0) return mdnsResult;
    if (lease && !lease->acquire(this)) return BOBO_AUTH_ERR_BUSY;
    ownsMdns = true;
    return 0;
  }
  int checkMdns() override {
    CHECK(ownsMdns);
    return health;
  }
  void stopMdns() override {
    if (ownsMdns) {
      if (lease) lease->release(this);
      ownsMdns = false;
      ++mdnsStops;
    }
  }
  int acceptClient(int listener, const Network&) override {
    ++accepts;
    CHECK(sockets.count(listener));
    if (!queued) return AGAIN;
    CHECK(client < 0);
    queued = false;
    client = next++;
    sockets.insert(client);
    return client;
  }
  int receive(int fd, char* data, size_t cap) override {
    ++reads;
    CHECK(fd == client && sockets.count(fd));
    CHECK(cap <= Session::READ_BUDGET);
    if (!readable || offset == input.size()) return eof ? 0 : AGAIN;
    const size_t size = std::min({cap, input.size() - offset, readChunk});
    std::memcpy(data, input.data() + offset, size);
    offset += size;
    readBytes += size;
    return static_cast<int>(size);
  }
  int send(int fd, const char* data, size_t size) override {
    ++writes;
    CHECK(fd == client && sockets.count(fd) && size <= 256);
    if (!writable) return AGAIN;
    const size_t amount = std::min(size, writeChunk);
    output.append(data, amount);
    writeBytes += amount;
    return static_cast<int>(amount);
  }
  int finishClient(int fd) override {
    ++finishes;
    if (!finishReady) return AGAIN;
    abortSocket(fd);
    return 0;
  }
  void abortSocket(int fd) override {
    CHECK(sockets.erase(fd) == 1);
    if (client == fd) client = -1;
  }
  void enqueue(std::string wire) {
    CHECK(client < 0);
    input = std::move(wire);
    output.clear();
    queued = true;
    offset = 0;
  }
};
struct Fixture {
  Mock p;
  std::unique_ptr<Session> session = std::make_unique<Session>(p);
  std::vector<char> code = std::vector<char>(BOBO_AUTH_CODE_MAX + 1, '!');
  int handle = 1;
  void open() {
    char redirect[64];
    CHECK(session->open(handle, STATE, redirect, sizeof(redirect)) == handle);
    CHECK(std::strcmp(redirect, REDIRECT_URI) == 0);
    CHECK(p.sockets.size() == 1 && p.ownsMdns && p.watch);
  }
  int poll(size_t cap = BOBO_AUTH_CODE_MAX + 1, uint32_t advance = 100) {
    const auto a = p.accepts, r = p.reads, w = p.writes, f = p.finishes;
    const auto rb = p.readBytes, wb = p.writeBytes;
    const int rc = session->poll(handle, code.data(), cap);
    CHECK(p.accepts - a <= 1 && p.reads - r <= 1 && p.writes - w <= 1 && p.finishes - f <= 1);
    CHECK(p.readBytes - rb <= Session::READ_BUDGET && p.writeBytes - wb <= 256);
    p.clock += advance;
    return rc;
  }
  int complete(size_t cap = BOBO_AUTH_CODE_MAX + 1, uint32_t advance = 100) {
    for (unsigned i = 0; i < 100; ++i) {
      int rc = poll(cap, advance);
      if (rc != 0) return rc;
    }
    CHECK(false);
    return -999;
  }
  void clean() {
    session->shutdown();
    CHECK(p.sockets.empty() && !p.ownsMdns && !p.watch);
    CHECK(!session->active());
    const auto* begin = reinterpret_cast<const unsigned char*>(session.get());
    const auto* end = begin + sizeof(Session);
    for (const std::string secret : {STATE, "sample-code", "pending", "GET /?code"}) {
      CHECK(std::search(begin, end, secret.begin(), secret.end()) == end);
    }
  }
};

void sessionTests() {
  {
    Fixture f;
    CHECK(f.p.sockets.empty() && !f.p.watch && !f.p.ownsMdns);
    CHECK(f.poll() == BOBO_AUTH_ERR_INVALID);
    char redirect[64];
    CHECK(f.session->open(1, "short", redirect, sizeof(redirect)) == BOBO_AUTH_ERR_INVALID);
    CHECK(f.session->open(1, STATE, redirect, 2) == BOBO_AUTH_ERR_BUFFER);
    CHECK(f.p.sockets.empty() && !f.p.watch);
    f.open();
    CHECK(f.session->open(2, STATE, redirect, sizeof(redirect)) == BOBO_AUTH_ERR_BUSY);
    f.p.enqueue(success());
    CHECK(f.complete() == 11);
    CHECK(std::strcmp(f.code.data(), "sample-code") == 0);
    CHECK(f.p.output.find("204 No Content") != std::string::npos);
    CHECK(f.p.output.find("no-store") != std::string::npos && f.p.output.find("no-referrer") != std::string::npos);
    CHECK(f.p.output.find(STATE) == std::string::npos && f.p.output.find("sample-code") == std::string::npos);
    CHECK(f.poll() == BOBO_AUTH_ERR_INVALID);
    f.clean();
  }
  {
    Fixture f;
    f.open();
    f.p.enqueue(success(std::string(1023, 'C')));
    CHECK(f.complete(1023) == BOBO_AUTH_ERR_BUFFER);
    CHECK(f.session->active() && f.p.sockets.empty() && !f.p.ownsMdns && f.p.watch);
    CHECK(f.poll(1) == BOBO_AUTH_ERR_BUFFER);
    CHECK(f.session->poll(f.handle, nullptr, 1024) == BOBO_AUTH_ERR_BUFFER);
    CHECK(f.poll() == 1023);
    CHECK(std::string(f.code.data()) == std::string(1023, 'C'));
    f.clean();
  }
  {
    Fixture f;
    f.open();
    f.p.enqueue(request("error=denied&state=" + std::string(STATE)));
    CHECK(f.complete() == BOBO_AUTH_ERR_DENIED);
    CHECK(f.p.output.find("denied") == std::string::npos);
    f.clean();
  }
  for (const auto& bad : {request("error=denied&state=wrong"), request("code=bad&state=wrong"),
                          request("code=bad&state=" + std::string(STATE), "Host: bad\r\n"), success() + "body",
                          success(std::string(1024, 'c'))}) {
    Fixture f;
    f.open();
    f.p.enqueue(bad);
    for (unsigned i = 0; i < 30; ++i) CHECK(f.poll() == 0);
    CHECK(f.session->active() && f.p.ownsMdns);
    CHECK(f.p.output.find("400 Bad Request") != std::string::npos);
    f.p.enqueue(success("good"));
    CHECK(f.complete() == 4 && std::strcmp(f.code.data(), "good") == 0);
    f.clean();
  }
  {
    Fixture f;
    f.open();
    CHECK(f.session->poll(999, f.code.data(), f.code.size()) == BOBO_AUTH_ERR_INVALID);
    f.session->close(999);
    CHECK(f.session->active());
    f.session->close(1);
    f.session->close(1);
    f.clean();
    f.handle = 2;
    f.open();
    f.session->close(1);
    CHECK(f.session->active());
    f.clean();
  }
  for (unsigned change = 0; change < 6; ++change) {
    Fixture f;
    f.open();
    f.p.enqueue(success("pending"));
    CHECK(f.complete(1) == BOBO_AUTH_ERR_BUFFER);
    switch (change) {
      case 0:
        f.p.connected = false;
        break;
      case 1:
        ++f.p.current.address;
        break;
      case 2:
        ++f.p.current.netmask;
        break;
      case 3:
        ++f.p.current.interfaceIndex;
        break;
      case 4:
        ++f.p.current.generation;
        break;
      case 5:
        f.p.clock = SESSION_MS;
        break;
    }
    CHECK(f.poll() == (change == 5 ? BOBO_AUTH_ERR_EXPIRED : BOBO_AUTH_ERR_NETWORK));
    f.clean();
  }
  {
    Fixture f;
    f.p.clock = std::numeric_limits<uint32_t>::max() - 200;
    const uint32_t started = f.p.clock;
    f.open();
    f.p.clock = started + SESSION_MS - 1;
    CHECK(f.poll(1024, 0) == 0);
    ++f.p.clock;
    CHECK(f.poll() == BOBO_AUTH_ERR_EXPIRED);
    f.clean();
  }
  for (int failure : {BOBO_AUTH_ERR_BUSY, BOBO_AUTH_ERR_CONFLICT, BOBO_AUTH_ERR_INTERNAL, BOBO_AUTH_ERR_NETWORK}) {
    Fixture f;
    f.p.mdnsResult = failure;
    char uri[64];
    CHECK(f.session->open(1, STATE, uri, sizeof(uri)) == failure);
    f.clean();
  }
  {
    Fixture f;
    f.p.watchOK = false;
    char uri[64];
    CHECK(f.session->open(1, STATE, uri, sizeof(uri)) == BOBO_AUTH_ERR_NETWORK);
    f.clean();
    f.p.watchOK = true;
    f.p.listenResult = BOBO_AUTH_ERR_CONFLICT;
    CHECK(f.session->open(1, STATE, uri, sizeof(uri)) == BOBO_AUTH_ERR_CONFLICT);
    f.clean();
  }
  {
    Fixture f;
    f.open();
    f.p.health = BOBO_AUTH_ERR_CONFLICT;
    CHECK(f.poll() == BOBO_AUTH_ERR_CONFLICT);
    f.clean();
  }
  // Absolute receive deadline, not an inactivity timer reset by each byte.
  {
    Fixture f;
    f.open();
    f.p.enqueue(success());
    f.p.readChunk = 1;
    for (unsigned i = 0; i < 31; ++i) CHECK(f.poll() == 0);
    CHECK(f.p.client < 0 && f.p.sockets.size() == 1 && f.session->active());
    f.p.readChunk = 9999;
    f.p.enqueue(success());
    CHECK(f.complete() == 11);
    f.clean();
  }
  for (unsigned stalled = 0; stalled < 3; ++stalled) {
    Fixture f;
    f.open();
    f.p.enqueue(success());
    if (stalled == 0) f.p.readable = false;
    if (stalled == 1) f.p.writable = false;
    if (stalled == 2) f.p.finishReady = false;
    if (stalled == 0) {
      for (unsigned i = 0; i < 31; ++i) CHECK(f.poll() == 0);
      CHECK(f.p.client < 0 && f.session->active());
    } else {
      CHECK(f.complete() == 11);
      CHECK(f.p.sockets.empty());
    }
    f.clean();
  }
  {
    Fixture f;
    f.open();
    f.p.enqueue(success());
    f.p.readChunk = 3;
    f.p.writeChunk = 3;
    CHECK(f.complete(1024, 1) == 11);
    CHECK(f.p.output.ends_with("\r\n\r\n"));
    f.clean();
  }
  {
    Fixture f;
    f.open();
    f.p.enqueue(std::string(REQUEST_MAX, 'X'));
    for (unsigned i = 0; i < 30; ++i) CHECK(f.poll() == 0);
    CHECK(f.session->active() && f.p.client < 0);
    f.p.enqueue(success("next"));
    CHECK(f.complete() == 4);
    f.clean();
  }
  {
    Fixture f;
    f.open();
    f.p.enqueue("GET /?");
    f.p.eof = true;
    CHECK(f.poll() == 0 && f.poll() == 0);
    CHECK(f.p.client < 0);
    f.clean();
  }
  // Shutdown during partial reception, pending response, and buffered delivery.
  for (unsigned phase = 0; phase < 3; ++phase) {
    Fixture f;
    f.open();
    f.p.enqueue(phase == 0 ? "GET /?code=partial" : success());
    CHECK(f.poll() == 0);
    if (phase == 2) CHECK(f.complete(1) == BOBO_AUTH_ERR_BUFFER);
    f.clean();
    f.handle = 2;
    f.open();
    CHECK(f.poll() == 0);
    f.clean();
  }
  {
    Lease lease;
    Fixture first, second;
    first.p.lease = second.p.lease = &lease;
    first.open();
    char uri[64];
    CHECK(second.session->open(1, STATE, uri, sizeof(uri)) == BOBO_AUTH_ERR_BUSY);
    second.clean();
    CHECK(lease.owns(&first.p) && first.p.ownsMdns);
    first.clean();
    second.open();
    second.clean();
  }
  // RAII destroys an active receiver without relying on the app calling close.
  {
    Mock p;
    {
      auto s = std::make_unique<Session>(p);
      char uri[64];
      CHECK(s->open(1, STATE, uri, sizeof(uri)) == 1);
    }
    CHECK(p.sockets.empty() && !p.watch && !p.ownsMdns);
  }
}

void leaseAndNetworkTests() {
  Lease lease;
  int a = 0, b = 0;
  CHECK(!lease.acquire(nullptr));
  CHECK(lease.acquire(&a));
  CHECK(!lease.acquire(&b) && !lease.acquire(&a));
  lease.release(&b);
  CHECK(lease.owns(&a) && !lease.owns(&b));
  lease.release(&a);
  CHECK(lease.acquire(&b));
  lease.release(&b);
  CHECK(lanAddress(0xc0a80102, 0xffffff00));
  CHECK(lanAddress(0x0a000102, 0xff000000));
  CHECK(lanAddress(0xac100102, 0xffff0000));
  CHECK(lanAddress(0xa9fe0102, 0xffff0000));
  for (uint32_t ip : {0u, 0x7f000001u, 0x08080808u, 0xe00000fbu, 0xffffffffu, 0xc0a80100u, 0xc0a801ffu}) {
    CHECK(!lanAddress(ip, 0xffffff00));
  }
  for (uint32_t mask : {0u, 0xffffffffu, 0xfffffffeu, 0xff00ff00u}) CHECK(!lanAddress(0xc0a80102, mask));
  CHECK(lanPeer(0xc0a80103, 0xc0a80102, 0xffffff00));
  CHECK(!lanPeer(0xc0a80203, 0xc0a80102, 0xffffff00));
  CHECK(!lanPeer(0xc0a80102, 0xc0a80102, 0xffffff00));
}

std::vector<uint8_t> answer(uint16_t type) {
  std::vector<uint8_t> p(std::begin(MDNS_QUERY), std::end(MDNS_QUERY));
  p[2] = 0x84;
  p[7] = 1;
  const unsigned count = type == 28 ? 16 : 4;
  p.insert(p.end(), {0xc0, 12, static_cast<uint8_t>(type >> 8), static_cast<uint8_t>(type), 0x80, 1, 0, 0, 0, 120, 0,
                     static_cast<uint8_t>(count)});
  p.insert(p.end(), count, 1);
  return p;
}
void mdnsTests() {
  CHECK(inspectMdns(MDNS_QUERY, sizeof(MDNS_QUERY)) == MdnsPacket::Other);
  for (uint16_t type : {1, 28, 5}) {
    auto p = answer(type);
    CHECK(inspectMdns(p.data(), p.size()) == MdnsPacket::Conflict);
    for (size_t n = 0; n < p.size(); ++n) CHECK(inspectMdns(p.data(), n) == MdnsPacket::Invalid);
    p[13] = 'H';
    CHECK(inspectMdns(p.data(), p.size()) == MdnsPacket::Conflict);
    p[13] = 'b';
    CHECK(inspectMdns(p.data(), p.size()) == MdnsPacket::Other);
  }
  auto p = answer(1);
  p[sizeof(MDNS_QUERY) + 9] = 0;  // TTL zero goodbye is not a new claim.
  CHECK(inspectMdns(p.data(), p.size()) == MdnsPacket::Other);
  p = answer(1);
  p[sizeof(MDNS_QUERY) + 1] = static_cast<uint8_t>(sizeof(MDNS_QUERY));
  CHECK(inspectMdns(p.data(), p.size()) == MdnsPacket::Invalid);
  p = answer(28);
  p.back() = 2;
  p.pop_back();
  CHECK(inspectMdns(p.data(), p.size()) == MdnsPacket::Invalid);
  p = answer(1);
  p[2] |= 2;
  CHECK(inspectMdns(p.data(), p.size()) == MdnsPacket::Invalid);
  p = answer(1);
  p[7] = 65;
  CHECK(inspectMdns(p.data(), p.size()) == MdnsPacket::Invalid);
  p.assign(MDNS_PACKET_MAX + 1, 0);
  CHECK(inspectMdns(p.data(), p.size()) == MdnsPacket::Invalid);
}

void fuzzTests() {
  uint32_t random = 0x13579bdf;
  auto next = [&] {
    random ^= random << 13;
    random ^= random >> 17;
    random ^= random << 5;
    return random;
  };
  for (unsigned i = 0; i < 20000; ++i) {
    std::string wire = success();
    if (i & 1) wire.resize(next() % 7000, 'A');
    for (unsigned change = 0; change < 8 && !wire.empty(); ++change)
      wire[next() % wire.size()] = static_cast<char>(next());
    const auto parsed = parseRequest(wire.data(), wire.size(), STATE);
    CHECK(parsed.kind != RequestKind::Code || (!parsed.code.empty() && parsed.code.size() <= BOBO_AUTH_CODE_MAX));
    auto dns = answer(1);
    dns.resize(next() % 1800, 0);
    for (unsigned change = 0; change < 8 && !dns.empty(); ++change)
      dns[next() % dns.size()] = static_cast<uint8_t>(next());
    (void)inspectMdns(dns.data(), dns.size());
  }
}
}  // namespace

int main() {
  parserTests();
  sessionTests();
  leaseAndNetworkTests();
  mdnsTests();
  fuzzTests();
  std::cout << "app_auth_inbox: " << checks << " checks passed; Session=" << sizeof(Session) << " bytes\n";
}
