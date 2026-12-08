#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "PlatformStubs.h"
#include "apps/AppAuthInbox.h"
#include "apps/AuthCallbackMdns.h"
#include "apps/AuthCallbackParser.h"
#include "network/LocalMdns.h"

bool failAllocation = false;
namespace {
unsigned checks = 0;
#define CHECK(x)                                                         \
  do {                                                                   \
    ++checks;                                                            \
    if (!(x)) {                                                          \
      std::cerr << "platform check failed " << __LINE__ << ": " #x "\n"; \
      std::abort();                                                      \
    }                                                                    \
  } while (0)
struct Socket {
  bool active = false, nonblock = false, boundDevice = false, listening = false, client = false, abortive = false;
  int family = 0, type = 0;
  sockaddr_in bound{};
  std::string data, sent;
  size_t read = 0;
};
struct State {
  std::array<Socket, 16> sockets;
  uint32_t clock = 0;
  uint32_t address = htonl(0xc0a80102);
  bool connected = true, hasV6 = true, extraInterface = false;
  wifi_mode_t mode = WIFI_MODE_STA;
  bool failWatch = false, failSocket = false, failBind = false, failInit = false, failName = false,
       failDelegate = false;
  bool loseDelegate = false, stallRead = false, stallWrite = false, stallClose = false, changeDuringProbe = false;
  bool responder = false, delegated = false;
  std::string name, pending, response;
  std::vector<uint8_t> dns;
  int dnsFamily = AF_INET;
  uint32_t peer = htonl(0xc0a80103);
  int initCalls = 0, frees = 0, queries4 = 0, queries6 = 0, gracefulCloses = 0, abortCloses = 0;
  int receives = 0, sends = 0, accepts = 0;
  esp_event_handler_t wifiHandler = nullptr, ipHandler = nullptr;
  unsigned watches = 0;
};
State g;
esp_netif_t sta{1}, extra{2};
char wifiToken, ipToken;
Socket& socketAt(int fd) {
  CHECK(fd >= 100 && fd < 116);
  Socket& s = g.sockets[fd - 100];
  CHECK(s.active);
  return s;
}
unsigned socketCount() {
  unsigned count = 0;
  for (const auto& s : g.sockets) count += s.active;
  return count;
}
void clean() { CHECK(socketCount() == 0 && !g.responder && !g.delegated && g.watches == 0); }
void reset() {
  clean();
  g = State{};
  failAllocation = false;
}
std::vector<uint8_t> conflict(unsigned type = 1) {
  using namespace apps::authcallback;
  std::vector<uint8_t> p(std::begin(MDNS_QUERY), std::end(MDNS_QUERY));
  p[2] = 0x84;
  p[7] = 1;
  unsigned size = type == 28 ? 16 : 4;
  p.insert(p.end(), {0xc0, 12, 0, static_cast<uint8_t>(type), 0, 1, 0, 0, 0, 120, 0, static_cast<uint8_t>(size)});
  p.insert(p.end(), size, 2);
  return p;
}
constexpr char STATE[] = "123456789abcdef0";
void callback(const char* code = "test-code") {
  g.pending =
      std::string("GET /?code=") + code + "&state=" + STATE + " HTTP/1.1\r\nHost: homeassistant.local:8123\r\n\r\n";
}
int start(apps::AuthInbox& inbox) {
  char uri[64];
  const uint32_t before = g.clock;
  int handle = inbox.open(STATE, uri, sizeof(uri));
  CHECK(handle > 0 && std::strcmp(uri, apps::authcallback::REDIRECT_URI) == 0);
  CHECK(g.clock - before == 1100);
  CHECK(g.name.starts_with("bobo-auth-") && g.delegated);
  CHECK(g.queries4 == 3 && (!g.hasV6 || g.queries6 == 3));
  return handle;
}
int complete(apps::AuthInbox& inbox, int handle, std::vector<char>& out, size_t cap = 1024) {
  for (unsigned i = 0; i < 60; ++i) {
    const auto r = g.receives, s = g.sends, a = g.accepts;
    int result = inbox.poll(handle, out.data(), cap);
    CHECK(g.receives - r <= 1 && g.sends - s <= 1 && g.accepts - a <= 1);
    g.clock += 100;
    if (result) return result;
  }
  CHECK(false);
  return 0;
}
}  // namespace

