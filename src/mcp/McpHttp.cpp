#include "McpHttp.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <Logging.h>
#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <strings.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>

#include "HttpLogPrivacy.h"
#include "NetworkStartup.h"
#include "network/TlsMemory.h"
#include <bobo/mem.h>
#include <bobo/time.h>
namespace mcp {
namespace {

constexpr int kBufferSize = 2048;      // our read chunk, in PSRAM
constexpr int kClientRxBuffer = 1024;  // esp_http_client's own buffers come from internal RAM
constexpr int kClientTxBuffer = 512;
// A connection still needs some internal RAM (socket, client, Wi-Fi buffers);
// below this a request is refused rather than risking the Wi-Fi driver
// aborting on a failed allocation (seen during voice sessions on the S3).
constexpr size_t kMinInternalFree = 12 * 1024;
constexpr size_t kMinInternalBlock = 4 * 1024;
// A request brings the radio up when it is down (a direct join takes about a second).
constexpr uint32_t kWifiWaitMs = 15000;
// Keep-alive: the connection a request leaves open serves the next request to the same
// host in a burst (a check-in, the planner and the posters share one TLS handshake).
// Servers drop idle connections after ~5 s (Node's default), so reuse stays inside that,
// and only while internal RAM is to spare (trimIdle() drops it when that runs short).
constexpr uint32_t kReuseMs = 4000;
constexpr size_t kParkMinInternal = 40 * 1024;

struct Parked {
  esp_http_client_handle_t client = nullptr;
  std::string host;
  std::vector<std::string> headers;  // set by its last request; removed before the next
  uint32_t at = 0;
  uint32_t generation = 0;
};
std::mutex parkControl;
Parked parked;
unsigned opened = 0, reused = 0;  // this radio session, logged by closeIdle()

void dispose(esp_http_client_handle_t client) {
  if (!client) return;
  esp_http_client_close(client);
  esp_http_client_cleanup(client);
}

// The parked connection when it fits this request; anything else parked is closed.
Parked take(const std::string& host) {
  Parked out;
  {
    std::lock_guard<std::mutex> lock(parkControl);
    std::swap(out, parked);
  }
  if (out.client && (out.host != host || bobo::time::millis() - out.at >= kReuseMs ||
                     out.generation != NetworkStartup::radioGeneration())) {
    dispose(out.client);
    out.client = nullptr;
  }
  return out;
}

void park(esp_http_client_handle_t client, const std::string& host, const std::vector<HttpHeader>& headers) {
  Parked old;
  {
    std::lock_guard<std::mutex> lock(parkControl);
    old = std::move(parked);
    parked.client = client;
    parked.host = host;
    parked.headers.clear();
    for (const auto& h : headers) parked.headers.push_back(h.name);
    parked.at = bobo::time::millis();
    parked.generation = NetworkStartup::radioGeneration();
  }
  dispose(old.client);
}

esp_err_t onEvent(esp_http_client_event_t* event) {
  if (event->event_id == HTTP_EVENT_ON_HEADER && event->user_data) {
    const auto* onHeader = static_cast<const HeaderFn*>(event->user_data);
    if (*onHeader) (*onHeader)(event->header_key, event->header_value);
  }
  return ESP_OK;
}

}  // namespace

void closeIdle() {
  Parked old;
  unsigned newCount, reuseCount;
  {
    std::lock_guard<std::mutex> lock(parkControl);
    std::swap(old, parked);
    newCount = opened;
    reuseCount = reused;
    opened = reused = 0;
  }
  dispose(old.client);
  if (newCount || reuseCount) LOG_INF("MCP", "HTTPS this session: %u new, %u kept-alive", newCount, reuseCount);
}

void trimIdle(const bool all) {
  Parked old;
  {
    std::lock_guard<std::mutex> lock(parkControl);
    if (!parked.client) return;
    if (!all && bobo::time::millis() - parked.at < kReuseMs && bobo::mem::free_size(bobo::mem::Internal) >= kParkMinInternal)
      return;
    std::swap(old, parked);
  }
  dispose(old.client);
}

bool httpStreamBody(const char* method, const std::string& url, const std::vector<HttpHeader>& headers,
                    const size_t contentLength, const BodyFn& body, const int timeoutMs, const DataFn& onData,
                    const HeaderFn& onHeader, int& status) {
  status = 0;
  const bool post = method && !strcmp(method, "POST");
  if (!method || (!post && strcmp(method, "GET") != 0)) {
    LOG_ERR("MCP", "unsupported HTTP method");
    return false;
  }
  if (strncmp(url.c_str(), "https://", 8) != 0) {
    LOG_ERR("MCP", "HTTP failed: HTTPS required");
    return false;
  }
  // Every caller gets the radio: it comes up for this request when it is down.
  NetworkStartup::WifiLease wifi;
  if (!wifi.wait(kWifiWaitMs)) {
    LOG_ERR("MCP", "HTTP failed: wifi disconnected");
    return false;
  }
  const size_t internalFree = bobo::mem::free_size(bobo::mem::Internal);
  const size_t internalBlock = bobo::mem::largest_free_block(bobo::mem::Internal);
  if (internalFree < kMinInternalFree || internalBlock < kMinInternalBlock) {
    LOG_ERR("MCP", "not enough internal RAM for HTTPS (free %u, block %u)", static_cast<unsigned>(internalFree),
            static_cast<unsigned>(internalBlock));
    return false;
  }

  std::unique_ptr<char, decltype(&heap_caps_free)> buffer(
      static_cast<char*>(bobo::mem::alloc(kBufferSize, bobo::mem::Psram | bobo::mem::Byte)), heap_caps_free);
  if (!buffer) {
    LOG_ERR("MCP", "HTTP failed: buffer allocation");
    return false;
  }
  if (!ensureHttpLogPrivacy()) {
    LOG_ERR("MCP", "HTTP failed: log privacy unavailable");
    return false;
  }
  useExternalTlsMemory();
  NetworkStartup::Transfer transfer;

  const size_t hostEnd = url.find_first_of("/?#", 8);
  const std::string host = url.substr(8, hostEnd == std::string::npos ? std::string::npos : hostEnd - 8);
  Parked kept = take(host);
  bool ok = false;
  const char* failure = "connect";
  esp_err_t err = ESP_OK;
  for (int attempt = 0; attempt < 2 && !ok; ++attempt) {
    esp_http_client_handle_t client = kept.client;
    kept.client = nullptr;
    bool reuse = client != nullptr;
    if (reuse) {
      for (const auto& name : kept.headers) esp_http_client_delete_header(client, name.c_str());
      if (esp_http_client_set_url(client, url.c_str()) != ESP_OK ||
          esp_http_client_set_method(client, post ? HTTP_METHOD_POST : HTTP_METHOD_GET) != ESP_OK ||
          esp_http_client_set_timeout_ms(client, timeoutMs) != ESP_OK) {
        dispose(client);
        client = nullptr;
        reuse = false;
      }
    }
    if (!client) {
      esp_http_client_config_t config = {};
      config.url = url.c_str();
      config.method = post ? HTTP_METHOD_POST : HTTP_METHOD_GET;
      config.timeout_ms = timeoutMs;
      config.crt_bundle_attach = esp_crt_bundle_attach;
      config.buffer_size = kClientRxBuffer;
      config.buffer_size_tx = kClientTxBuffer;
      config.keep_alive_enable = false;  // TCP keep-alive probes; HTTP keep-alive is the parked connection
      config.event_handler = onEvent;
      client = esp_http_client_init(&config);
      if (!client) {
        LOG_ERR("MCP", "HTTP failed: client initialization");
        return false;
      }
    }
    {
      std::lock_guard<std::mutex> lock(parkControl);
      ++(reuse ? reused : opened);
    }
    esp_http_client_set_user_data(client, const_cast<HeaderFn*>(&onHeader));
    esp_http_client_set_header(client, "User-Agent", "BoBo/" CROSSPOINT_VERSION);
    for (const auto& h : headers) esp_http_client_set_header(client, h.name.c_str(), h.value.c_str());

    failure = "connect";
    size_t sent = 0;
    err = esp_http_client_open(client, static_cast<int>(contentLength));
    if (err == ESP_OK) {
      failure = "write";
      // The body is staged in the response buffer, so it is fully sent before any reply byte is read.
      while (sent < contentLength) {
        const size_t want = std::min(contentLength - sent, static_cast<size_t>(kBufferSize));
        const int filled = body ? body(reinterpret_cast<uint8_t*>(buffer.get()), want) : -1;
        if (filled <= 0 || static_cast<size_t>(filled) > want) {
          failure = "body";
          break;
        }
        int written = 0;
        while (written < filled) {
          const int n = esp_http_client_write(client, buffer.get() + written, filled - written);
          if (n <= 0) break;
          written += n;
        }
        sent += static_cast<size_t>(written);
        if (written < filled) break;
      }
      if (sent == contentLength) failure = "headers";
      if (sent == contentLength && esp_http_client_fetch_headers(client) >= 0) {
        status = esp_http_client_get_status_code(client);
        failure = "read";
        ok = true;
        while (true) {
          const int n = esp_http_client_read(client, buffer.get(), kBufferSize);
          if (n < 0) {
            ok = false;
            break;
          }
          if (n == 0) break;
          if (onData && !onData(reinterpret_cast<const uint8_t*>(buffer.get()), static_cast<size_t>(n))) {
            failure = "callback";
            ok = false;
            break;
          }
        }
      }
    }
    esp_http_client_set_user_data(client, nullptr);
    if (ok && esp_http_client_is_complete_data_received(client) && esp_http_client_is_persistent_connection(client) &&
        bobo::mem::free_size(bobo::mem::Internal) >= kParkMinInternal && !NetworkStartup::exclusive())
      park(client, host, headers);
    else
      dispose(client);
    // A kept-alive connection the server had already closed fails before any reply: send
    // again on a new one, unless a request body may have reached the server.
    if (ok || !reuse || status != 0 || (err == ESP_OK && contentLength > 0)) break;
    LOG_INF("MCP", "kept-alive connection closed by the server: reconnecting");
  }
  // Do not log any URL component, headers or payload, even on malformed input.
  if (!ok)
    LOG_ERR("MCP", "HTTP %s failed (stage=%s, status=%d, open_error=%d)", post ? "POST" : "GET", failure, status,
            static_cast<int>(err));
  return ok;
}

bool httpStream(const char* method, const std::string& url, const std::vector<HttpHeader>& headers,
                const std::string& body, const int timeoutMs, const DataFn& onData, const HeaderFn& onHeader,
                int& status) {
  size_t offset = 0;
  const BodyFn copy = [&body, &offset](uint8_t* buf, const size_t cap) {
    const size_t n = std::min(cap, body.size() - offset);
    memcpy(buf, body.data() + offset, n);
    offset += n;
    return static_cast<int>(n);
  };
  return httpStreamBody(method, url, headers, body.size(), copy, timeoutMs, onData, onHeader, status);
}

bool httpRequest(const char* method, const std::string& url, const std::vector<HttpHeader>& headers,
                 const std::string& body, const size_t cap, const int timeoutMs, HttpResponse& out) {
  out = HttpResponse{};
  const auto onData = [&out, cap](const uint8_t* data, size_t len) {
    const size_t room = cap > out.body.size() ? cap - out.body.size() : 0;
    if (len > room) out.truncated = true;
    out.body.append(reinterpret_cast<const char*>(data), std::min(len, room));
    return true;
  };
  const HeaderFn onHeader = [&out](const char* name, const char* value) {
    if (!strcasecmp(name, "Content-Type"))
      out.contentType = value;
    else if (!strcasecmp(name, "Mcp-Session-Id"))
      out.sessionId = value;
  };
  return httpStream(method, url, headers, body, timeoutMs, onData, onHeader, out.status);
}

}  // namespace mcp
