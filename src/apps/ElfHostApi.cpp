// The host API ELF apps link against (app-sdk/include/bobo_app.h), and the
// symbol resolver the ELF loader uses: an app can reach exactly the functions
// in kSymbols and nothing else of the firmware.
#include <Arduino.h>
#include <HalPowerManager.h>
#include <bobo/storage.h>
#include <Logging.h>
#include <bobo/net_wifi.h>
#include <bobo/mem.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <I18n.h>
#include <Utf8.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <vector>

#include "../../app-sdk/include/bobo_app.h"
#include "AppGrants.h"
#include "AppRegistry.h"
#include "AppServices.h"
#include "debug/DevProtocol.h"
#include "AppState.h"
#include "CloudApps.h"
#include "ElfHost.h"
#include <bobo/net.h>
#include "activities/MainTab.h"
#include "activities/apps/ElfAppActivity.h"
#include "ai/VoiceAudio.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "mcp/HttpLogPrivacy.h"
#include "mcp/McpCatalog.h"
#include <bobo/net_https.h>
#include "network/BoBoCloud.h"
#include "util/PsramJson.h"
#include <bobo/os.h>
#include <bobo/time.h>
namespace {

ElfAppActivity& host() { return *ElfAppActivity::current(); }

// The renderer for drawing, taking the display for the app's frame; null
// while another screen covers the app (it repaints on BOBO_EV_REDRAW).
GfxRenderer* frame() {
  ElfAppActivity& app = host();
  const bool visible = app.beginFrame();
  // Another screen was (or is) on the panel: no gray image of ours is left there.
  if (!visible || app.takeCovered()) apps::elfhost::imageForgetPanel();
  return visible ? &app.gfx() : nullptr;
}

int fontId(const int font) {
  switch (font) {
    case BOBO_FONT_SMALL:
      return SMALL_FONT_ID;
    case BOBO_FONT_TITLE:
      return UI_12_FONT_ID;
    default:
      return UI_10_FONT_ID;
  }
}

EpdFontFamily::Style style(const bool bold) { return bold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR; }

// Relative names inside the app folder only.
bool appPath(const char* name, std::string& path) {
  if (!name || !name[0] || name[0] == '/' || strstr(name, "..") || strlen(name) > 96) return false;
  for (const char* p = name; *p; ++p) {
    const char c = *p;
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' ||
          c == '-' || c == '/'))
      return false;
  }
  if (!strcmp(name, "app.json") || !strcmp(name, "mcp.json") || !strcmp(name, "app.elf") || !strcmp(name, "state.json"))
    return false;  // installed files and the state store have their own APIs
  path = apps::appFile(host().appId(), name);
  return true;
}

// API 4 images: a TF card path ("/...") or a file in the app folder.
bool imagePath(const char* path, std::string& out) {
  if (path && path[0] == '/') return apps::elfhost::cardPath(path, out);
  return appPath(path, out);
}

// The host's scratch files for image conversion, in the app folder.
std::string imageScratch() { return apps::appFile(host().appId(), ".bobo-img"); }

void* appMalloc(size_t size) { return bobo::mem::alloc_prefer(size, bobo::mem::Psram, bobo::mem::Default); }
void* appCalloc(size_t n, size_t size) {
  return bobo::mem::calloc_prefer(n, size, bobo::mem::Psram, bobo::mem::Default);
}
void* appRealloc(void* p, size_t size) {
  return bobo::mem::realloc_prefer(p, size, bobo::mem::Psram, bobo::mem::Default);
}
void appFree(void* p) { bobo::mem::free(p); }

// API 4 audio events reach the app through its event queue (audio task).
void audioEvent(const int code) {
  if (auto* activity = ElfAppActivity::current()) activity->postEvent(BOBO_EV_AUDIO, code);
}

// API 3: one cloud tool call at a time, run on its own task so the app task
// keeps handling events. The task holds its own reference: cancelling (or
// the app exiting) only drops the result.
struct CloudCall {
  std::string appId;
  int handle = 0;
  std::string tool;
  std::string args;
  std::string select;
  std::atomic<bool> done{false};
  int status = -1;
  bobocloud::AppCallResult result;
};
std::mutex cloudCallMutex;
std::shared_ptr<CloudCall> cloudCall;
int nextCloudHandle = 1;

// An app that uses the network keeps Wi-Fi up from its first network call until it
// stops (netClose), as the user's need; offline apps never bring the radio up.
bobo::net::Lease appWifi(false, /*user=*/true);
constexpr uint32_t kAppWifiWaitMs = 10000;

// bobo_http(): the request runs on its own task, like the cloud calls, and the app task
// only waits for it. An app stopped in the middle of one (ElfAppActivity::onExit deletes a
// task that does not exit within its grace) used to leave the request's Wi-Fi lease, socket
// and TLS context behind (the radio never idled again); now the request finishes on its
// task and lets go of them itself. The last call stays referenced here, not on the app's
// stack, so a deleted app task leaks nothing either.
struct HttpCall {
  std::string method;
  std::string url;
  std::string payload;
  std::vector<bobo::net::https::Header> headers;
  size_t cap = 0;
  bobo::net::https::Response response;
  bool ok = false;  // written before done
  std::atomic<bool> done{false};
};
std::mutex httpCallMutex;
std::shared_ptr<HttpCall> httpCall;