uint32_t millis() { return g.clock; }
void delay(uint32_t amount) {
  g.clock += amount;
  if (g.changeDuringProbe && g.clock >= 300) {
    g.address = htonl(0xc0a80105);
    g.changeDuringProbe = false;
  }
}
int WiFiClass::status() { return g.connected ? WL_CONNECTED : 0; }
esp_err_t esp_wifi_get_mode(wifi_mode_t* mode) {
  *mode = g.mode;
  return ESP_OK;
}
esp_netif_t* esp_netif_get_handle_from_ifkey(const char* key) {
  return std::strcmp(key, "WIFI_STA_DEF") == 0 ? &sta : nullptr;
}
esp_err_t esp_netif_get_ip_info(esp_netif_t* n, esp_netif_ip_info_t* value) {
  CHECK(n == &sta);
  *value = {{g.address}, {htonl(0xffffff00)}, {htonl(0xc0a80101)}};
  return ESP_OK;
}
int esp_netif_get_netif_impl_index(esp_netif_t* n) { return n->index; }
esp_err_t esp_netif_get_netif_impl_name(esp_netif_t* n, char* out) {
  CHECK(n == &sta);
  std::strcpy(out, "st1");
  return ESP_OK;
}
bool esp_netif_is_netif_up(esp_netif_t* n) { return n == &sta ? g.connected : g.extraInterface; }
esp_netif_t* esp_netif_find_if(esp_netif_find_predicate_t fn, void* ctx) {
  if (fn(&sta, ctx)) return &sta;
  return fn(&extra, ctx) ? &extra : nullptr;
}
esp_err_t esp_netif_get_ip6_linklocal(esp_netif_t* n, esp_ip6_addr_t* out) {
  CHECK(n == &sta);
  *out = {};
  out->addr[0] = htonl(0xfe800000);
  out->addr[3] = htonl(2);
  return g.hasV6 ? ESP_OK : ESP_FAIL;
}
int esp_netif_get_all_ip6(esp_netif_t* n, esp_ip6_addr_t out[]) {
  return esp_netif_get_ip6_linklocal(n, out) == ESP_OK ? 1 : 0;
}
void esp_fill_random(void* out, size_t count) {
  CHECK(count == 8);
  std::memset(out, 0x42, count);
}
esp_err_t esp_event_handler_instance_register(esp_event_base_t base, int32_t, esp_event_handler_t fn, void*,
                                              esp_event_handler_instance_t* out) {
  if (g.failWatch) return ESP_FAIL;
  if (base == WIFI_EVENT) {
    g.wifiHandler = fn;
    *out = &wifiToken;
  } else {
    CHECK(base == IP_EVENT);
    g.ipHandler = fn;
    *out = &ipToken;
  }
  ++g.watches;
  return ESP_OK;
}
esp_err_t esp_event_handler_instance_unregister(esp_event_base_t base, int32_t, esp_event_handler_instance_t) {
  CHECK(g.watches);
  --g.watches;
  if (base == WIFI_EVENT)
    g.wifiHandler = nullptr;
  else
    g.ipHandler = nullptr;
  return ESP_OK;
}
esp_err_t mdns_init() {
  ++g.initCalls;
  if (g.failInit) return ESP_FAIL;
  g.responder = true;
  return ESP_OK;
}
void mdns_free() {
  CHECK(g.responder);
  ++g.frees;
  g.responder = g.delegated = false;
  g.name.clear();
}
esp_err_t mdns_hostname_set(const char* name) {
  CHECK(g.responder);
  if (g.failName) return ESP_FAIL;
  g.name = name;
  return ESP_OK;
}
esp_err_t mdns_hostname_get(char* name) {
  if (!g.responder || g.name.empty()) return ESP_ERR_INVALID_STATE;
  CHECK(g.name.size() < MDNS_NAME_BUF_LEN);
  std::strcpy(name, g.name.c_str());
  return ESP_OK;
}
esp_err_t mdns_delegate_hostname_add(const char* name, const mdns_ip_addr_t* address) {
  CHECK(g.responder && g.name != "homeassistant" && std::strcmp(name, "homeassistant") == 0);
  // The real SDK filters delegated answers by this exact address-list type.
  // No AAAA may be advertised for homeassistant, even with STA IPv6 enabled.
  CHECK(address && address->next == nullptr && address->addr.type == ESP_IPADDR_TYPE_V4);
  CHECK(address->addr.u_addr.ip4.addr == g.address);
  if (g.failDelegate) return ESP_FAIL;
  g.delegated = !g.loseDelegate;
  return ESP_OK;
}
bool mdns_hostname_exists(const char* name) {
  CHECK(std::strcmp(name, "homeassistant") == 0);
  return g.delegated;
}

