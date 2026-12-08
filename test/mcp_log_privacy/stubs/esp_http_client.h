#pragma once

#include <cstdint>

using esp_err_t = int;
constexpr esp_err_t ESP_OK = 0;
constexpr int HTTP_EVENT_ON_HEADER = 1;
enum esp_http_client_method_t { HTTP_METHOD_GET, HTTP_METHOD_POST };
struct esp_http_client_event_t {
  int event_id;
  void* user_data;
  const char* header_key;
  const char* header_value;
};
struct esp_http_client_config_t {
  const char* url;
  esp_http_client_method_t method;
  int timeout_ms;
  esp_err_t (*crt_bundle_attach)(void*);
  int buffer_size;
  int buffer_size_tx;
  bool keep_alive_enable;
  esp_err_t (*event_handler)(esp_http_client_event_t*);
  void* user_data;
};
struct TestHttpClient;
using esp_http_client_handle_t = TestHttpClient*;
esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t* config);
esp_err_t esp_http_client_set_header(esp_http_client_handle_t client, const char* name, const char* value);
esp_err_t esp_http_client_open(esp_http_client_handle_t client, int bytes);
int esp_http_client_write(esp_http_client_handle_t client, const char* data, int bytes);
int64_t esp_http_client_fetch_headers(esp_http_client_handle_t client);
int esp_http_client_get_status_code(esp_http_client_handle_t client);
int esp_http_client_read(esp_http_client_handle_t client, char* data, int bytes);
esp_err_t esp_http_client_close(esp_http_client_handle_t client);
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t client);
