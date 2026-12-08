#include "WsClient.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <CryptoPsa.h>
#include <Logging.h>
#include <esp_crt_bundle.h>
#include <bobo/mem.h>
#include <esp_random.h>
#include <esp_transport.h>
#include <esp_transport_ssl.h>

#include <algorithm>
#include <cctype>
#include <cstring>

#include "AudioUtil.h"
#include "network/TlsMemory.h"
#include <bobo/time.h>
namespace voice {
namespace {
constexpr size_t kMaxMessage = 512 * 1024;  // guards the PSRAM buffer
constexpr size_t kMaxUpgradeResponse = 8 * 1024;
constexpr int kIoTimeoutMs = 5000;
constexpr const char* kAcceptGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

enum Opcode : uint8_t { kContinuation = 0x0, kText = 0x1, kBinary = 0x2, kClose = 0x8, kPing = 0x9, kPong = 0xA };

// Value of header `name` (lower case) in a raw response head, or "".
std::string headerValue(const std::string& head, const char* name) {
  std::string lower(head);
  for (char& c : lower) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
  const std::string needle = std::string("\r\n") + name + ":";
  const size_t at = lower.find(needle);
  if (at == std::string::npos) return "";
  size_t start = at + needle.size();
  while (start < head.size() && head[start] == ' ') start++;
  const size_t stop = head.find("\r\n", start);
  return head.substr(start, stop == std::string::npos ? std::string::npos : stop - start);
}

// base64 of `n` bytes as a std::string.
std::string base64(const uint8_t* data, size_t n) {
  char out[64];
  const size_t len = base64Encode(data, n, out, sizeof(out));
  return std::string(out, len);
}
}  // namespace

bool WsClient::connect(const char* url, const char* headers, uint32_t timeoutMs, const std::atomic<bool>* cancel) {
  close();
  useExternalTlsMemory();
  const char* p = strncmp(url, "wss://", 6) == 0 ? url + 6 : nullptr;
  if (!p) {
    LOG_ERR("WS", "only wss:// urls are supported");
    return false;
  }
  const char* slash = strchr(p, '/');
  std::string host(p, slash ? size_t(slash - p) : strlen(p));
  const std::string path = slash ? slash : "/";
  int port = 443;
  if (const auto colon = host.find(':'); colon != std::string::npos) {
    port = atoi(host.c_str() + colon + 1);
    host.resize(colon);
  }

  // Right after the station associates, the S31 can go 15-50 s without
  // unicast traffic getting through, and a connect that started in that
  // window waits out its whole timeout even once the link works. Short
  // attempts that grow (4 s, 6 s, 9 s...) get through soon after it does,
  // while a slow but working handshake still gets its time on later ones.
  const uint32_t start = bobo::time::millis();
  uint32_t attemptMs = 4000;
  for (int attempt = 1;; ++attempt) {
    const uint32_t elapsed = bobo::time::millis() - start;
    if (elapsed >= timeoutMs || (cancel && cancel->load())) return false;
    ssl_ = esp_transport_ssl_init();
    if (!ssl_) return false;
    esp_transport_ssl_crt_bundle_attach(ssl_, esp_crt_bundle_attach);
    const uint32_t budget = std::min(attemptMs, timeoutMs - elapsed);
    if (esp_transport_connect(ssl_, host.c_str(), port, static_cast<int>(budget)) >= 0) break;
    LOG_ERR("WS", "connect %s:%d failed (attempt %d, %u ms)", host.c_str(), port, attempt, unsigned(budget));
    close();
    attemptMs = attemptMs * 3 / 2;
    bobo::time::delay(100);
  }
  if (!handshake(host, path, headers, timeoutMs)) {
    close();
    return false;
  }
  len_ = 0;
  LOG_INF("WS", "connected %s:%d in %u ms", host.c_str(), port, unsigned(bobo::time::millis() - start));
  return true;
}

bool WsClient::handshake(const std::string& host, const std::string& path, const char* headers, uint32_t timeoutMs) {
  uint8_t nonce[16];
  esp_fill_random(nonce, sizeof(nonce));
  const std::string key = base64(nonce, sizeof(nonce));
  std::string request = "GET " + path + " HTTP/1.1\r\nHost: " + host +
                        "\r\nUser-Agent: BoBoOS\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                        "Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: " +
                        key + "\r\n";
  if (headers) request += headers;
  request += "\r\n";
  if (!writeAll(request.data(), request.size(), timeoutMs)) {
    LOG_ERR("WS", "upgrade request failed");
    return false;
  }

  std::string response;
  size_t headEnd;
  char chunk[512];
  while ((headEnd = response.find("\r\n\r\n")) == std::string::npos) {
    if (response.size() > kMaxUpgradeResponse) {
      LOG_ERR("WS", "upgrade response too large");
      return false;
    }
    const int got = esp_transport_read(ssl_, chunk, sizeof(chunk), static_cast<int>(timeoutMs));
    if (got <= 0) {
      LOG_ERR("WS", "no upgrade response");
      return false;
    }
    response.append(chunk, static_cast<size_t>(got));
  }
  pending_.assign(response, headEnd + 4, std::string::npos);  // start of the first frame
  response.resize(headEnd + 2);                               // keep the last header's CRLF
  if (response.compare(0, 12, "HTTP/1.1 101") != 0) {
    LOG_ERR("WS", "upgrade refused: %.64s", response.c_str());
    return false;
  }
  const std::string expected = key + kAcceptGuid;
  uint8_t digest[crypto::SHA1_SIZE];
  if (!crypto::sha1(expected.data(), expected.size(), digest)) {
    LOG_ERR("WS", "SHA-1 unavailable");
    return false;
  }
  if (headerValue(response, "sec-websocket-accept") != base64(digest, sizeof(digest))) {
    LOG_ERR("WS", "bad Sec-WebSocket-Accept");
    return false;
  }
  return true;
}

void WsClient::close() {
  if (ssl_) {
    esp_transport_close(ssl_);
    esp_transport_destroy(ssl_);
    ssl_ = nullptr;
  }
  pending_.clear();
  pending_.shrink_to_fit();
  bobo::mem::free(msg_);
  msg_ = nullptr;
  cap_ = len_ = 0;
  bobo::mem::free(tx_);
  tx_ = nullptr;
  txCap_ = 0;
}

bool WsClient::fail(const char* what) {
  LOG_ERR("WS", "%s", what);
  close();
  return false;
}

bool WsClient::writeAll(const void* data, size_t len, uint32_t timeoutMs) {
  const char* p = static_cast<const char*>(data);
  while (len) {
    const int sent = esp_transport_write(ssl_, p, static_cast<int>(len), static_cast<int>(timeoutMs));
    if (sent <= 0) return false;
    p += sent;
    len -= static_cast<size_t>(sent);
  }
  return true;
}

bool WsClient::readExact(uint8_t* dst, size_t n) {
  const size_t buffered = std::min(n, pending_.size());
  memcpy(dst, pending_.data(), buffered);
  pending_.erase(0, buffered);
  for (size_t have = buffered; have < n;) {
    const int got =
        esp_transport_read(ssl_, reinterpret_cast<char*>(dst + have), static_cast<int>(n - have), kIoTimeoutMs);
    if (got <= 0) return false;
    have += static_cast<size_t>(got);
  }
  return true;
}

bool WsClient::send(uint8_t opcode, const void* data, size_t len) {
  if (!ssl_) return false;
  // Client frames are always masked: 2-14 header bytes, 4 mask bytes, payload.
  const size_t need = 14 + len;
  if (need > txCap_) {
    auto* grown = static_cast<uint8_t*>(bobo::mem::realloc(tx_, need, bobo::mem::Psram));
    if (!grown) return fail("OOM: outgoing frame");
    tx_ = grown;
    txCap_ = need;
  }
  uint8_t* f = tx_;
  f[0] = 0x80 | opcode;  // FIN: messages are never fragmented
  size_t at = 2;
  if (len < 126) {
    f[1] = 0x80 | static_cast<uint8_t>(len);
  } else if (len < 65536) {
    f[1] = 0x80 | 126;
    f[2] = static_cast<uint8_t>(len >> 8);
    f[3] = static_cast<uint8_t>(len);
    at = 4;
  } else {
    f[1] = 0x80 | 127;
    for (int i = 0; i < 8; ++i) f[2 + i] = static_cast<uint8_t>(static_cast<uint64_t>(len) >> (56 - 8 * i));
    at = 10;
  }
  const uint32_t key = esp_random();
  memcpy(f + at, &key, 4);
  const uint8_t* mask = f + at;
  at += 4;
  const auto* src = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < len; ++i) f[at + i] = src[i] ^ mask[i & 3];
  if (!writeAll(f, at + len, kIoTimeoutMs)) return fail("send failed");
  return true;
}