int lwip_socket(int family, int type, int) {
  if (g.failSocket) {
    errno = ENOMEM;
    return -1;
  }
  for (size_t i = 0; i < g.sockets.size(); ++i) {
    if (!g.sockets[i].active) {
      g.sockets[i] = Socket{};
      g.sockets[i].active = true;
      g.sockets[i].family = family;
      g.sockets[i].type = type;
      return static_cast<int>(i) + 100;
    }
  }
  CHECK(false);
  return -1;
}
int lwip_close(int fd) {
  Socket& s = socketAt(fd);
  if (s.client && !s.abortive && g.stallClose) {
    errno = EWOULDBLOCK;
    return -1;
  }
  if (s.client) {
    if (s.abortive) {
      ++g.abortCloses;
      g.response.clear();
    } else {
      ++g.gracefulCloses;
      g.response = s.sent;
    }
  }
  s.active = false;
  return 0;
}
int lwip_fcntl(int fd, int cmd, int value) {
  CHECK(cmd == F_SETFL && (value & O_NONBLOCK));
  socketAt(fd).nonblock = true;
  return 0;
}
int lwip_setsockopt(int fd, int level, int option, const void* value, socklen_t size) {
  Socket& s = socketAt(fd);
  if (level == SOL_SOCKET && option == SO_BINDTODEVICE) {
    CHECK(size == sizeof(ifreq));
    CHECK(std::strcmp(static_cast<const ifreq*>(value)->ifr_name, "st1") == 0);
    s.boundDevice = true;
  } else if (level == SOL_SOCKET && option == SO_LINGER) {
    CHECK(size == sizeof(linger));
    const auto* l = static_cast<const linger*>(value);
    s.abortive = l->l_onoff && l->l_linger == 0;
  } else if (level == SOL_SOCKET && option == SO_SNDTIMEO) {
    CHECK(size == sizeof(timeval));
    const auto* t = static_cast<const timeval*>(value);
    CHECK(t->tv_sec == 0 && t->tv_usec == 1000);
  }
  return 0;
}
int lwip_bind(int fd, const sockaddr* address, socklen_t size) {
  Socket& s = socketAt(fd);
  CHECK(s.nonblock && s.boundDevice);
  if (s.type == SOCK_STREAM) {
    CHECK(address->sa_family == AF_INET && size == sizeof(sockaddr_in));
    s.bound = *reinterpret_cast<const sockaddr_in*>(address);
    CHECK(s.bound.sin_addr.s_addr == g.address && ntohs(s.bound.sin_port) == 8123);
    if (g.failBind) {
      errno = EADDRINUSE;
      return -1;
    }
  }
  return 0;
}
int lwip_listen(int fd, int backlog) {
  CHECK(backlog == 1);
  socketAt(fd).listening = true;
  return 0;
}
int lwip_accept(int listener, sockaddr* peer, socklen_t* size) {
  ++g.accepts;
  const auto& l = socketAt(listener);
  CHECK(l.listening && l.nonblock && l.boundDevice);
  if (g.pending.empty()) {
    errno = EWOULDBLOCK;
    return -1;
  }
  CHECK(*size >= sizeof(sockaddr_in));
  const int fd = lwip_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  Socket& s = socketAt(fd);
  s.client = true;
  s.bound = l.bound;
  s.data.swap(g.pending);
  sockaddr_in p{};
  p.sin_family = AF_INET;
  p.sin_addr.s_addr = g.peer;
  std::memcpy(peer, &p, sizeof(p));
  *size = sizeof(p);
  return fd;
}
int lwip_getsockname(int fd, sockaddr* out, socklen_t* size) {
  CHECK(*size >= sizeof(sockaddr_in));
  std::memcpy(out, &socketAt(fd).bound, sizeof(sockaddr_in));
  *size = sizeof(sockaddr_in);
  return 0;
}
int lwip_recv(int fd, void* data, size_t cap, int flags) {
  ++g.receives;
  Socket& s = socketAt(fd);
  CHECK(s.nonblock && flags == MSG_DONTWAIT && cap <= 512);
  if (g.stallRead || s.read == s.data.size()) {
    errno = EWOULDBLOCK;
    return -1;
  }
  const size_t amount = std::min(cap, s.data.size() - s.read);
  std::memcpy(data, s.data.data() + s.read, amount);
  s.read += amount;
  return static_cast<int>(amount);
}
int lwip_send(int fd, const void* data, size_t size, int flags) {
  ++g.sends;
  Socket& s = socketAt(fd);
  CHECK(s.nonblock && flags == MSG_DONTWAIT && size <= 256);
  if (g.stallWrite) {
    errno = EWOULDBLOCK;
    return -1;
  }
  s.sent.append(static_cast<const char*>(data), size);
  return static_cast<int>(size);
}
int lwip_recvfrom(int fd, void* data, size_t cap, int flags, sockaddr* source, socklen_t* length) {
  Socket& s = socketAt(fd);
  CHECK(s.type == SOCK_DGRAM && s.nonblock && flags == MSG_DONTWAIT && cap <= 1537);
  if (g.dns.empty() || g.dnsFamily != s.family) {
    errno = EWOULDBLOCK;
    return -1;
  }
  if (s.family == AF_INET) {
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(5353);
    address.sin_addr.s_addr = htonl(0xc0a80164);
    CHECK(*length >= sizeof(address));
    std::memcpy(source, &address, sizeof(address));
    *length = sizeof(address);
  } else {
    sockaddr_in6 address{};
    address.sin6_family = AF_INET6;
    address.sin6_port = htons(5353);
    address.sin6_addr.s6_addr[0] = 0xfe;
    address.sin6_addr.s6_addr[1] = 0x80;
    address.sin6_addr.s6_addr[15] = 100;
    CHECK(*length >= sizeof(address));
    std::memcpy(source, &address, sizeof(address));
    *length = sizeof(address);
  }
  const size_t size = std::min(cap, g.dns.size());
  std::memcpy(data, g.dns.data(), size);
  g.dns.clear();
  return static_cast<int>(size);
}
int lwip_sendto(int fd, const void* data, size_t size, int flags, const sockaddr* dest, socklen_t) {
  using namespace apps::authcallback;
  Socket& s = socketAt(fd);
  CHECK(s.nonblock && s.boundDevice && flags == MSG_DONTWAIT);
  CHECK(size == sizeof(MDNS_QUERY) && std::memcmp(data, MDNS_QUERY, size) == 0);
  if (dest->sa_family == AF_INET) {
    const auto* d = reinterpret_cast<const sockaddr_in*>(dest);
    CHECK(ntohs(d->sin_port) == 5353 && ntohl(d->sin_addr.s_addr) == 0xe00000fbu);
    ++g.queries4;
  } else {
    const auto* d = reinterpret_cast<const sockaddr_in6*>(dest);
    CHECK(ntohs(d->sin6_port) == 5353 && d->sin6_scope_id == 1 && d->sin6_addr.s6_addr[15] == 0xfb);
    ++g.queries6;
  }
  return static_cast<int>(size);
}

