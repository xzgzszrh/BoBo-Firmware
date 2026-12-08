#include "AppAuthInbox.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <Logging.h>
#include <Memory.h>
#include <WiFi.h>
#include <esp_event.h>
#include <esp_netif.h>
#include <esp_wifi.h>
#include <lwip/sockets.h>

#include <atomic>
#include <cerrno>
#include <climits>

#include "AuthCallbackNetwork.h"
#include "AuthCallbackSession.h"
#include "network/LocalMdns.h"
#include <bobo/time.h>
namespace apps {
namespace {
using namespace authcallback;
std::atomic<uint32_t> networkGeneration{0};

void networkEvent(void*, esp_event_base_t base, int32_t id, void*) {
  if ((base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) ||
      (base == IP_EVENT && (id == IP_EVENT_STA_LOST_IP || id == IP_EVENT_STA_GOT_IP))) {
    networkGeneration.fetch_add(1, std::memory_order_relaxed);
  }
}

bool otherInterface(esp_netif_t* netif, void* sta) { return netif != sta && esp_netif_is_netif_up(netif); }

bool wouldBlock() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }

bool nonblocking(int fd) {
  // SO_SNDTIMEO also bounds lwIP's rare FIN-allocation retry during close.
  // recv/send still use O_NONBLOCK and MSG_DONTWAIT, never this timeout.
  timeval timeout{};
  timeout.tv_usec = 1000;
  return lwip_fcntl(fd, F_SETFL, O_NONBLOCK) == 0 &&
         lwip_setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) == 0;
}
}  // namespace

struct AuthInbox::Impl final : Platform {
  esp_event_handler_instance_t wifiWatch = nullptr;
  esp_event_handler_instance_t ipWatch = nullptr;
  int listening = -1;
  int acceptedSocket = -1;
  Session session{*this};

  ~Impl() override {
    session.shutdown();
    endNetworkWatch();
    localmdns::release(this);
  }

  uint32_t now() override { return bobo::time::millis(); }