void httpCallTask(void* arg) {
  auto* holder = static_cast<std::shared_ptr<HttpCall>*>(arg);
  std::shared_ptr<HttpCall> call = std::move(*holder);
  delete holder;
  call->ok = bobo::net::https::request(call->method.c_str(), call->url, call->headers, call->payload, call->cap, 20000,
                              call->response);
  call->done.store(true);
  call.reset();
  bobo::os::task_exit();
}

void cloudCallTask(void* arg) {
  auto* holder = static_cast<std::shared_ptr<CloudCall>*>(arg);
  std::shared_ptr<CloudCall> call = std::move(*holder);
  delete holder;
  call->status = bobocloud::appCall(call->tool, call->args, call->select, 0, call->result);
  call->done.store(true);
  call.reset();
  bobo::os::task_exit();
}

// The app's tool prefix: its cloud connection's, else its mcp.json's.
std::string toolPrefix(const std::string& appId) {
  if (const apps::cloud::SnapshotPtr snapshot = apps::cloud::cached())
    if (const apps::cloud::Connection* conn = snapshot->forApp(appId))
      if (!conn->prefix.empty()) return conn->prefix;
  std::string text;
  JsonDocument doc(psramJson());
  if (!bobo::storage::readFileToString("APPS", apps::appFile(appId, "mcp.json"), 32 * 1024, text) ||
      deserializeJson(doc, text))
    return std::string();
  return doc["prefix"] | "";
}

}  // namespace

void apps::elfhost::netClose() { appWifi.release(); }