int main() {
  std::vector<char> output(1024);
  {
    apps::AuthInbox inbox;
    CHECK(socketCount() == 0 && !g.responder);
    const int h = start(inbox);
    callback();
    CHECK(complete(inbox, h, output) == 9 && std::strcmp(output.data(), "test-code") == 0);
    CHECK(g.gracefulCloses == 1 && g.abortCloses == 0);
    CHECK(g.response.find("204 No Content") != std::string::npos && g.response.find("no-store") != std::string::npos);
    CHECK(g.response.find("test-code") == std::string::npos && g.response.find(STATE) == std::string::npos);
    clean();
    CHECK(inbox.poll(h, output.data(), output.size()) == BOBO_AUTH_ERR_INVALID);
  }
  for (unsigned stage = 0; stage < 3; ++stage) {
    reset();
    apps::AuthInbox inbox;
    int h = start(inbox);
    callback();
    g.stallRead = stage == 0;
    g.stallWrite = stage == 1 || (stage == 2 && !LWIP_SO_LINGER);
    g.stallClose = stage == 2 && LWIP_SO_LINGER;
    if (stage == 0) {
      for (unsigned i = 0; i < 31; ++i) {
        CHECK(inbox.poll(h, output.data(), output.size()) == 0);
        g.clock += 100;
      }
      inbox.close(h);
    } else {
      CHECK(complete(inbox, h, output) == 9);
    }
#if LWIP_SO_LINGER
    CHECK(g.abortCloses == 1);
#endif
    clean();
  }
  reset();
  {
    apps::AuthInbox inbox;
    int h = start(inbox);
    callback();
    CHECK(complete(inbox, h, output, 1) == BOBO_AUTH_ERR_BUFFER);
    CHECK(socketCount() == 0 && !g.responder && g.watches == 2);
    g.wifiHandler(nullptr, WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, nullptr);
    CHECK(inbox.poll(h, output.data(), output.size()) == BOBO_AUTH_ERR_NETWORK);
    clean();
  }
  for (unsigned error = 0; error < 10; ++error) {
    reset();
    apps::AuthInbox inbox;
    char uri[64];
    int expected = BOBO_AUTH_ERR_NETWORK;
    switch (error) {
      case 0:
        g.failWatch = true;
        break;
      case 1:
        g.failSocket = true;
        break;
      case 2:
        g.failBind = true;
        expected = BOBO_AUTH_ERR_CONFLICT;
        break;
      case 3:
        g.failInit = true;
        expected = BOBO_AUTH_ERR_INTERNAL;
        break;
      case 4:
        g.failName = true;
        expected = BOBO_AUTH_ERR_INTERNAL;
        break;
      case 5:
        g.failDelegate = true;
        expected = BOBO_AUTH_ERR_INTERNAL;
        break;
      case 6:
        g.loseDelegate = true;
        expected = BOBO_AUTH_ERR_INTERNAL;
        break;
      case 7:
        failAllocation = true;
        expected = BOBO_AUTH_ERR_INTERNAL;
        break;
      case 8:
        g.changeDuringProbe = true;
        break;
      case 9:
        g.extraInterface = true;
        break;
    }
    CHECK(inbox.open(STATE, uri, sizeof(uri)) == expected);
    clean();
  }
  for (int family : {AF_INET, AF_INET6}) {
    reset();
    apps::AuthInbox inbox;
    g.dns = conflict(family == AF_INET ? 1 : 28);
    g.dnsFamily = family;
    char uri[64];
    CHECK(inbox.open(STATE, uri, sizeof(uri)) == BOBO_AUTH_ERR_CONFLICT);
    CHECK(g.initCalls == 0);
    clean();
  }
  for (unsigned kind = 0; kind < 3; ++kind) {
    reset();
    apps::AuthInbox inbox;
    int h = start(inbox);
    if (kind == 0) g.name += "-2";
    if (kind == 1) g.dns = conflict();
    if (kind == 2) g.dns.assign(1600, 0xff);
    CHECK(inbox.poll(h, output.data(), output.size()) == (kind == 2 ? BOBO_AUTH_ERR_NETWORK : BOBO_AUTH_ERR_CONFLICT));
    clean();
  }
  reset();
  {
    int webOwner, calibreOwner;
    CHECK(localmdns::acquireBobo(&webOwner));
    CHECK(g.name == "bobo");
    CHECK(!localmdns::acquireBobo(&calibreOwner));
    localmdns::release(&calibreOwner);
    CHECK(g.responder && g.frees == 0);
    apps::AuthInbox inbox;
    char uri[64];
    CHECK(inbox.open(STATE, uri, sizeof(uri)) == BOBO_AUTH_ERR_BUSY);
    inbox.shutdown();
    CHECK(g.responder && g.name == "bobo" && g.frees == 0);
    localmdns::release(&webOwner);
    clean();
  }
  reset();
  {
    // An unknown initialized responder must never be adopted or freed.
    g.responder = true;
    g.name = "external";
    apps::AuthInbox inbox;
    char uri[64];
    CHECK(inbox.open(STATE, uri, sizeof(uri)) == BOBO_AUTH_ERR_BUSY);
    inbox.shutdown();
    CHECK(g.responder && g.name == "external" && g.frees == 0);
    g.responder = false;
    g.name.clear();
    clean();
  }
  reset();
  {
    apps::AuthInbox inbox;
    g.hasV6 = false;
    int h = start(inbox);
    CHECK(g.delegated && g.queries6 == 0);
    g.peer = htonl(0xc0a80203);
    callback();
    CHECK(inbox.poll(h, output.data(), output.size()) == 0 && g.receives == 0);
    inbox.shutdown();
    clean();
  }
  reset();
  {
    apps::AuthInbox inbox;
    int h = start(inbox);
    callback();
    CHECK(inbox.poll(h, output.data(), output.size()) == 0);
    // RAII covers an app returning with its fixed response still pending.
  }
  clean();
  std::cout << "app_auth_inbox platform: " << checks << " checks passed (all sockets mocked)\n";
}