bool WsClient::sendText(const char* data, size_t len) { return send(kText, data, len); }

bool WsClient::sendBinary(const uint8_t* data, size_t len) { return send(kBinary, data, len); }

bool WsClient::reserve(size_t bytes) {
  if (bytes <= cap_) return true;
  if (bytes > kMaxMessage) return false;
  size_t cap = cap_ ? cap_ : 16 * 1024;
  while (cap < bytes) cap *= 2;
  auto* grown = static_cast<uint8_t*>(bobo::mem::realloc(msg_, cap + 1, bobo::mem::Psram));
  if (!grown) return false;
  msg_ = grown;
  cap_ = cap;
  return true;
}

bool WsClient::poll(uint32_t timeoutMs, Handler handler, void* ctx) {
  if (!ssl_) return false;
  if (pending_.empty()) {
    // The SSL transport also reports records mbedTLS has already decrypted.
    const int ready = esp_transport_poll_read(ssl_, static_cast<int>(timeoutMs));
    if (ready < 0) return fail("connection lost");
    if (ready == 0) return true;
  }

  uint8_t head[2];
  if (!readExact(head, sizeof(head))) return fail("read failed");
  const bool fin = head[0] & 0x80;
  const uint8_t opcode = head[0] & 0x0F;
  const bool masked = head[1] & 0x80;  // servers should not mask, but may
  uint64_t payload = head[1] & 0x7F;
  if (payload >= 126) {
    uint8_t ext[8];
    const size_t n = payload == 126 ? 2 : 8;
    if (!readExact(ext, n)) return fail("read failed");
    payload = 0;
    for (size_t i = 0; i < n; ++i) payload = (payload << 8) | ext[i];
  }
  uint8_t mask[4] = {};
  if (masked && !readExact(mask, sizeof(mask))) return fail("read failed");

  if (opcode >= kClose) {  // control frames: at most 125 bytes, never fragmented
    uint8_t body[125];
    if (payload > sizeof(body) || !readExact(body, static_cast<size_t>(payload))) return fail("bad control frame");
    for (size_t i = 0; masked && i < payload; ++i) body[i] ^= mask[i & 3];
    if (opcode == kClose) {
      LOG_INF("WS", "server closed the connection");
      close();
      return false;
    }
    if (opcode == kPing) send(kPong, body, static_cast<size_t>(payload));
    return ssl_ != nullptr;
  }

  if (opcode != kContinuation) {  // a new message starts
    binary_ = opcode == kBinary;
    len_ = 0;
  }
  if (!reserve(len_ + payload)) {
    LOG_ERR("WS", "message too large (%u)", unsigned(len_ + payload));
    close();
    return false;
  }
  if (!readExact(msg_ + len_, static_cast<size_t>(payload))) return fail("frame truncated");
  for (size_t i = 0; masked && i < payload; ++i) msg_[len_ + i] ^= mask[i & 3];
  len_ += static_cast<size_t>(payload);
  if (!fin) return true;  // fragmented: wait for the rest

  msg_[len_] = 0;  // text messages become C strings
  const size_t len = len_;
  len_ = 0;
  handler(ctx, binary_, msg_, len);
  return ssl_ != nullptr;
}

}  // namespace voice
