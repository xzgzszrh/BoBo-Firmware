#include "AuthCallbackSession.h"

#include <algorithm>
#include <cstring>
#include <string_view>

namespace apps::authcallback {
namespace {
constexpr char OK_RESPONSE[] =
    "HTTP/1.1 204 No Content\r\nContent-Length: 0\r\nCache-Control: no-store\r\n"
    "Referrer-Policy: no-referrer\r\nConnection: close\r\n\r\n";
constexpr char BAD_RESPONSE[] =
    "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nCache-Control: no-store\r\n"
    "Referrer-Policy: no-referrer\r\nConnection: close\r\n\r\n";
static_assert(sizeof(OK_RESPONSE) <= 256 && sizeof(BAD_RESPONSE) <= 256);
}  // namespace

void Session::stopListener() {
  if (listener >= 0) {
    platform.abortSocket(listener);
    listener = -1;
  }
}

void Session::stopClient() {
  if (client >= 0) {
    platform.abortSocket(client);
    client = -1;
  }
  wipe(request, sizeof(request));
  used = sent = 0;
  accepted = false;
  phase = ClientPhase::Reading;
}

void Session::stopNetwork() {
  stopListener();
  stopClient();
  if (mdns) {
    platform.stopMdns();
    mdns = false;
  }
}

void Session::shutdown() {
  stopNetwork();
  if (watching) {
    platform.endNetworkWatch();
    watching = false;
  }
  wipe(expectedState, sizeof(expectedState));
  wipe(pendingCode, sizeof(pendingCode));
  boundNetwork = {};
  stateSize = codeSize = 0;
  startedAt = clientAt = 0;
  handle = result = 0;
}

int Session::fail(int error) {
  shutdown();
  return error;
}

int Session::open(int newHandle, const char* state, char* redirect, size_t cap) {
  if (redirect && cap) redirect[0] = '\0';
  if (active()) return BOBO_AUTH_ERR_BUSY;
  size_t length = 0;
  if (newHandle <= 0 || !stateLength(state, length)) return BOBO_AUTH_ERR_INVALID;
  if (!redirect || cap < sizeof(REDIRECT_URI)) return BOBO_AUTH_ERR_BUFFER;
  // Set ownership before SDK calls so shutdown can recover after task deletion.
  watching = true;
  if (!platform.beginNetworkWatch() || !platform.network(boundNetwork)) return fail(BOBO_AUTH_ERR_NETWORK);
  listener = platform.startListener(boundNetwork);
  if (listener < 0) return fail(listener);
  mdns = true;
  const int acquired = platform.startMdns();
  if (acquired < 0) return fail(acquired);
  Network current;
  if (!platform.network(current) || current != boundNetwork) return fail(BOBO_AUTH_ERR_NETWORK);
  std::memcpy(expectedState, state, length);
  expectedState[length] = '\0';
  stateSize = length;
  startedAt = platform.now();
  handle = newHandle;
  std::memcpy(redirect, REDIRECT_URI, sizeof(REDIRECT_URI));
  return handle;
}

void Session::respond(bool valid) {
  accepted = valid;
  phase = ClientPhase::Writing;
  clientAt = platform.now();
  sent = 0;
  wipe(request, sizeof(request));
  used = 0;
}

void Session::pump() {
  if (client < 0 && result == 0 && listener >= 0) {
    const int incoming = platform.acceptClient(listener, boundNetwork);
    if (incoming == Platform::AGAIN) return;
    if (incoming < 0) {
      result = BOBO_AUTH_ERR_NETWORK;
      return;
    }
    client = incoming;
    clientAt = platform.now();
    phase = ClientPhase::Reading;
  }
  if (client < 0) return;
  const uint32_t elapsed = platform.now() - clientAt;
  if (elapsed >= (phase == ClientPhase::Reading ? READ_MS : WRITE_MS)) {
    stopClient();
    return;
  }
  if (phase == ClientPhase::Reading) {
    const size_t before = used;
    const size_t amount = std::min(READ_BUDGET, sizeof(request) - used);
    if (amount == 0) {
      respond(false);
      return;
    }
    const int received = platform.receive(client, request + used, amount);
    if (received == Platform::AGAIN) return;
    if (received <= 0 || static_cast<size_t>(received) > amount) {
      stopClient();
      return;
    }
    used += received;
    const std::string_view buffer(request, used);
    const size_t end = buffer.find("\r\n\r\n", before > 3 ? before - 3 : 0);
    if (end == std::string_view::npos) {
      if (used == sizeof(request)) respond(false);
      return;
    }
    if (end + 4 != used) {
      respond(false);
      return;
    }
    const auto parsed = parseRequest(request, used, std::string_view(expectedState, stateSize));
    if (parsed.kind == RequestKind::Invalid) {
      respond(false);
      return;
    }
    if (parsed.kind == RequestKind::Code) {
      codeSize = parsed.code.size();
      std::memcpy(pendingCode, parsed.code.data(), codeSize);
      pendingCode[codeSize] = '\0';
      result = static_cast<int>(codeSize);
    } else {
      result = BOBO_AUTH_ERR_DENIED;
    }
    wipe(expectedState, sizeof(expectedState));
    stateSize = 0;
    stopListener();
    respond(true);
    return;
  }
  if (phase == ClientPhase::Writing) {
    const std::string_view response = accepted ? std::string_view(OK_RESPONSE) : std::string_view(BAD_RESPONSE);
    const int written = platform.send(client, response.data() + sent, response.size() - sent);
    if (written == Platform::AGAIN) return;
    if (written <= 0 || static_cast<size_t>(written) > response.size() - sent) {
      stopClient();
      return;
    }
    sent += written;
    if (sent == response.size()) phase = ClientPhase::Closing;
    return;
  }
  const int finished = platform.finishClient(client);
  if (finished == Platform::AGAIN) return;
  if (finished == 0) client = -1;
  stopClient();
}

int Session::poll(int requestedHandle, char* code, size_t cap) {
  if (code && cap) code[0] = '\0';
  if (requestedHandle <= 0 || requestedHandle != handle) return BOBO_AUTH_ERR_INVALID;
  if (platform.now() - startedAt >= SESSION_MS) return fail(BOBO_AUTH_ERR_EXPIRED);
  Network current;
  if (!platform.network(current) || current != boundNetwork) return fail(BOBO_AUTH_ERR_NETWORK);
  if (mdns) {
    const int health = platform.checkMdns();
    if (health < 0) return fail(health);
  }
  pump();
  if (result == 0 || client >= 0) return 0;
  // The HTTP response is sent (or its deadline elapsed). BUFFER retains only
  // the code and network-generation watch, not a listener or an mDNS name.
  stopNetwork();
  if (result < 0) return fail(result);
  if (!code || cap <= codeSize) return BOBO_AUTH_ERR_BUFFER;
  const int length = static_cast<int>(codeSize);
  std::memcpy(code, pendingCode, codeSize + 1);
  shutdown();
  return length;
}

void Session::close(int requestedHandle) {
  if (requestedHandle > 0 && requestedHandle == handle) shutdown();
}

}  // namespace apps::authcallback
