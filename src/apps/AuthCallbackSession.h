#pragma once

#include <cstddef>
#include <cstdint>

#include "AuthCallbackParser.h"

namespace apps::authcallback {

struct Network {
  uint32_t address = 0;  // IPv4 network byte order, never INADDR_ANY
  uint32_t netmask = 0;
  uint32_t generation = 0;
  int interfaceIndex = 0;
  bool operator==(const Network&) const = default;
};

// Each socket operation is nonblocking. AGAIN is distinct from EOF (0).
// Implementations must record owned resources before a cancellable SDK call.
class Platform {
 public:
  static constexpr int AGAIN = -100;
  virtual ~Platform() = default;
  virtual uint32_t now() = 0;
  virtual bool beginNetworkWatch() = 0;
  virtual void endNetworkWatch() = 0;
  virtual bool network(Network& value) = 0;
  virtual int startListener(const Network& value) = 0;
  virtual int startMdns() = 0;
  virtual int checkMdns() = 0;
  virtual void stopMdns() = 0;
  virtual int acceptClient(int listener, const Network& value) = 0;
  virtual int receive(int client, char* data, size_t cap) = 0;
  virtual int send(int client, const char* data, size_t size) = 0;
  virtual int finishClient(int client) = 0;  // 0 closed, AGAIN still draining
  virtual void abortSocket(int socket) = 0;
};

// Heap-resident workspace: one 6 KiB request, 1024-byte code, 129-byte state.
// No allocation, logging, OS dependency or task creation inside this class.
class Session final {
 public:
  explicit Session(Platform& platform) : platform(platform) {}
  ~Session() { shutdown(); }
  Session(const Session&) = delete;
  Session& operator=(const Session&) = delete;

  int open(int handle, const char* state, char* redirect, size_t cap);
  int poll(int handle, char* code, size_t cap);
  void close(int handle);
  void shutdown();
  bool active() const { return handle > 0; }
  static constexpr size_t READ_BUDGET = 512;
  static constexpr uint32_t READ_MS = 3000;
  static constexpr uint32_t WRITE_MS = 1000;

 private:
  enum class ClientPhase { Reading, Writing, Closing };
  Platform& platform;
  Network boundNetwork;
  int handle = 0;
  int listener = -1;
  int client = -1;
  bool watching = false;
  bool mdns = false;
  int result = 0;
  uint32_t startedAt = 0;
  uint32_t clientAt = 0;
  size_t used = 0;
  size_t sent = 0;
  size_t stateSize = 0;
  size_t codeSize = 0;
  ClientPhase phase = ClientPhase::Reading;
  bool accepted = false;
  char request[REQUEST_MAX]{};
  char expectedState[STATE_MAX + 1]{};
  char pendingCode[BOBO_AUTH_CODE_MAX + 1]{};

  void stopListener();
  void stopClient();
  void stopNetwork();
  void respond(bool valid);
  void pump();
  int fail(int error);
};

}  // namespace apps::authcallback
