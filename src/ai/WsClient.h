#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

struct esp_transport_item_t;

namespace voice {

// Minimal TLS WebSocket client (RFC 6455 client side) on ESP-IDF's SSL
// transport. Not esp_transport_ws: its upgrade-response buffer is a fixed
// 1 KB (CONFIG_WS_BUFFER_SIZE, baked into the S3's prebuilt IDF), and
// StepFun answers with 1.1 KB of headers. Messages are read straight into a
// growable PSRAM buffer, so the 32 KB realtime audio deltas fit (unlike
// links2004/WebSockets' 15 KB cap). Not thread-safe: one task connects, sends
// and polls (mbedTLS contexts must not be read and written concurrently).
class WsClient {
 public:
  // Called once per complete message; `data` is valid only during the call.
  using Handler = void (*)(void* ctx, bool binary, uint8_t* data, size_t len);

  ~WsClient() { close(); }

  // url: wss://host[:port]/path?query. headers: extra lines, each ending "\r\n".
  // TCP and TLS are retried in growing attempts within timeoutMs (until
  // `cancel` is set); a refused upgrade is the server's answer and is not.
  bool connect(const char* url, const char* headers, uint32_t timeoutMs, const std::atomic<bool>* cancel = nullptr);
  void close();
  bool connected() const { return ssl_ != nullptr; }

  bool sendText(const char* data, size_t len);
  bool sendBinary(const uint8_t* data, size_t len);

  // Waits up to timeoutMs for a frame and reads it completely, dispatching
  // finished messages. Returns false once the connection is closed or broken.
  bool poll(uint32_t timeoutMs, Handler handler, void* ctx);

 private:
  bool handshake(const std::string& host, const std::string& path, const char* headers, uint32_t timeoutMs);
  bool send(uint8_t opcode, const void* data, size_t len);
  bool writeAll(const void* data, size_t len, uint32_t timeoutMs);
  bool readExact(uint8_t* dst, size_t n);
  bool fail(const char* what);
  bool reserve(size_t bytes);

  esp_transport_item_t* ssl_ = nullptr;
  std::string pending_;     // bytes read past the upgrade response
  uint8_t* msg_ = nullptr;  // PSRAM, grows to the largest message seen
  size_t cap_ = 0;
  size_t len_ = 0;  // bytes of the message being assembled
  bool binary_ = false;
  uint8_t* tx_ = nullptr;  // PSRAM, masked outgoing frame
  size_t txCap_ = 0;
};

}  // namespace voice