extern "C" {

int bobo_screen_width(void) { return host().gfx().getScreenWidth(); }
int bobo_screen_height(void) { return host().gfx().getScreenHeight(); }
void bobo_clear(void) {
  if (GfxRenderer* r = frame()) {
    r->clearScreen();
    apps::elfhost::imageFrameCleared();
  }
}
void bobo_fill_rect(int x, int y, int w, int h, bool black) {
  if (GfxRenderer* r = frame()) r->fillRect(x, y, w, h, black);
}
void bobo_draw_rect(int x, int y, int w, int h, int line_width, bool black) {
  if (GfxRenderer* r = frame()) r->drawRect(x, y, w, h, line_width, black);
}
void bobo_fill_round_rect(int x, int y, int w, int h, int radius, bool black) {
  if (GfxRenderer* r = frame()) r->fillRoundedRect(x, y, w, h, radius, black ? Color::Black : Color::White);
}
void bobo_draw_round_rect(int x, int y, int w, int h, int line_width, int radius, bool black) {
  if (GfxRenderer* r = frame()) r->drawRoundedRect(x, y, w, h, line_width, radius, black);
}
void bobo_draw_line(int x1, int y1, int x2, int y2, int line_width, bool black) {
  if (GfxRenderer* r = frame()) r->drawLine(x1, y1, x2, y2, line_width, black);
}
void bobo_draw_bitmap(const uint8_t* bits, int w, int h, int x, int y, bool black) {
  if (!bits || w <= 0 || h <= 0) return;
  GfxRenderer* r = frame();
  if (!r) return;
  const int rowBytes = (w + 7) / 8;
  for (int row = 0; row < h; ++row)
    for (int col = 0; col < w; ++col)
      if (!((bits[row * rowBytes + (col >> 3)] >> (7 - (col & 7))) & 1)) r->drawPixel(x + col, y + row, black);
}
int bobo_text_width(int font, const char* utf8, bool bold) {
  return utf8 ? host().gfx().getTextWidth(fontId(font), utf8, style(bold)) : 0;
}
int bobo_line_height(int font) { return host().gfx().getLineHeight(fontId(font)); }
void bobo_draw_text(int font, int x, int y, const char* utf8, bool black, bool bold) {
  if (!utf8) return;
  if (GfxRenderer* r = frame()) r->drawText(fontId(font), x, y, utf8, black, style(bold));
}
int bobo_draw_header(const char* title) {
  const auto& m = UITheme::getInstance().getMetrics();
  if (GfxRenderer* r = frame())
    GUI.drawHeader(*r, Rect{0, m.topPadding, r->getScreenWidth(), m.headerHeight}, title ? title : "");
  return m.topPadding + m.headerHeight;
}
void bobo_refresh(int mode) {
  if (GfxRenderer* r = frame()) {
    // Gray images (BOBO_IMAGE_GRAY) may need the grayscale pass, or a HALF.
    if (!apps::elfhost::imageRefresh(*r, mode))
      r->displayBuffer(mode == BOBO_REFRESH_FULL   ? HalDisplay::FULL_REFRESH
                       : mode == BOBO_REFRESH_HALF ? HalDisplay::HALF_REFRESH
                                                   : HalDisplay::FAST_REFRESH);
  }
  host().endFrame();
}

bool bobo_wait_event(bobo_event_t* ev, uint32_t timeout_ms) {
  ElfAppActivity::Event e{};
  if (!host().waitEvent(e, timeout_ms)) return false;
  if (ev) *ev = {e.type, e.button, e.x, e.y, e.dx, e.dy};
  return true;
}

bool bobo_keyboard(const char* title, const char* initial, char* out, size_t out_size, bool password) {
  std::string text;
  if (!out || !out_size || !host().keyboard(title, initial, text, password)) return false;
  utf8CopyTruncated(out, out_size, text.c_str());
  return true;
}

int bobo_state_get(const char* key, char* out, size_t out_size) {
  std::string value;
  if (!key || !apps::getState(host().appId(), key, value)) return -1;
  if (out && out_size) utf8CopyTruncated(out, out_size, value.c_str());
  return static_cast<int>(value.size());
}
bool bobo_state_set(const char* key, const char* value) {
  return key && key[0] && apps::setState(host().appId(), key, value ? value : "");
}
int bobo_file_read(const char* name, void* buf, size_t size) {
  std::string path;
  if (!buf || !appPath(name, path)) return -1;
  // Storage.open() stays quiet when the file is missing: apps probe for files they may not have yet.
  bobo::storage::File file = bobo::storage::open(path.c_str(), O_RDONLY);
  if (!file) return -1;
  return file.read(buf, size);
}
bool bobo_file_write(const char* name, const void* data, size_t size) {
  std::string path;
  bobo::storage::File file;
  if (!data || !appPath(name, path)) return false;
  // A name with folders (user/progress.bin) creates them.
  if (strchr(name, '/')) bobo::storage::ensureDirectoryExists(path.substr(0, path.rfind('/')).c_str());
  if (!bobo::storage::openFileForWrite("APPS", path, file)) return false;
  const bool ok = file.write(data, size) == size;
  file.close();
  return ok;
}
void bobo_mcp_refresh(void) { mcp::forgetRemoteTools(host().appId()); }

bool bobo_wifi_connected(void) { return appWifi.wait(kAppWifiWaitMs); }
int bobo_http(const char* method, const char* url, const bobo_header_t* headers, size_t header_count, const char* body,
              size_t body_len, char* out, size_t out_cap, size_t* out_len) {
  if (!method || !url || !out || !out_cap) return -1;
  auto call = std::make_shared<HttpCall>();
  call->method = method;
  call->url = url;
  call->headers.reserve(header_count);
  for (size_t i = 0; i < header_count; ++i)
    if (headers[i].name && headers[i].value) call->headers.push_back({headers[i].name, headers[i].value});
  call->payload = body ? std::string(body, body_len) : std::string();
  call->cap = out_cap - 1;
  {
    std::lock_guard<std::mutex> lock(httpCallMutex);
    httpCall = call;
  }
  auto* holder = new (std::nothrow) std::shared_ptr<HttpCall>(call);
  if (!holder || !bobo::os::spawn({"app_http", 12 * 1024, 1, bobo::os::Core::Background}, httpCallTask, holder)) {
    delete holder;
    return -1;
  }
  while (!call->done.load()) bobo::os::sleep_ms(20);
  {
    std::lock_guard<std::mutex> lock(httpCallMutex);
    if (httpCall == call) httpCall.reset();
  }
  if (!call->ok) return -1;
  const bobo::net::https::Response& response = call->response;
  memcpy(out, response.body.data(), response.body.size());
  out[response.body.size()] = '\0';
  if (out_len) *out_len = response.body.size();
  return response.status;
}

uint32_t bobo_capabilities(void) {
  uint32_t caps = BOBO_CAP_AUTH_INBOX | BOBO_CAP_RANDOM_BYTES | BOBO_CAP_CLOUD_CALLS | BOBO_CAP_SD_READ |
                  BOBO_CAP_IMAGE | BOBO_CAP_KEEP_AWAKE;
  if (voice::VoiceAudio::hasSpeaker()) caps |= BOBO_CAP_AUDIO;
  if (mcp::ensureHttpLogPrivacy()) caps |= BOBO_CAP_HTTP_LOG_PRIVACY | BOBO_CAP_MCP_LOG_PRIVACY;
  return caps;
}

int bobo_auth_inbox_open(const char* expected_state, char* redirect_uri, size_t redirect_cap) {
  auto* activity = ElfAppActivity::current();
  return activity ? activity->authInboxOpen(expected_state, redirect_uri, redirect_cap) : BOBO_AUTH_ERR_INVALID;
}
int bobo_auth_inbox_poll(int handle, char* code, size_t code_cap) {
  auto* activity = ElfAppActivity::current();
  return activity ? activity->authInboxPoll(handle, code, code_cap) : BOBO_AUTH_ERR_INVALID;
}
void bobo_auth_inbox_close(int handle) {
  if (auto* activity = ElfAppActivity::current()) activity->authInboxClose(handle);
}
bool bobo_random_bytes(void* out, size_t size) {
  if (!out || !size || size > 64) return false;
  // True randomness needs the radio on.
  if (!appWifi.wait(kAppWifiWaitMs)) {
    memset(out, 0, size);
    return false;
  }
  esp_fill_random(out, size);
  return true;
}

int bobo_cloud_call_start(const char* tool, const char* args_json, const char* select_json) {
  if (!tool || !tool[0] || strlen(tool) > 96) return BOBO_CLOUD_ERR_INVALID;
  const std::string args = args_json && args_json[0] ? args_json : "{}";
  {
    JsonDocument check(psramJson());
    if (deserializeJson(check, args) || !check.is<JsonObject>()) return BOBO_CLOUD_ERR_INVALID;
    if (select_json && select_json[0]) {
      check.clear();
      if (deserializeJson(check, select_json) || !check.is<JsonArray>()) return BOBO_CLOUD_ERR_INVALID;
    }
  }
  // The call's task waits for the radio; the app keeps it until it stops.
  if (appWifi.connect() == bobo::net::ConnectResult::Unavailable) return BOBO_CLOUD_ERR_NETWORK;
  const std::string appId = host().appId();
  const std::string prefix = toolPrefix(appId);
  if (prefix.empty()) return BOBO_CLOUD_ERR_INVALID;
  std::lock_guard<std::mutex> lock(cloudCallMutex);
  if (cloudCall && !cloudCall->done.load()) return BOBO_CLOUD_ERR_BUSY;
  auto call = std::make_shared<CloudCall>();
  call->appId = appId;
  call->handle = nextCloudHandle++;
  // Always this app's prefix: a foreign tool name becomes an unknown tool.
  call->tool = apps::cloud::fullToolName(prefix, tool);
  call->args = args;
  call->select = select_json ? select_json : "";
  auto* holder = new (std::nothrow) std::shared_ptr<CloudCall>(call);
  if (!holder || !bobo::os::spawn({"app_cloud", 12 * 1024, 1, bobo::os::Core::Background}, cloudCallTask, holder)) {
    delete holder;
    return BOBO_CLOUD_ERR_NETWORK;
  }
  cloudCall = call;
  return call->handle;
}

int bobo_cloud_call_poll(int handle, char* out, size_t out_size, size_t* out_len) {
  std::lock_guard<std::mutex> lock(cloudCallMutex);
  if (!cloudCall || cloudCall->handle != handle || cloudCall->appId != host().appId()) return BOBO_CLOUD_ERR_INVALID;
  if (!cloudCall->done.load()) return BOBO_CLOUD_PENDING;
  const int status = cloudCall->status;
  const bobocloud::AppCallResult& r = cloudCall->result;
  int code = BOBO_CLOUD_DONE;
  const std::string* text = &r.text;
  if (status < 0 || status >= 500 || status == 400)
    code = BOBO_CLOUD_ERR_NETWORK;
  else if (status == 401 || status == 403 || status == 404)
    code = BOBO_CLOUD_ERR_NOT_SET_UP;
  else if (status == 409)
    code = BOBO_CLOUD_ERR_AUTH;
  else if (status == 429)
    code = BOBO_CLOUD_ERR_RATE;
  else if (status != 200)
    code = BOBO_CLOUD_ERR_NETWORK;
  else if (!r.ok) {
    code = BOBO_CLOUD_ERR_TOOL;
    if (!r.message.empty()) text = &r.message;
  }
  if (code == BOBO_CLOUD_DONE || code == BOBO_CLOUD_ERR_TOOL) {
    if (out_len) *out_len = text->size();
    if (!out || out_size <= text->size()) {
      if (code == BOBO_CLOUD_DONE) return BOBO_CLOUD_ERR_BUFFER;  // keep it for a larger buffer
      if (out && out_size) utf8CopyTruncated(out, out_size, text->c_str());
    } else {
      memcpy(out, text->data(), text->size());
      out[text->size()] = '\0';
    }
  } else if (out && out_size) {
    out[0] = '\0';
    if (out_len) *out_len = 0;
  }
  cloudCall.reset();
  return code;
}

void bobo_cloud_call_cancel(int handle) {
  std::lock_guard<std::mutex> lock(cloudCallMutex);
  if (cloudCall && cloudCall->handle == handle) cloudCall.reset();
}

// API 4: TF card, read-only (ElfHostSd.cpp).
int bobo_sd_open(const char* path) { return apps::elfhost::sdOpen(path); }
int bobo_sd_read(int handle, void* buf, size_t size) { return apps::elfhost::sdRead(handle, buf, size); }
bool bobo_sd_seek(int handle, uint32_t offset) { return apps::elfhost::sdSeek(handle, offset); }
int32_t bobo_sd_size(int handle) { return apps::elfhost::sdSize(handle); }
void bobo_sd_close(int handle) { apps::elfhost::sdClose(handle); }
int bobo_sd_dir_open(const char* path) { return apps::elfhost::sdDirOpen(path); }
bool bobo_sd_dir_next(int handle, bobo_sd_entry_t* entry) { return apps::elfhost::sdDirNext(handle, entry); }
void bobo_sd_dir_close(int handle) { apps::elfhost::sdDirClose(handle); }

// API 4: audio (ElfHostAudio.cpp). Starting the speaker blocks for a moment:
// never while the app holds the display.
int bobo_audio_open(uint32_t sample_rate, int channels) {
  ElfAppActivity& app = host();
  app.endFrame();
  if (apps::elfhost::audioState() == BOBO_AUDIO_CLOSED) {
    // VoiceAudio's 1 MB speaker queue needs one block that size.
    const size_t need = apps::elfhost::audioPsramNeed();
    if (bobo::mem::largest_free_block(bobo::mem::Psram) < 1100 * 1024 ||
        bobo::mem::free_size(bobo::mem::Psram) < need + 256 * 1024)
      app.reclaimPsram(1100 * 1024, need + 256 * 1024);
  }
  return apps::elfhost::audioOpen(sample_rate, channels, &audioEvent);
}
size_t bobo_audio_write(const int16_t* pcm, size_t frames) { return apps::elfhost::audioWrite(pcm, frames); }
size_t bobo_audio_space(void) { return apps::elfhost::audioSpace(); }
uint32_t bobo_audio_played(void) { return apps::elfhost::audioPlayed(); }
uint32_t bobo_audio_buffered_ms(void) { return apps::elfhost::audioBufferedMs(); }
int bobo_audio_pause(bool paused) {
  host().endFrame();
  return apps::elfhost::audioPause(paused);
}
void bobo_audio_flush(void) { apps::elfhost::audioFlush(); }
void bobo_audio_set_volume(int percent) { apps::elfhost::audioSetVolume(percent); }
int bobo_audio_state(void) { return apps::elfhost::audioState(); }
int bobo_audio_route(char* name, size_t size) { return apps::elfhost::audioRoute(name, size); }
void bobo_audio_close(void) {
  host().endFrame();
  apps::elfhost::audioClose();
}

// API 4: images (ElfHostImage.cpp).
bool bobo_image_draw(const char* path, int x, int y, int w, int h, int flags) {
  std::string resolved;
  if (!imagePath(path, resolved)) return false;
  GfxRenderer* r = frame();
  return r && apps::elfhost::imageDraw(*r, resolved, x, y, w, h, flags, imageScratch());
}
bool bobo_image_draw_mem(const void* data, size_t size, int x, int y, int w, int h, int flags) {
  GfxRenderer* r = frame();
  return r && apps::elfhost::imageDrawMem(*r, data, size, x, y, w, h, flags, imageScratch());
}
bool bobo_image_save(const char* path, uint32_t offset, uint32_t length, const char* name, int w, int h, int flags) {
  std::string src, dst;
  if (!imagePath(path, src) || !appPath(name, dst)) return false;
  return apps::elfhost::imageSave(src, offset, length, dst, w, h, flags, imageScratch());
}
bool bobo_image_save_mem(const void* data, size_t size, const char* name, int w, int h, int flags) {
  std::string dst;
  if (!appPath(name, dst)) return false;
  return apps::elfhost::imageSaveMem(data, size, dst, w, h, flags, imageScratch());
}

// API 4: system.
void bobo_keep_awake(bool on) { host().setKeepAwake(on); }
int bobo_draw_status_bar(void) {
  const auto& m = UITheme::getInstance().getMetrics();
  if (GfxRenderer* r = frame())
    GUI.drawHeader(*r, Rect{0, m.topPadding, r->getScreenWidth(), MainTabs::statusBarHeight}, nullptr, nullptr,
                   false);
  return m.topPadding + MainTabs::statusBarHeight;
}

uint32_t bobo_millis(void) { return bobo::time::millis(); }
void bobo_delay(uint32_t ms) { bobo::os::sleep_ms(ms); }
void bobo_log(const char* fmt, ...) {
  // Up to kAppLogMax bytes per message, formatted in PSRAM (the app task's
  // stack is small); only the app task logs, one app at a time.
  constexpr size_t kAppLogMax = 1024;
  constexpr size_t kLinePiece = 200;  // what fits one serial log line (Logging's 256-byte entries)
  static char* line = static_cast<char*>(bobo::mem::alloc(kAppLogMax, bobo::mem::Psram | bobo::mem::Byte));
  char fallback[192];
  char* text = line ? line : fallback;
  va_list args;
  va_start(args, fmt);
  vsnprintf(text, line ? kAppLogMax : sizeof(fallback), fmt, args);
  va_end(args);
  const char* id = host().appId().c_str();
  devproto::appLog(id, text);  // log.subscribe: the whole message as one event
  // The serial log: "<id>: " and then "<id>+ " for each further piece of a long message.
  const size_t length = strlen(text);
  size_t at = 0;
  do {
    size_t n = std::min(length - at, kLinePiece);
    while (n > 0 && at + n < length && (static_cast<unsigned char>(text[at + n]) & 0xC0) == 0x80) --n;  // UTF-8
    if (n == 0) n = std::min(length - at, kLinePiece);
    LOG_INF("APP", "%s%c %.*s", id, at ? '+' : ':', static_cast<int>(n), text + at);
    at += n;
  } while (at < length);
}
int bobo_battery_percent(void) { return powerManager.getBatteryPercentage(); }

// API 5: calendar time, text advance, rename.
int64_t bobo_time(void) {
  // 0 until the clock holds a real date: a board whose RTC lost its time counts from 1970
  // (seconds since boot) even though it has an RTC. Before 2025-01-01 means never set.
  const time_t now = time(nullptr);
  return now >= 1735689600 ? static_cast<int64_t>(now) : 0;
}
int32_t bobo_tz_offset(void) {
  // Local minus UTC broken-down time of one instant (TZ follows the time zone setting).
  const time_t now = time(nullptr);
  struct tm local {};
  struct tm utc {};
  localtime_r(&now, &local);
  gmtime_r(&now, &utc);
  int days = local.tm_yday - utc.tm_yday;
  if (local.tm_year != utc.tm_year) days = local.tm_year > utc.tm_year ? 1 : -1;
  return ((days * 24 + local.tm_hour - utc.tm_hour) * 60 + local.tm_min - utc.tm_min) * 60 + local.tm_sec -
         utc.tm_sec;
}
int bobo_text_advance(int font, const char* utf8, bool bold) {
  return utf8 ? host().gfx().getTextAdvanceX(fontId(font), utf8, style(bold)) : 0;
}
bool bobo_file_rename(const char* from, const char* to) {
  std::string src;
  std::string dst;
  if (!appPath(from, src) || !appPath(to, dst) || !bobo::storage::exists(src.c_str())) return false;
  if (src == dst) return true;
  if (strchr(to, '/')) bobo::storage::ensureDirectoryExists(dst.substr(0, dst.rfind('/')).c_str());
  // FAT renames onto nothing only, so an existing `to` goes first.
  if (bobo::storage::exists(dst.c_str()) && !bobo::storage::remove(dst.c_str())) return false;
  return bobo::storage::rename(src.c_str(), dst.c_str());
}

// API 7 (app-sdk/docs/API7.md): capability query, an offline seed, the UI language.
int bobo_has_capability(const char* cap) {
  if (!cap) return 0;
  static const char* const kYes[] = {"random.seed", "locale", "time", "api7", "api8"};
  for (const char* c : kYes)
    if (!strcmp(cap, c)) return 1;
  if (!strcmp(cap, "audio")) return voice::VoiceAudio::hasSpeaker() ? 1 : 0;
  // API 8: a permission the app holds right now ("buttons", "reader.engine", "reading.stats", "home.books").
  ElfAppActivity& app = host();
  if (const auto* p = apps::perms::find(cap)) {
    const bool elfPerm = p->bit == apps::perms::kButtons || p->bit == apps::perms::kReaderEngine ||
                         p->bit == apps::perms::kReadingStats || p->bit == apps::perms::kHomeBooks;
    return elfPerm && app.services().permitted(p->bit) ? 1 : 0;
  }
  if (!strncmp(cap, "key.", 4)) {
    const uint32_t key = apps::keyFromName(cap + 4);
    return key && (apps::AppServices::available(app.input()) & key) ? 1 : 0;
  }
  if (!strcmp(cap, "book")) return app.services().launch().bookPath.empty() ? 0 : 1;
  // Lua-only services (reader.open, playback) are not offered to ELF apps.
  return 0;
}

// API 8: keys, reading engine, reading time, home books.
uint32_t bobo_buttons_claim(uint32_t keys, uint32_t gestures) {
  ElfAppActivity& app = host();
  return app.services().claim(keys, gestures, app.input());
}
uint32_t bobo_buttons_available(void) { return apps::AppServices::available(host().input()); }
uint32_t bobo_buttons_gestures(uint32_t key) { return apps::AppServices::gesturesFor(key, host().input()); }
int bobo_book_position(const char* ref, int progress) { return host().services().bookPosition(ref, progress); }
int bobo_reading_begin(const char* key, const char* title) {
  // Titles are cut on a character boundary to what a reading-stats record holds.
  char cut[64];
  if (title) utf8CopyTruncated(cut, sizeof(cut), title);
  return host().services().readingBegin(key, title ? cut : "");
}
int bobo_reading_page(void) { return host().services().readingPage(); }
int bobo_reading_visible(bool visible) { return host().services().readingVisible(visible); }
int bobo_reading_finish(void) { return host().services().readingFinish(); }
int bobo_home_book_put(const bobo_home_book_t* book) {
  if (!book) return BOBO_ERR_INVALID;
  return host().services().homePut(book->key, book->title, book->author, book->ref, book->cover, book->progress);
}
int bobo_home_book_remove(const char* key) { return host().services().homeRemove(key); }
int bobo_home_book_clear(void) { return host().services().homeClear(); }
uint64_t bobo_random_seed(void) {
  // The hardware RNG with the radio off too (unlike bobo_random_bytes), mixed
  // with timers: seeds games offline; not for cryptography.
  const uint64_t hi = esp_random(), lo = esp_random();
  return ((hi << 32) | lo) ^ static_cast<uint64_t>(esp_timer_get_time()) ^ (static_cast<uint64_t>(bobo::time::millis()) << 17);
}
int bobo_locale(char* out, size_t size) {
  const Language lang = I18N.getLanguage();
  const char* code = lang == Language::ZH_CN ? "zh_CN" : lang == Language::ZH_TW ? "zh_TW" : "en";
  if (out && size) snprintf(out, size, "%s", code);
  return static_cast<int>(strlen(code));
}

}  // extern "C"