  bool beginNetworkWatch() override {
    return esp_event_handler_instance_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, networkEvent, nullptr,
                                               &wifiWatch) == ESP_OK &&
           esp_event_handler_instance_register(IP_EVENT, ESP_EVENT_ANY_ID, networkEvent, nullptr, &ipWatch) == ESP_OK;
  }

  void endNetworkWatch() override {
    // Also recover sockets created before a task was stopped inside open/accept.
    if (listening >= 0) abortSocket(listening);
    if (acceptedSocket >= 0) abortSocket(acceptedSocket);
    if (wifiWatch) {
      esp_event_handler_instance_unregister(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, wifiWatch);
      wifiWatch = nullptr;
    }
    if (ipWatch) {
      esp_event_handler_instance_unregister(IP_EVENT, ESP_EVENT_ANY_ID, ipWatch);
      ipWatch = nullptr;
    }
  }

  bool network(Network& value) override {
    const uint32_t generation = networkGeneration.load(std::memory_order_relaxed);
    wifi_mode_t mode = WIFI_MODE_NULL;
    if (esp_wifi_get_mode(&mode) != ESP_OK || mode != WIFI_MODE_STA || WiFi.status() != WL_CONNECTED) return false;
    esp_netif_t* sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t info{};
    if (!sta || !esp_netif_is_netif_up(sta) || esp_netif_find_if(otherInterface, sta) ||
        esp_netif_get_ip_info(sta, &info) != ESP_OK || !lanAddress(ntohl(info.ip.addr), ntohl(info.netmask.addr)))
      return false;
    value = {info.ip.addr, info.netmask.addr, generation, esp_netif_get_netif_impl_index(sta)};
    return value.interfaceIndex > 0 && networkGeneration.load(std::memory_order_relaxed) == generation;
  }

  int startListener(const Network& value) override {
    listening = lwip_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listening < 0 || !nonblocking(listening)) return BOBO_AUTH_ERR_NETWORK;
    esp_netif_t* sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    ifreq device{};
    if (!sta || esp_netif_get_netif_impl_index(sta) != value.interfaceIndex ||
        esp_netif_get_netif_impl_name(sta, device.ifr_name) != ESP_OK ||
        lwip_setsockopt(listening, SOL_SOCKET, SO_BINDTODEVICE, &device, sizeof(device)) != 0)
      return BOBO_AUTH_ERR_NETWORK;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(8123);
    address.sin_addr.s_addr = value.address;
    // Deliberately no SO_REUSEADDR: an existing listener is a conflict.
    if (lwip_bind(listening, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
      return errno == EADDRINUSE ? BOBO_AUTH_ERR_CONFLICT : BOBO_AUTH_ERR_NETWORK;
    }
    if (lwip_listen(listening, 1) != 0) return BOBO_AUTH_ERR_NETWORK;
    return listening;
  }

  int startMdns() override { return localmdns::acquireAuth(this); }
  int checkMdns() override { return localmdns::checkAuth(this); }
  void stopMdns() override { localmdns::release(this); }

  int acceptClient(int listener, const Network& value) override {
    sockaddr_in peer{};
    socklen_t length = sizeof(peer);
    acceptedSocket = lwip_accept(listener, reinterpret_cast<sockaddr*>(&peer), &length);
    if (acceptedSocket < 0) return wouldBlock() ? AGAIN : BOBO_AUTH_ERR_NETWORK;
    if (!nonblocking(acceptedSocket) || length != sizeof(peer) || peer.sin_family != AF_INET ||
        !lanPeer(ntohl(peer.sin_addr.s_addr), ntohl(value.address), ntohl(value.netmask))) {
      abortSocket(acceptedSocket);
      return AGAIN;
    }
    // Verify destination as well as the peer; never accept a wildcard/netif
    // fallback if the network stack or address changed during accept.
    sockaddr_in local{};
    length = sizeof(local);
    if (lwip_getsockname(acceptedSocket, reinterpret_cast<sockaddr*>(&local), &length) != 0 ||
        length != sizeof(local) || local.sin_addr.s_addr != value.address || ntohs(local.sin_port) != 8123) {
      abortSocket(acceptedSocket);
      return AGAIN;
    }
    return acceptedSocket;
  }

  int receive(int client, char* data, size_t cap) override {
    const int received = lwip_recv(client, data, cap, MSG_DONTWAIT);
    return received < 0 && wouldBlock() ? AGAIN : received;
  }

  int send(int client, const char* data, size_t size) override {
    const int written = lwip_send(client, data, size, MSG_DONTWAIT);
    return written < 0 && wouldBlock() ? AGAIN : written;
  }

  int finishClient(int client) override {
    // No linger: TCP owns the already queued, fixed response after close. A
    // peer that stops reading cannot hold the app task waiting for its ACK.
#if LWIP_SO_LINGER
    const linger graceful{0, 0};
    if (lwip_setsockopt(client, SOL_SOCKET, SO_LINGER, &graceful, sizeof(graceful)) != 0) return BOBO_AUTH_ERR_NETWORK;
#endif
    if (lwip_close(client) != 0) return wouldBlock() ? AGAIN : BOBO_AUTH_ERR_NETWORK;
    if (acceptedSocket == client) acceptedSocket = -1;
    return 0;
  }

  void abortSocket(int fd) override {
    if (fd < 0) return;
#if LWIP_SO_LINGER
    const linger noWait{1, 0};
    lwip_setsockopt(fd, SOL_SOCKET, SO_LINGER, &noWait, sizeof(noWait));
#endif
    lwip_close(fd);
    if (listening == fd) listening = -1;
    if (acceptedSocket == fd) acceptedSocket = -1;
  }
};

AuthInbox::AuthInbox() = default;
AuthInbox::~AuthInbox() { shutdown(); }

int AuthInbox::open(const char* expectedState, char* redirectUri, size_t cap) {
  if (redirectUri && cap) redirectUri[0] = '\0';
  if (impl && impl->session.active()) return BOBO_AUTH_ERR_BUSY;
  size_t stateSize = 0;
  if (!stateLength(expectedState, stateSize)) return BOBO_AUTH_ERR_INVALID;
  if (!redirectUri || cap < sizeof(REDIRECT_URI)) return BOBO_AUTH_ERR_BUFFER;
  if (nextHandle > INT_MAX) return BOBO_AUTH_ERR_INTERNAL;  // Never wrap to a stale handle.
  if (!impl) {
    // ~7.5 KiB, allocated once per app activation, not per request/poll. Stack
    // placement would exceed the app task's budget; shutdown releases it.
    impl = makeUniqueNoThrow<Impl>();
    if (!impl) {
      LOG_ERR("AUTH", "Inbox workspace allocation failed");
      return BOBO_AUTH_ERR_INTERNAL;
    }
  }
  const int result = impl->session.open(static_cast<int>(nextHandle), expectedState, redirectUri, cap);
  if (result > 0) ++nextHandle;
  return result;
}

int AuthInbox::poll(int handle, char* code, size_t cap) {
  if (!impl) {
    if (code && cap) code[0] = '\0';
    return BOBO_AUTH_ERR_INVALID;
  }
  return impl->session.poll(handle, code, cap);
}

void AuthInbox::close(int handle) {
  if (impl) impl->session.close(handle);
}

void AuthInbox::shutdown() {
  if (impl) impl->session.shutdown();
  impl.reset();
}
}  // namespace apps