extern "C" {
// libgcc helpers exported to apps (kSymbols, API 6); declared only to take their addresses.
void __adddf3(void);
void __subdf3(void);
void __muldf3(void);
void __divdf3(void);
void __negdf2(void);
void __eqdf2(void);
void __nedf2(void);
void __gtdf2(void);
void __gedf2(void);
void __ltdf2(void);
void __ledf2(void);
void __unorddf2(void);
void __divsf3(void);
void __extendsfdf2(void);
void __truncdfsf2(void);
void __fixdfsi(void);
void __fixunsdfsi(void);
void __fixdfdi(void);
void __fixunsdfdi(void);
void __fixunssfsi(void);
void __fixsfdi(void);
void __fixunssfdi(void);
void __floatsidf(void);
void __floatunsidf(void);
void __floatdidf(void);
void __floatundidf(void);
void __floatdisf(void);
void __floatundisf(void);
void __divdi3(void);
void __moddi3(void);
void __udivdi3(void);
void __umoddi3(void);
void __muldi3(void);
void __ashldi3(void);
void __ashrdi3(void);
void __lshrdi3(void);
void __cmpdi2(void);
void __ucmpdi2(void);
void __bswapsi2(void);
void __bswapdi2(void);
void __clzsi2(void);
void __clzdi2(void);
void __ctzsi2(void);
void __ctzdi2(void);
void __ffssi2(void);
void __ffsdi2(void);
void __popcountsi2(void);
void __popcountdi2(void);
void __paritysi2(void);
void __paritydi2(void);
void __powidf2(void);
void __powisf2(void);
}

namespace {

// The export table: an app links against exactly these (app-sdk/build.py links
// a stub built from app-sdk/host_symbols.json, which app-sdk/tools/gen_host_symbols.py
// generates from this table, so an unknown symbol fails the build, not the load).
// `api` is the host API level that added the symbol: an app importing it must
// declare at least that level in app.json.
struct Symbol {
  const char* name;
  const void* addr;
  uint8_t api;
};
#define SYM(fn, level) {#fn, reinterpret_cast<const void*>(&fn), level}

const Symbol kSymbols[] = {SYM(bobo_screen_width, 1),
                           SYM(bobo_screen_height, 1),
                           SYM(bobo_clear, 1),
                           SYM(bobo_fill_rect, 1),
                           SYM(bobo_draw_rect, 1),
                           SYM(bobo_fill_round_rect, 1),
                           SYM(bobo_draw_round_rect, 1),
                           SYM(bobo_draw_line, 1),
                           SYM(bobo_draw_bitmap, 1),
                           SYM(bobo_text_width, 1),
                           SYM(bobo_line_height, 1),
                           SYM(bobo_draw_text, 1),
                           SYM(bobo_draw_header, 1),
                           SYM(bobo_refresh, 1),
                           SYM(bobo_wait_event, 1),
                           SYM(bobo_keyboard, 1),
                           SYM(bobo_state_get, 1),
                           SYM(bobo_state_set, 1),
                           SYM(bobo_file_read, 1),
                           SYM(bobo_file_write, 1),
                           SYM(bobo_mcp_refresh, 1),
                           SYM(bobo_wifi_connected, 1),
                           SYM(bobo_http, 1),
                           SYM(bobo_capabilities, 2),
                           SYM(bobo_auth_inbox_open, 2),
                           SYM(bobo_auth_inbox_poll, 2),
                           SYM(bobo_auth_inbox_close, 2),
                           SYM(bobo_random_bytes, 2),
                           SYM(bobo_cloud_call_start, 3),
                           SYM(bobo_cloud_call_poll, 3),
                           SYM(bobo_cloud_call_cancel, 3),
                           // API 4
                           SYM(bobo_sd_open, 4),
                           SYM(bobo_sd_read, 4),
                           SYM(bobo_sd_seek, 4),
                           SYM(bobo_sd_size, 4),
                           SYM(bobo_sd_close, 4),
                           SYM(bobo_sd_dir_open, 4),
                           SYM(bobo_sd_dir_next, 4),
                           SYM(bobo_sd_dir_close, 4),
                           SYM(bobo_audio_open, 4),
                           SYM(bobo_audio_write, 4),
                           SYM(bobo_audio_space, 4),
                           SYM(bobo_audio_played, 4),
                           SYM(bobo_audio_buffered_ms, 4),
                           SYM(bobo_audio_pause, 4),
                           SYM(bobo_audio_flush, 4),
                           SYM(bobo_audio_set_volume, 4),
                           SYM(bobo_audio_state, 4),
                           SYM(bobo_audio_route, 4),
                           SYM(bobo_audio_close, 4),
                           SYM(bobo_image_draw, 4),
                           SYM(bobo_image_draw_mem, 4),
                           SYM(bobo_image_save, 4),
                           SYM(bobo_image_save_mem, 4),
                           SYM(bobo_keep_awake, 4),
                           SYM(bobo_draw_status_bar, 4),
                           SYM(bobo_millis, 1),
                           SYM(bobo_delay, 1),
                           SYM(bobo_log, 1),
                           SYM(bobo_battery_percent, 1),
                           // API 5
                           SYM(bobo_time, 5),
                           SYM(bobo_tz_offset, 5),
                           SYM(bobo_text_advance, 5),
                           SYM(bobo_file_rename, 5),
                           // API 7
                           SYM(bobo_has_capability, 7),
                           SYM(bobo_random_seed, 7),
                           SYM(bobo_locale, 7),
                           // API 8
                           SYM(bobo_buttons_claim, 8),
                           SYM(bobo_buttons_available, 8),
                           SYM(bobo_buttons_gestures, 8),
                           SYM(bobo_book_position, 8),
                           SYM(bobo_reading_begin, 8),
                           SYM(bobo_reading_page, 8),
                           SYM(bobo_reading_visible, 8),
                           SYM(bobo_reading_finish, 8),
                           SYM(bobo_home_book_put, 8),
                           SYM(bobo_home_book_remove, 8),
                           SYM(bobo_home_book_clear, 8),
                           // libc subset (bobo_app.h); allocation prefers PSRAM.
                           {"malloc", reinterpret_cast<const void*>(&appMalloc), 1},
                           {"calloc", reinterpret_cast<const void*>(&appCalloc), 1},
                           {"realloc", reinterpret_cast<const void*>(&appRealloc), 1},
                           {"free", reinterpret_cast<const void*>(&appFree), 1},
                           SYM(memcpy, 1),
                           SYM(memmove, 1),
                           SYM(memset, 1),
                           SYM(memcmp, 1),
                           SYM(strlen, 1),
                           SYM(strcmp, 1),
                           SYM(strncmp, 1),
                           SYM(strchr, 1),
                           SYM(strrchr, 1),
                           SYM(strstr, 1),
                           // <cstdlib> overloads abs for C++; export the C one.
                           {"abs", reinterpret_cast<const void*>(static_cast<int (*)(int)>(&abs)), 1},
                           SYM(strcpy, 1),
                           SYM(strncpy, 1),
                           SYM(strcat, 1),
                           SYM(snprintf, 1),
                           SYM(vsnprintf, 1),
                           SYM(atoi, 1),
                           SYM(strtol, 1),
                           SYM(strtoul, 1),
                           SYM(strtod, 1),
                           SYM(qsort, 1),
                           // API 6: libgcc's helpers (soft double arithmetic, float/int
                           // conversions, 64-bit division and shifts, bit counting). The
                           // firmware has them (ROM or libgcc.a); the apps' own copies
                           // would not link as position-independent code.
                           SYM(__adddf3, 6),
                           SYM(__subdf3, 6),
                           SYM(__muldf3, 6),
                           SYM(__divdf3, 6),
                           SYM(__negdf2, 6),
                           SYM(__eqdf2, 6),
                           SYM(__nedf2, 6),
                           SYM(__gtdf2, 6),
                           SYM(__gedf2, 6),
                           SYM(__ltdf2, 6),
                           SYM(__ledf2, 6),
                           SYM(__unorddf2, 6),
                           SYM(__divsf3, 6),
                           SYM(__extendsfdf2, 6),
                           SYM(__truncdfsf2, 6),
                           SYM(__fixdfsi, 6),
                           SYM(__fixunsdfsi, 6),
                           SYM(__fixdfdi, 6),
                           SYM(__fixunsdfdi, 6),
                           SYM(__fixunssfsi, 6),
                           SYM(__fixsfdi, 6),
                           SYM(__fixunssfdi, 6),
                           SYM(__floatsidf, 6),
                           SYM(__floatunsidf, 6),
                           SYM(__floatdidf, 6),
                           SYM(__floatundidf, 6),
                           SYM(__floatdisf, 6),
                           SYM(__floatundisf, 6),
                           SYM(__divdi3, 6),
                           SYM(__moddi3, 6),
                           SYM(__udivdi3, 6),
                           SYM(__umoddi3, 6),
                           SYM(__muldi3, 6),
                           SYM(__ashldi3, 6),
                           SYM(__ashrdi3, 6),
                           SYM(__lshrdi3, 6),
                           SYM(__cmpdi2, 6),
                           SYM(__ucmpdi2, 6),
                           SYM(__bswapsi2, 6),
                           SYM(__bswapdi2, 6),
                           SYM(__clzsi2, 6),
                           SYM(__clzdi2, 6),
                           SYM(__ctzsi2, 6),
                           SYM(__ctzdi2, 6),
                           SYM(__ffssi2, 6),
                           SYM(__ffsdi2, 6),
                           SYM(__popcountsi2, 6),
                           SYM(__popcountdi2, 6),
                           SYM(__paritysi2, 6),
                           SYM(__paritydi2, 6),
                           SYM(__powidf2, 6),
                           SYM(__powisf2, 6)};
#undef SYM

}  // namespace

// The loader's default resolver (upstream esp_elf_symbol.c is not built).
extern "C" uintptr_t elf_find_sym_default(const char* name) {
  if (!name) return 0;
  for (const auto& s : kSymbols)
    if (!strcmp(s.name, name)) return reinterpret_cast<uintptr_t>(s.addr);
  LOG_ERR("APPS", "ELF needs unknown symbol %s", name);
  return 0;
}

int apps::elfhost::exportedSymbolApi(const char* name) {
  if (!name) return 0;
  for (const auto& s : kSymbols)
    if (!strcmp(s.name, name)) return s.api;
  return 0;
}
