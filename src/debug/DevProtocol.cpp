#include "DevProtocol.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <ArduinoJson.h>
#include <BoardConfig.h>
#include <CryptoPsa.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <bobo/storage.h>
#include <Logging.h>
#include <SdPaths.h>
#include <esp_heap_caps.h>
#include <bobo/os.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdarg>
#include <cstring>
#include <iterator>
#include <memory>
#include <new>
#include <string>
#include <vector>

#include "CrossPointSettings.h"
#include "FontUsb.h"
#include "MappedInputManager.h"
#include "activities/ActivityManager.h"
#include "activities/RenderLock.h"
#include "activities/apps/ElfAppActivity.h"
#include "activities/apps/LuaAppActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "apps/AppLauncher.h"
#include "apps/AppRegistry.h"
#include "apps/WeReadInstall.h"
#include "mcp/McpService.h"
#include "network/BoBoCloud.h"
#include "util/PsramJson.h"
#include <bobo/mem.h>
#include <bobo/time.h>
namespace devproto {
namespace {

#if CONFIG_IDF_TARGET_ESP32S3
constexpr const char* kTarget = "s3";
constexpr uint16_t kElfMachine = 94;  // EM_XTENSA
#else
constexpr const char* kTarget = "s31";
constexpr uint16_t kElfMachine = 243;  // EM_RISCV
#endif

constexpr uint32_t kHostActiveMs = 8000;
constexpr size_t kChunkBytes = 3072;          // raw bytes per chunk event (4 KB of base64 per line)
constexpr size_t kPutChunkMax = 600;          // raw bytes per fs.put data line: its base64 fits the 1 KB line buffer
constexpr size_t kBlobMax = 2 * 1024 * 1024;  // fs.get reads at most this much per request
constexpr uint32_t kPutIdleMs = 60000;        // an upload nobody continues is dropped
constexpr size_t kPathMax = 200;
constexpr size_t kLogSlots = 24;
constexpr size_t kLogText = 1024;

uint32_t lastRequestMs = 0;

// --- Encoding helpers ------------------------------------------------------------

const char kBase64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

void base64Encode(const uint8_t* data, const size_t len, std::string& out) {
  out.reserve(out.size() + (len + 2) / 3 * 4);
  size_t i = 0;
  for (; i + 2 < len; i += 3) {
    const uint32_t v = (data[i] << 16) | (data[i + 1] << 8) | data[i + 2];
    out += kBase64[v >> 18];
    out += kBase64[(v >> 12) & 63];
    out += kBase64[(v >> 6) & 63];
    out += kBase64[v & 63];
  }
  if (i < len) {
    const uint32_t v = (data[i] << 16) | (i + 1 < len ? data[i + 1] << 8 : 0);
    out += kBase64[v >> 18];
    out += kBase64[(v >> 12) & 63];
    out += i + 1 < len ? kBase64[(v >> 6) & 63] : '=';
    out += '=';
  }
}

int base64Value(const char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

bool base64Decode(const char* in, std::vector<uint8_t>& out) {
  const size_t len = strlen(in);
  if (len % 4) return false;
  out.clear();
  out.reserve(len / 4 * 3);
  for (size_t i = 0; i < len; i += 4) {
    int v[4];
    for (int k = 0; k < 4; ++k) {
      v[k] = in[i + k] == '=' && i + 4 == len && k >= 2 ? 0 : base64Value(in[i + k]);
      if (v[k] < 0) return false;
    }
    const uint32_t bits = (v[0] << 18) | (v[1] << 12) | (v[2] << 6) | v[3];
    out.push_back(bits >> 16);
    if (in[i + 2] != '=') out.push_back((bits >> 8) & 0xFF);
    if (in[i + 3] != '=') out.push_back(bits & 0xFF);
  }
  return true;
}

// zlib's CRC-32 (python's zlib.crc32), nibble table.
uint32_t crc32(uint32_t crc, const uint8_t* p, size_t n) {
  static constexpr uint32_t kNibble[16] = {0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4,
                                           0x4DB26158, 0x5005713C, 0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C,
                                           0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C};
  crc = ~crc;
  while (n--) {
    crc ^= *p++;
    crc = (crc >> 4) ^ kNibble[crc & 15];
    crc = (crc >> 4) ^ kNibble[crc & 15];
  }
  return ~crc;
}

std::string hex(const uint8_t* data, const size_t len) {
  static const char kDigits[] = "0123456789abcdef";
  std::string out;
  out.reserve(len * 2);
  for (size_t i = 0; i < len; ++i) {
    out += kDigits[data[i] >> 4];
    out += kDigits[data[i] & 15];
  }
  return out;
}

std::string hex32(const uint32_t value) {
  char text[9];
  snprintf(text, sizeof(text), "%08x", static_cast<unsigned>(value));
  return text;
}

// --- Frames ------------------------------------------------------------------------

// One write per frame: HWCDC takes its lock for the whole buffer, so log lines
// of other tasks come before or after it, never inside it.
void writeFrame(const std::string& body) {
  std::string frame;
  frame.reserve(body.size() + 7);
  frame.append("BOBO:").append(body).push_back('\n');
  const size_t sent = logSerial.write(reinterpret_cast<const uint8_t*>(frame.data()), frame.size());
  // A host that stopped reading cut the frame short: end the line anyway, the
  // host drops it and asks again.
  if (sent != frame.size()) logSerial.write(static_cast<uint8_t>('\n'));
}

void emit(const JsonDocument& doc) {
  std::string body;
  serializeJson(doc, body);
  writeFrame(body);
}

// {"id":<id>,"ok":true,"data":{...}} built by the handler.
class Reply {
 public:
  explicit Reply(const std::string& id) : doc_(psramJson()) {
    doc_["id"] = serialized(id);
    doc_["ok"] = true;
  }
  JsonObject data() {
    if (doc_["data"].is<JsonObject>()) return doc_["data"].as<JsonObject>();
    return doc_["data"].to<JsonObject>();
  }
  JsonArray list() {
    if (doc_["data"].is<JsonArray>()) return doc_["data"].as<JsonArray>();
    return doc_["data"].to<JsonArray>();
  }
  void send() { emit(doc_); }

 private:
  JsonDocument doc_;
};

void sendError(const std::string& id, const char* code, const char* fmt, ...) {
  char msg[256];
  va_list args;
  va_start(args, fmt);
  vsnprintf(msg, sizeof(msg), fmt, args);
  va_end(args);
  JsonDocument doc(psramJson());
  doc["id"] = serialized(id);
  doc["ok"] = false;
  doc["error"]["code"] = code;
  doc["error"]["msg"] = msg;
  emit(doc);
}

// --- Blobs: screenshots and fs.get, sent as chunk events --------------------------

struct Blob {
  uint8_t* data = nullptr;
  size_t size = 0;
  void reset() {
    bobo::mem::free(data);
    data = nullptr;
    size = 0;
  }
  bool allocate(const size_t bytes) {
    reset();
    data = static_cast<uint8_t*>(bobo::mem::alloc(bytes ? bytes : 1, bobo::mem::Psram | bobo::mem::Byte));
    size = data ? bytes : 0;
    return data != nullptr;
  }
};
Blob blob;  // the last capture or file read; blob.get resends its chunks

// One chunk of the blob: an event {"ev":"chunk","id":<request>,...} while a
// capture streams, or the reply to blob.get. Built by hand: 4 KB of base64.
std::string chunkFrame(const std::string& id, const size_t seq, const bool asReply) {
  const size_t off = seq * kChunkBytes;
  const size_t len = std::min(kChunkBytes, blob.size - off);
  std::string body;
  body.reserve(len * 4 / 3 + 160);
  if (asReply)
    body.append("{\"id\":").append(id).append(",\"ok\":true,\"data\":{");
  else
    body.append("{\"ev\":\"chunk\",\"id\":").append(id).append(",");
  body.append("\"seq\":").append(std::to_string(seq));
  body.append(",\"off\":").append(std::to_string(off));
  body.append(",\"len\":").append(std::to_string(len));
  body.append(",\"crc32\":\"").append(hex32(crc32(0, blob.data + off, len))).append("\",\"data\":\"");
  base64Encode(blob.data + off, len, body);
  body.append(asReply ? "\"}}" : "\"}");
  return body;
}

size_t chunkCount() { return (blob.size + kChunkBytes - 1) / kChunkBytes; }

// Streams the blob as chunk events, then the reply with its size and SHA-256.
void sendBlob(const std::string& id, JsonObject data) {
  uint8_t digest[crypto::SHA256_SIZE];
  crypto::sha256(blob.data, blob.size, digest);
  for (size_t seq = 0; seq < chunkCount(); ++seq) writeFrame(chunkFrame(id, seq, false));
  data["size"] = blob.size;
  data["chunks"] = chunkCount();
  data["chunk_size"] = kChunkBytes;
  data["sha256"] = hex(digest, sizeof(digest));
}

// --- Screen capture ----------------------------------------------------------------

// Mirrors GfxRenderer's logical-to-panel mapping (gfxInternal::rotateCoordinates).
inline void toPanel(const GfxRenderer::Orientation o, const int x, const int y, const int pw, const int ph, int& px,
                    int& py) {
  switch (o) {
    case GfxRenderer::Portrait:
      px = y;
      py = ph - 1 - x;
      break;
    case GfxRenderer::LandscapeClockwise:
      px = pw - 1 - x;
      py = ph - 1 - y;
      break;
    case GfxRenderer::PortraitInverted:
      px = pw - 1 - y;
      py = x;
      break;
    default:
      px = x;
      py = y;
      break;
  }
}

const char* orientationName(const GfxRenderer::Orientation o) {
  switch (o) {
    case GfxRenderer::Portrait:
      return "portrait";
    case GfxRenderer::LandscapeClockwise:
      return "landscape_cw";
    case GfxRenderer::PortraitInverted:
      return "portrait_inverted";
    default:
      return "landscape_ccw";
  }
}

uint32_t adler32(uint32_t adler, const uint8_t* p, size_t n) {
  uint32_t a = adler & 0xFFFF, b = adler >> 16;
  while (n--) {
    a = (a + *p++) % 65521;
    b = (b + a) % 65521;
  }
  return (b << 16) | a;
}

void put32(uint8_t* p, const uint32_t v) {
  p[0] = v >> 24;
  p[1] = v >> 16;
  p[2] = v >> 8;
  p[3] = v;
}

// The screen as the user sees it (orientation, night mode), as 1-bit rows:
// PBM P4 (1 = black) or PNG (bit depth 1, 1 = white; stored deflate blocks:
// no compressor in the firmware, the host recompresses).
bool captureScreen(GfxRenderer& renderer, const bool png, int& width, int& height) {
  width = renderer.getScreenWidth();
  height = renderer.getScreenHeight();
  const int pw = renderer.getDisplayWidth(), ph = renderer.getDisplayHeight();
  const size_t pwb = renderer.getDisplayWidthBytes();
  const size_t fbSize = renderer.getBufferSize();
  std::unique_ptr<uint8_t, decltype(&heap_caps_free)> copy(
      static_cast<uint8_t*>(bobo::mem::alloc(fbSize, bobo::mem::Psram | bobo::mem::Byte)), heap_caps_free);
  if (!copy) return false;
  {
    RenderLock lock;  // a frame being drawn is not torn
    memcpy(copy.get(), renderer.getFrameBuffer(), fbSize);
  }
  const bool night = display.isInverted();
  const GfxRenderer::Orientation orientation = renderer.getOrientation();
  const size_t rowBytes = (width + 7) / 8;

  char header[32];
  const int headerLen = png ? 0 : snprintf(header, sizeof(header), "P4\n%d %d\n", width, height);
  const size_t raw = height * (rowBytes + (png ? 1 : 0));  // PNG rows start with their filter byte
  const size_t blocks = (raw + 65534) / 65535;
  const size_t idat = 2 + raw + 5 * blocks + 4;
  const size_t total = png ? 8 + 25 + 12 + idat + 12 : headerLen + raw;
  if (!blob.allocate(total)) return false;
  uint8_t* rows = png ? nullptr : blob.data + headerLen;
  std::unique_ptr<uint8_t, decltype(&heap_caps_free)> pngRows(nullptr, heap_caps_free);
  if (png) {
    pngRows.reset(static_cast<uint8_t*>(bobo::mem::alloc(raw, bobo::mem::Psram | bobo::mem::Byte)));
    if (!pngRows) {
      blob.reset();
      return false;
    }
    rows = pngRows.get();
  }
  memset(rows, 0, raw);
  for (int y = 0; y < height; ++y) {
    uint8_t* row = rows + y * (rowBytes + (png ? 1 : 0)) + (png ? 1 : 0);
    for (int x = 0; x < width; ++x) {
      int px = 0, py = 0;
      toPanel(orientation, x, y, pw, ph, px, py);
      bool white = (copy.get()[py * pwb + (px >> 3)] >> (7 - (px & 7))) & 1;
      if (night) white = !white;
      if (white == png) row[x >> 3] |= 0x80 >> (x & 7);  // PNG: 1 = white; PBM: 1 = black
    }
  }
  if (!png) {
    memcpy(blob.data, header, headerLen);
    return true;
  }
  uint8_t* p = blob.data;
  static const uint8_t kSignature[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
  memcpy(p, kSignature, 8);
  p += 8;
  const auto chunk = [&p](const char* type, const size_t len, const auto& fill) {
    put32(p, len);
    memcpy(p + 4, type, 4);
    fill(p + 8);
    put32(p + 8 + len, crc32(0, p + 4, len + 4));
    p += 12 + len;
  };
  chunk("IHDR", 13, [&](uint8_t* d) {
    put32(d, width);
    put32(d + 4, height);
    d[8] = 1;   // bit depth
    d[9] = 0;   // grayscale
    d[10] = 0;  // deflate
    d[11] = 0;  // filter method
    d[12] = 0;  // no interlace
  });
  chunk("IDAT", idat, [&](uint8_t* d) {
    *d++ = 0x78;
    *d++ = 0x01;
    for (size_t at = 0; at < raw;) {
      const size_t n = std::min<size_t>(65535, raw - at);
      *d++ = at + n == raw ? 1 : 0;  // BFINAL, stored
      *d++ = n & 0xFF;
      *d++ = n >> 8;
      *d++ = ~n & 0xFF;
      *d++ = (~n >> 8) & 0xFF;
      memcpy(d, rows + at, n);
      d += n;
      at += n;
    }
    put32(d, adler32(1, rows, raw));
  });
  chunk("IEND", 0, [](uint8_t*) {});
  return true;
}

// --- Paths -----------------------------------------------------------------------

// The protocol's file names are "apps/<id>/..." (installed apps) and "dev/..."
// (the scratch area); nothing else on the card is reachable.
bool resolvePath(const char* in, std::string& out, std::string& why, const bool rootOk = false) {
  const size_t len = in ? strlen(in) : 0;
  if (!len || len > kPathMax) {
    why = "path missing or longer than 200 bytes";
    return false;
  }
  std::vector<std::string> parts;
  std::string part;
  for (size_t i = 0; i <= len; ++i) {
    const char c = in[i];
    if (c == '/' || c == '\0') {
      if (part.empty() || part == "." || part == "..") {
        why = "empty, . or .. path segment";
        return false;
      }
      parts.push_back(part);
      part.clear();
      continue;
    }
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' ||
          c == '-')) {
      why = "only A-Z a-z 0-9 . _ - and / in paths";
      return false;
    }
    part += c;
  }
  if (parts[0] == "apps") {
    if (parts.size() >= 2 && !apps::validId(parts[1].c_str())) {
      why = "apps/<id>: not a valid app id";
      return false;
    }
    out = sdpaths::kAppsDir;
  } else if (parts[0] == "dev") {
    out = sdpaths::kDevDir;
  } else {
    why = "paths start with apps/<id>/ or dev/";
    return false;
  }
  if (parts.size() == 1 && !rootOk) {
    why = "name a file or folder below apps/ or dev/";
    return false;
  }
  for (size_t i = 1; i < parts.size(); ++i) out += "/" + parts[i];
  return true;
}

std::string parentOf(const std::string& path) { return path.substr(0, path.rfind('/')); }

// --- Requests ----------------------------------------------------------------------

struct Ctx {
  GfxRenderer& renderer;
  MappedInputManager& input;
  const std::string& id;
  JsonObjectConst args;
};
using Handler = void (*)(Ctx&);
struct Command {
  const char* name;
  const char* args;  // JSON: argument -> type ("?" marks optional)
  bool devMode;      // needs 开发者模式
  const char* help;
  Handler run;
};
extern const Command kCommands[];  // defined below the handlers
extern const size_t kCommandCount;

// --- Pending app operations (they wait for screens to close or open) -------------

enum class Step : uint8_t { None, Stopping, Starting };
struct Pending {
  Step step = Step::None;
  std::string id;   // request id (raw JSON)
  std::string cmd;  // app.stop | app.install | app.run | app.uninstall
  std::string app;
  std::string from;  // app.install: the package folder
  bool runAfter = false;
  bool forced = false;  // the stack was closed for it
  uint32_t since = 0;
  uint32_t deadline = 0;
  uint32_t exitCount = 0;
} pending;

bool busy(const std::string& id) {
  if (pending.step == Step::None) return false;
  sendError(id, "busy", "%s of %s is still in progress", pending.cmd.c_str(), pending.app.c_str());
  return true;
}

void finishPending() { pending = Pending{}; }

// Asks the app in front to return (BOBO_EV_EXIT); something on top of it (the
// keyboard) or a load error page closes with the whole stack instead.
void beginStop() {
  pending.step = Step::Stopping;
  pending.since = bobo::time::millis();
  pending.deadline = bobo::time::millis() + 3500;
  pending.forced = false;
  pending.exitCount = ElfAppActivity::lastExit().count;
  ElfAppActivity* app = ElfAppActivity::current();
  const auto names = activityManager.stackNames();
  if (app && app->appRunning() && !names.empty() && names.back() == "ElfApp") {
    app->requestExit();
  } else {
    activityManager.goToApps();
    pending.forced = true;
    pending.deadline = bobo::time::millis() + 6000;
  }
}

void beginStart(GfxRenderer& renderer, MappedInputManager& input) {
  apps::registry().invalidate();
  const apps::AppInfo* app = apps::registry().find(pending.app);
  if (!app) {
    sendError(pending.id, "not_installed", "no app %s (app.list shows the installed ones)", pending.app.c_str());
    finishPending();
    return;
  }
  auto screen = apps::makeAppActivity(*app, renderer, input);
  if (!screen) {
    sendError(pending.id, "cannot_open", "%s has no screen to open", pending.app.c_str());
    finishPending();
    return;
  }
  activityManager.pushActivity(std::move(screen));
  if (!app->hasElf) {
    Reply reply(pending.id);
    auto data = reply.data();
    data["id"] = pending.app;
    data["kind"] = app->builtin != apps::Builtin::None ? "builtin" : (app->hasUi || app->hasMcp) ? "cloud" : "page";
    data["started"] = true;
    reply.send();
    finishPending();
    return;
  }
  pending.step = Step::Starting;
  pending.since = bobo::time::millis();
  pending.deadline = bobo::time::millis() + 8000;
  pending.exitCount = ElfAppActivity::lastExit().count;
}

// Moves a package folder into place as an installed app; the installed copy's
// state.json and user/ survive, as with a store update.
bool installFrom(const std::string& from, const std::string& appId, std::string& why) {
  if (!apps::installStaged(appId, from, "dev", why)) return false;
  apps::registry().invalidate();
  mcp::invalidateCatalog();
  LOG_INF("DEV", "installed %s from %s", appId.c_str(), from.c_str());
  return true;
}

void afterStop(GfxRenderer& renderer, MappedInputManager& input) {
  const auto& exit = ElfAppActivity::lastExit();
  if (pending.cmd == "app.stop") {
    Reply reply(pending.id);
    auto data = reply.data();
    data["id"] = pending.app;
    data["ms"] = bobo::time::millis() - pending.since;
    if (exit.count != pending.exitCount) {
      data["code"] = exit.code;
      data["stack_left"] = exit.stackLeft;
      data["forced"] = exit.forced;
    }
    data["clean"] = exit.count != pending.exitCount && !exit.forced;
    reply.send();
    finishPending();
  } else if (pending.cmd == "app.install") {
    std::string why;
    if (!installFrom(pending.from, pending.app, why)) {
      sendError(pending.id, "install_failed", "%s", why.c_str());
      finishPending();
    } else if (pending.runAfter) {
      beginStart(renderer, input);
    } else {
      Reply reply(pending.id);
      reply.data()["id"] = pending.app;
      reply.send();
      finishPending();
    }
  } else if (pending.cmd == "app.run") {
    beginStart(renderer, input);
  } else if (pending.cmd == "app.uninstall") {
    const bool ok = apps::registry().uninstall(pending.app);
    if (ok) {
      Reply reply(pending.id);
      reply.data()["id"] = pending.app;
      reply.send();
    } else {
      sendError(pending.id, "uninstall_failed", "could not remove %s", pending.app.c_str());
    }
    finishPending();
  } else {
    finishPending();
  }
}

void stepPending(GfxRenderer& renderer, MappedInputManager& input) {
  if (pending.step == Step::Stopping) {
    if (!ElfAppActivity::current()) {
      pending.step = Step::None;
      afterStop(renderer, input);
    } else if (static_cast<int32_t>(bobo::time::millis() - pending.deadline) > 0) {
      if (!pending.forced) {
        // It ignored BOBO_EV_EXIT: close the screen, which stops its task after the grace period.
        activityManager.goToApps();
        pending.forced = true;
        pending.deadline = bobo::time::millis() + 6000;
      } else {
        sendError(pending.id, "stop_timeout", "%s did not stop", pending.app.c_str());
        finishPending();
      }
    }
  } else if (pending.step == Step::Starting) {
    const ElfAppActivity* app = ElfAppActivity::current();
    const auto& exit = ElfAppActivity::lastExit();
    if (app && app->appId() == pending.app && app->appRunning()) {
      Reply reply(pending.id);
      auto data = reply.data();
      data["id"] = pending.app;
      data["kind"] = "elf";
      data["started"] = true;
      data["ms"] = bobo::time::millis() - pending.since;
      reply.send();
      finishPending();
    } else if (app && app->appId() == pending.app && !app->loadError().empty()) {
      sendError(pending.id, "load_failed", "%s: %s (the reason is in the log: bobo.py logs)", pending.app.c_str(),
                app->loadError().c_str());
      finishPending();
    } else if (exit.count != pending.exitCount && exit.id == pending.app) {
      Reply reply(pending.id);
      auto data = reply.data();
      data["id"] = pending.app;
      data["kind"] = "elf";
      data["started"] = true;
      data["exited"] = true;
      data["code"] = exit.code;
      reply.send();
      finishPending();
    } else if (static_cast<int32_t>(bobo::time::millis() - pending.deadline) > 0) {
      sendError(pending.id, "start_timeout", "%s did not start", pending.app.c_str());
      finishPending();
    }
  }
}

// --- Log subscription -------------------------------------------------------------

struct LogSlot {
  uint32_t t;
  char app[49];
  char text[kLogText];
};
std::atomic<bool> logSubscribed{false};
bobo::os::MutexHandle logLock = nullptr;
LogSlot* logSlots = nullptr;  // PSRAM ring, allocated by the first log.subscribe
size_t logHead = 0, logCount = 0;
uint32_t logDropped = 0;
char logFilter[49] = "";

void drainLogs() {
  if (!logSlots) return;
  for (int i = 0; i < 8; ++i) {
    uint32_t dropped = 0, t = 0;
    std::string app, text;  // copies: the slot is free again once the lock is given back
    if (!bobo::os::mutex_lock(logLock, bobo::os::ms(20))) return;
    if (!logCount && !logDropped) {
      bobo::os::mutex_unlock(logLock);
      return;
    }
    if (logDropped) {
      dropped = logDropped;
      logDropped = 0;
    } else {
      const LogSlot& slot = logSlots[logHead];
      app.assign(slot.app);
      text.assign(slot.text);
      t = slot.t;
      logHead = (logHead + 1) % kLogSlots;
      --logCount;
    }
    bobo::os::mutex_unlock(logLock);
    JsonDocument ev(psramJson());
    if (dropped) {
      ev["ev"] = "log.dropped";
      ev["n"] = dropped;
    } else {
      ev["ev"] = "log";
      ev["app"] = app;
      ev["t"] = t;
      ev["msg"] = text;
    }
    emit(ev);
  }
}

// App start and exit events for subscribers.
void watchApps() {
  static const ElfAppActivity* seen = nullptr;
  static uint32_t exits = 0;
  const ElfAppActivity* now = ElfAppActivity::current();
  const auto& exit = ElfAppActivity::lastExit();
  if (logSubscribed.load()) {
    if (now && now != seen && (now->appRunning() || !now->loadError().empty())) {
      JsonDocument ev(psramJson());
      ev["ev"] = "app";
      ev["state"] = now->appRunning() ? "started" : "load_failed";
      ev["app"] = now->appId();
      if (!now->appRunning()) ev["error"] = now->loadError();
      emit(ev);
      seen = now;
    }
    if (exit.count != exits) {
      JsonDocument ev(psramJson());
      ev["ev"] = "app";
      ev["state"] = "exited";
      ev["app"] = exit.id;
      ev["code"] = exit.code;
      ev["stack_left"] = exit.stackLeft;
      ev["forced"] = exit.forced;
      emit(ev);
    }
  }
  if (!now) seen = nullptr;
  exits = exit.count;
}

// --- Uploads (fs.put) ---------------------------------------------------------------

struct Upload {
  bool open = false;
  std::string path, temp;
  size_t size = 0, written = 0, lastOffset = 0, lastLen = 0;
  std::string sha256;  // expected, hex
  std::unique_ptr<crypto::Sha256> hash;
  bobo::storage::File file;
  uint32_t touched = 0;
} upload;

void dropUpload() {
  if (!upload.open) return;
  upload.file.close();
  bobo::storage::remove(upload.temp.c_str());
  upload.hash.reset();
  upload.open = false;
}

// --- Handlers ------------------------------------------------------------------------

void cmdCommands(Ctx& c) {
  Reply reply(c.id);
  auto list = reply.list();
  for (size_t i = 0; i < kCommandCount; ++i) {
    auto item = list.add<JsonObject>();
    item["name"] = kCommands[i].name;
    item["args"] = serialized(kCommands[i].args);
    item["dev_mode"] = kCommands[i].devMode;
    item["help"] = kCommands[i].help;
  }
  reply.send();
}

void cmdInfo(Ctx& c) {
  Reply reply(c.id);
  auto d = reply.data();
  d["protocol"] = kVersion;
  d["font_protocol"] = fontusb::kVersion;
  d["board"] = BoardConfig::ACTIVE.name;
  d["target"] = kTarget;
  d["chip"] = CONFIG_IDF_TARGET;
  d["version"] = CROSSPOINT_VERSION;
  d["build"] = bobocloud::firmwareBuild();
  d["api"] = apps::kApiLevel;
  d["hardware_id"] = bobocloud::hardwareId();
  d["dev_mode"] = SETTINGS.developerMode != 0;
  d["uptime_ms"] = bobo::time::millis();
  auto screen = d["screen"].to<JsonObject>();
  screen["width"] = c.renderer.getScreenWidth();
  screen["height"] = c.renderer.getScreenHeight();
  screen["depth"] = 1;
  screen["orientation"] = orientationName(c.renderer.getOrientation());
  screen["panel_width"] = c.renderer.getDisplayWidth();
  screen["panel_height"] = c.renderer.getDisplayHeight();
  screen["night"] = display.isInverted();
  auto heap = d["heap"].to<JsonObject>();
  heap["internal_free"] = bobo::mem::free_size(bobo::mem::Internal | bobo::mem::Byte);
  heap["internal_largest"] = bobo::mem::largest_free_block(bobo::mem::Internal | bobo::mem::Byte);
  heap["psram_free"] = bobo::mem::free_size(bobo::mem::Psram);
  heap["psram_largest"] = bobo::mem::largest_free_block(bobo::mem::Psram);
  heap["psram_total"] = bobo::mem::total_size(bobo::mem::Psram);
  reply.send();
}

void cmdUiState(Ctx& c) {
  Reply reply(c.id);
  auto d = reply.data();
  const auto names = activityManager.stackNames();
  auto stack = d["stack"].to<JsonArray>();
  for (const auto& name : names) stack.add(name);
  d["current"] = names.empty() ? "" : names.back();
  d["keyboard"] = KeyboardEntryActivity::open();
  if (const ElfAppActivity* app = ElfAppActivity::current()) {
    auto a = d["app"].to<JsonObject>();
    a["id"] = app->appId();
    a["kind"] = "elf";
    a["running"] = app->appRunning();
    if (!app->loadError().empty()) a["error"] = app->loadError();
  } else {
    d["app"] = nullptr;
  }
  const auto& exit = ElfAppActivity::lastExit();
  if (exit.count) {
    auto e = d["last_exit"].to<JsonObject>();
    e["id"] = exit.id;
    e["code"] = exit.code;
    e["stack_left"] = exit.stackLeft;
    e["forced"] = exit.forced;
  }
  auto screen = d["screen"].to<JsonObject>();
  screen["width"] = c.renderer.getScreenWidth();
  screen["height"] = c.renderer.getScreenHeight();
  screen["orientation"] = orientationName(c.renderer.getOrientation());
  reply.send();
}

void cmdCapture(Ctx& c) {
  const char* format = c.args["format"] | "pbm";
  const bool png = !strcmp(format, "png");
  if (!png && strcmp(format, "pbm")) {
    sendError(c.id, "bad_args", "format is pbm or png");
    return;
  }
  int width = 0, height = 0;
  if (!captureScreen(c.renderer, png, width, height)) {
    sendError(c.id, "no_memory", "no PSRAM for the capture");
    return;
  }
  Reply reply(c.id);
  auto d = reply.data();
  d["format"] = png ? "png" : "pbm";
  d["width"] = width;
  d["height"] = height;
  sendBlob(c.id, d);
  reply.send();
}

void cmdBlobGet(Ctx& c) {
  if (!c.args["seq"].is<unsigned>()) {
    sendError(c.id, "bad_args", "seq: the chunk number");
    return;
  }
  const size_t seq = c.args["seq"].as<unsigned>();
  if (!blob.data || seq >= chunkCount()) {
    sendError(c.id, "no_chunk", "no chunk %u (the last capture or fs.get has %u)", static_cast<unsigned>(seq),
              static_cast<unsigned>(chunkCount()));
    return;
  }
  writeFrame(chunkFrame(c.id, seq, true));
}

bool point(Ctx& c, const char* xKey, const char* yKey, int& x, int& y) {
  if (!c.args[xKey].is<int>() || !c.args[yKey].is<int>()) return false;
  x = c.args[xKey].as<int>();
  y = c.args[yKey].as<int>();
  return x >= 0 && y >= 0 && x < c.renderer.getScreenWidth() && y < c.renderer.getScreenHeight();
}

void cmdTap(Ctx& c) {
  int x = 0, y = 0;
  if (!point(c, "x", "y", x, y)) {
    sendError(c.id, "bad_args", "x, y: a point on the %dx%d screen", c.renderer.getScreenWidth(),
              c.renderer.getScreenHeight());
    return;
  }
  if (c.args["long"] | false)
    MappedInputManager::injectLongTap(x, y);
  else
    MappedInputManager::injectTap(x, y);
  Reply reply(c.id);
  reply.data()["x"] = x;
  reply.data()["y"] = y;
  reply.send();
}

void cmdSwipe(Ctx& c) {
  const int w = c.renderer.getScreenWidth(), h = c.renderer.getScreenHeight();
  int x1 = 0, y1 = 0, x2 = 0, y2 = 0;
  const char* dir = c.args["dir"] | "";
  if (!strcmp(dir, "left")) {
    x1 = w * 3 / 4, y1 = h / 2, x2 = w / 4, y2 = h / 2;
  } else if (!strcmp(dir, "right")) {
    x1 = w / 4, y1 = h / 2, x2 = w * 3 / 4, y2 = h / 2;
  } else if (!strcmp(dir, "up")) {
    x1 = w / 2, y1 = h * 3 / 4, x2 = w / 2, y2 = h / 4;
  } else if (!strcmp(dir, "down")) {
    x1 = w / 2, y1 = h / 4, x2 = w / 2, y2 = h * 3 / 4;
  } else if (!point(c, "x1", "y1", x1, y1) || !point(c, "x2", "y2", x2, y2)) {
    sendError(c.id, "bad_args", "dir (left, right, up, down) or x1, y1, x2, y2");
    return;
  }
  MappedInputManager::injectSwipe(x1, y1, x2, y2);
  Reply reply(c.id);
  auto d = reply.data();
  d["x1"] = x1;
  d["y1"] = y1;
  d["x2"] = x2;
  d["y2"] = y2;
  reply.send();
}

void cmdKey(Ctx& c) {
  using B = MappedInputManager::Button;
  static constexpr struct {
    const char* name;
    B button;
  } kKeys[] = {{"back", B::Back},        {"confirm", B::Confirm},       {"left", B::Left},
               {"right", B::Right},      {"up", B::Up},                 {"down", B::Down},
               {"page_back", B::PageBack}, {"page_forward", B::PageForward}};
  const char* name = c.args["key"] | "";
  if (!strcmp(name, "home")) {
    activityManager.goHome(true);
  } else {
    const auto* key = std::find_if(std::begin(kKeys), std::end(kKeys), [name](const auto& k) { return !strcmp(k.name, name); });
    if (key == std::end(kKeys)) {
      sendError(c.id, "bad_args", "key: back, confirm, left, right, up, down, page_back, page_forward or home");
      return;
    }
    MappedInputManager::injectButtonPress(key->button);
    MappedInputManager::injectButtonRelease(key->button);
  }
  Reply reply(c.id);
  reply.data()["key"] = name;
  reply.send();
}

void cmdText(Ctx& c) {
  const char* text = c.args["text"] | "";
  const bool submit = c.args["submit"] | false;
  if (!KeyboardEntryActivity::injectText(text, submit)) {
    sendError(c.id, "no_keyboard", "no keyboard on screen: open the text field first (input.tap)");
    return;
  }
  Reply reply(c.id);
  reply.data()["typed"] = strlen(text);
  reply.send();
}

void cmdList(Ctx& c) {
  std::string path, why;
  if (!resolvePath(c.args["path"] | "", path, why, true)) {
    sendError(c.id, "bad_path", "%s", why.c_str());
    return;
  }
  if (path == sdpaths::kDevDir) bobo::storage::ensureDirectoryExists(path.c_str());
  bobo::storage::File dir = bobo::storage::open(path.c_str());
  if (!dir || !dir.isDirectory()) {
    sendError(c.id, "not_found", "no folder %s", c.args["path"] | "");
    return;
  }
  Reply reply(c.id);
  auto entries = reply.data()["entries"].to<JsonArray>();
  char name[128];
  int count = 0;
  for (bobo::storage::File entry = dir.openNextFile(); entry && count < 500; entry = dir.openNextFile(), ++count) {
    if (!entry.getName(name, sizeof(name))) continue;
    auto item = entries.add<JsonObject>();
    item["name"] = name;
    item["dir"] = entry.isDirectory();
    if (!entry.isDirectory()) item["size"] = entry.fileSize();
  }
  reply.send();
}

void cmdGet(Ctx& c) {
  std::string path, why;
  if (!resolvePath(c.args["path"] | "", path, why)) {
    sendError(c.id, "bad_path", "%s", why.c_str());
    return;
  }
  bobo::storage::File file;
  if (!bobo::storage::exists(path.c_str()) || !bobo::storage::openFileForRead("DEV", path, file) || file.isDirectory()) {
    sendError(c.id, "not_found", "no file %s", c.args["path"] | "");
    return;
  }
  const size_t size = file.fileSize();
  const size_t offset = c.args["offset"] | 0u;
  if (offset > size) {
    sendError(c.id, "bad_args", "offset past the end (%u bytes)", static_cast<unsigned>(size));
    return;
  }
  const size_t length = std::min<size_t>(c.args["length"] | static_cast<unsigned>(size - offset), size - offset);
  if (length > kBlobMax) {
    sendError(c.id, "too_large", "read at most %u bytes per request (offset, length)", static_cast<unsigned>(kBlobMax));
    return;
  }
  if (!blob.allocate(length)) {
    sendError(c.id, "no_memory", "no PSRAM for %u bytes", static_cast<unsigned>(length));
    return;
  }
  file.seek(offset);
  size_t got = 0;
  while (got < length) {
    const int n = file.read(blob.data + got, length - got);
    if (n <= 0) break;
    got += n;
  }
  file.close();
  if (got != length) {
    blob.reset();
    sendError(c.id, "read_failed", "read %u of %u bytes", static_cast<unsigned>(got), static_cast<unsigned>(length));
    return;
  }
  Reply reply(c.id);
  auto d = reply.data();
  d["path"] = c.args["path"] | "";
  d["file_size"] = size;
  d["offset"] = offset;
  sendBlob(c.id, d);
  reply.send();
}

void cmdPut(Ctx& c) {
  const char* op = c.args["op"] | "";
  if (!strcmp(op, "begin")) {
    std::string path, why;
    if (!resolvePath(c.args["path"] | "", path, why)) {
      sendError(c.id, "bad_path", "%s", why.c_str());
      return;
    }
    const char* sha = c.args["sha256"] | "";
    if (!c.args["size"].is<unsigned>() || strlen(sha) != 64) {
      sendError(c.id, "bad_args", "begin needs size and sha256 (64 hex digits)");
      return;
    }
    dropUpload();
    bobo::storage::ensureDirectoryExists(parentOf(path).c_str());
    upload.path = path;
    upload.temp = path + ".part";
    upload.size = c.args["size"].as<unsigned>();
    upload.written = upload.lastOffset = upload.lastLen = 0;
    upload.sha256 = sha;
    for (char& ch : upload.sha256) ch = static_cast<char>(tolower(static_cast<unsigned char>(ch)));
    upload.hash.reset(new (std::nothrow) crypto::Sha256());
    if (!upload.hash || !bobo::storage::openFileForWrite("DEV", upload.temp, upload.file)) {
      upload.hash.reset();
      sendError(c.id, "write_failed", "cannot create %s", upload.temp.c_str());
      return;
    }
    upload.open = true;
    upload.touched = bobo::time::millis();
    Reply reply(c.id);
    reply.data()["chunk_max"] = kPutChunkMax;
    reply.send();
    return;
  }
  if (!upload.open) {
    sendError(c.id, "no_upload", "start with op begin");
    return;
  }
  upload.touched = bobo::time::millis();
  if (!strcmp(op, "data")) {
    std::vector<uint8_t> bytes;
    const size_t offset = c.args["offset"] | 0u;
    if (!base64Decode(c.args["data"] | "", bytes) || bytes.size() > kPutChunkMax) {
      sendError(c.id, "bad_args", "data: base64, at most %u bytes", static_cast<unsigned>(kPutChunkMax));
      return;
    }
    if (hex32(crc32(0, bytes.data(), bytes.size())) != (c.args["crc32"] | "")) {
      sendError(c.id, "crc_mismatch", "chunk at %u arrived damaged: send it again", static_cast<unsigned>(offset));
      return;
    }
    // The answer to the last chunk was lost and it came again: already written.
    const bool repeat = offset == upload.lastOffset && bytes.size() == upload.lastLen && offset + bytes.size() == upload.written && upload.lastLen;
    if (!repeat) {
      if (offset != upload.written || upload.written + bytes.size() > upload.size) {
        JsonDocument doc(psramJson());
        doc["id"] = serialized(c.id);
        doc["ok"] = false;
        doc["error"]["code"] = "bad_offset";
        doc["error"]["msg"] = "send the chunk at offset written";
        doc["error"]["written"] = upload.written;
        emit(doc);
        return;
      }
      if (upload.file.write(bytes.data(), bytes.size()) != bytes.size()) {
        dropUpload();
        sendError(c.id, "write_failed", "SD write failed; the upload is dropped");
        return;
      }
      upload.hash->update(bytes.data(), bytes.size());
      upload.written += bytes.size();
      upload.lastOffset = offset;
      upload.lastLen = bytes.size();
    }
    Reply reply(c.id);
    reply.data()["written"] = upload.written;
    reply.send();
  } else if (!strcmp(op, "commit")) {
    if (upload.written != upload.size) {
      sendError(c.id, "size_mismatch", "%u of %u bytes written", static_cast<unsigned>(upload.written),
                static_cast<unsigned>(upload.size));
      return;
    }
    uint8_t digest[crypto::SHA256_SIZE];
    const bool hashed = upload.hash->finish(digest);
    upload.hash.reset();
    upload.file.close();
    const std::string got = hashed ? hex(digest, sizeof(digest)) : std::string();
    if (got != upload.sha256) {
      bobo::storage::remove(upload.temp.c_str());
      upload.open = false;
      sendError(c.id, "sha256_mismatch", "the file on the card hashes to %s", got.c_str());
      return;
    }
    if (bobo::storage::exists(upload.path.c_str())) bobo::storage::remove(upload.path.c_str());
    const bool moved = bobo::storage::rename(upload.temp.c_str(), upload.path.c_str());
    upload.open = false;
    if (!moved) {
      sendError(c.id, "write_failed", "could not rename the upload into place");
      return;
    }
    Reply reply(c.id);
    auto d = reply.data();
    d["size"] = upload.size;
    d["sha256"] = got;
    reply.send();
  } else if (!strcmp(op, "abort")) {
    dropUpload();
    Reply reply(c.id);
    reply.data()["aborted"] = true;
    reply.send();
  } else {
    sendError(c.id, "bad_args", "op: begin, data, commit or abort");
  }
}

void cmdRemove(Ctx& c) {
  std::string path, why;
  if (!resolvePath(c.args["path"] | "", path, why)) {
    sendError(c.id, "bad_path", "%s", why.c_str());
    return;
  }
  if (!bobo::storage::exists(path.c_str())) {
    sendError(c.id, "not_found", "no %s", c.args["path"] | "");
    return;
  }
  bobo::storage::File probe = bobo::storage::open(path.c_str());
  const bool dir = probe && probe.isDirectory();
  probe.close();
  if (dir && !(c.args["recursive"] | false)) {
    sendError(c.id, "is_folder", "a folder: pass recursive true");
    return;
  }
  const bool ok = dir ? bobo::storage::removeDir(path.c_str()) : bobo::storage::remove(path.c_str());
  if (!ok) {
    sendError(c.id, "remove_failed", "could not remove %s", c.args["path"] | "");
    return;
  }
  if (path.rfind(sdpaths::kAppsDir, 0) == 0) apps::registry().invalidate();
  Reply reply(c.id);
  reply.data()["removed"] = true;
  reply.send();
}

void cmdAppList(Ctx& c) {
  apps::registry().invalidate();
  const bool all = c.args["all"] | false;
  Reply reply(c.id);
  auto list = reply.list();
  for (const auto& app : apps::registry().list()) {
    if (!all && !app.installed()) continue;
    auto item = list.add<JsonObject>();
    item["id"] = app.id;
    item["name"] = app.label();
    if (app.installed()) {
      item["version"] = app.version;
      item["elf"] = app.hasElf;
      item["lua"] = app.hasLua;  // 轻应用 (API 7)
      item["mcp"] = app.hasMcp;
      item["ui"] = app.hasUi;
      item["icon"] = app.hasIcon;
    } else {
      item["builtin"] = true;
    }
  }
  reply.send();
}

bool elfForThisDevice(const std::string& path, std::string& why) {
  bobo::storage::File file;
  uint8_t h[52] = {};
  if (!bobo::storage::openFileForRead("DEV", path, file)) {
    why = "app.elf cannot be read";
    return false;
  }
  const int n = file.read(h, sizeof(h));
  file.close();
  const uint16_t machine = h[18] | (h[19] << 8);
  const uint32_t flags = h[36] | (h[37] << 8) | (h[38] << 16) | (static_cast<uint32_t>(h[39]) << 24);
  char text[160];
  if (n < static_cast<int>(sizeof(h)) || memcmp(h, "\x7f" "ELF", 4)) {
    why = "app.elf is not an ELF file";
  } else if (h[4] != 1 || h[5] != 1 || machine != kElfMachine) {
    snprintf(text, sizeof(text), "app.elf is for e_machine %u; this device needs a --target %s build", machine, kTarget);
    why = text;
  } else if (kElfMachine == 243 && (flags & 0x6) != 0x2) {
    why = "app.elf is not built for the ilp32f float ABI (app-sdk/build.py --target s31)";
  } else {
    return true;
  }
  return false;
}

void cmdInstall(Ctx& c) {
  if (busy(c.id)) return;
  std::string from, why;
  const char* fromArg = c.args["from"] | "";
  if (!resolvePath(fromArg, from, why) || strncmp(fromArg, "dev/", 4) != 0) {
    sendError(c.id, "bad_path", "from: a package folder under dev/ (%s)", why.c_str());
    return;
  }
  std::string manifest;
  if (!bobo::storage::readFileToString("DEV", from + "/app.json", 8 * 1024, manifest)) {
    sendError(c.id, "not_found", "%s/app.json is missing", fromArg);
    return;
  }
  JsonDocument doc(psramJson());
  if (deserializeJson(doc, manifest)) {
    sendError(c.id, "bad_manifest", "app.json is not valid JSON");
    return;
  }
  const char* appId = doc["id"] | "";
  if (!apps::validId(appId)) {
    sendError(c.id, "bad_manifest", "app.json id \"%s\" is not a valid app id", appId);
    return;
  }
  const int api = doc["api"] | 1;
  if (api > apps::kApiLevel) {
    sendError(c.id, "needs_api", "%s needs app API %d, this firmware has %d", appId, api, apps::kApiLevel);
    return;
  }
  const char* elf = doc["elf"] | "";
  if (elf[0] && !elfForThisDevice(from + "/app.elf", why)) {
    sendError(c.id, "wrong_target", "%s", why.c_str());
    return;
  }
  pending = Pending{};
  pending.id = c.id;
  pending.cmd = "app.install";
  pending.app = appId;
  pending.from = from;
  pending.runAfter = c.args["run"] | false;
  pending.since = bobo::time::millis();
  const ElfAppActivity* running = ElfAppActivity::current();
  if (running && (pending.runAfter || running->appId() == pending.app))
    beginStop();  // its files are about to change, or another app replaces it
  else
    afterStop(c.renderer, c.input);
}

void cmdRun(Ctx& c) {
  if (busy(c.id)) return;
  const char* appId = c.args["id"] | "";
  if (!apps::registry().find(appId)) apps::registry().invalidate();
  if (!apps::registry().find(appId)) {
    sendError(c.id, "not_installed", "no app %s (app.list shows the installed ones)", appId);
    return;
  }
  pending = Pending{};
  pending.id = c.id;
  pending.cmd = "app.run";
  pending.app = appId;
  pending.since = bobo::time::millis();
  if (ElfAppActivity::current())
    beginStop();  // one ELF app at a time
  else
    beginStart(c.renderer, c.input);
}

void cmdStop(Ctx& c) {
  if (busy(c.id)) return;
  const ElfAppActivity* app = ElfAppActivity::current();
  const char* appId = c.args["id"] | "";
  // A light app (API 7) in front: its own exit path (stop() runs, then the screen closes).
  if (LuaAppActivity* lua = LuaAppActivity::current(); !app && lua && (!appId[0] || lua->appId() == appId)) {
    lua->requestExit();
    Reply reply(c.id);
    reply.data()["stopping"] = lua->appId();
    reply.send();
    return;
  }
  if (!app || (appId[0] && app->appId() != appId)) {
    sendError(c.id, "not_running", "%s is not running", appId[0] ? appId : "no ELF app");
    return;
  }
  pending = Pending{};
  pending.id = c.id;
  pending.cmd = "app.stop";
  pending.app = app->appId();
  beginStop();
}

void cmdUninstall(Ctx& c) {
  if (busy(c.id)) return;
  const char* appId = c.args["id"] | "";
  if (!strcmp(appId, weread::kPackageId)) {
    sendError(c.id, "confirmation_required", "confirm WeRead data removal on the device");
    return;
  }
  if (!apps::validId(appId) || !bobo::storage::exists(apps::appDir(appId).c_str())) {
    sendError(c.id, "not_installed", "no app %s", appId);
    return;
  }
  pending = Pending{};
  pending.id = c.id;
  pending.cmd = "app.uninstall";
  pending.app = appId;
  pending.since = bobo::time::millis();
  const ElfAppActivity* app = ElfAppActivity::current();
  if (app && app->appId() == appId)
    beginStop();
  else
    afterStop(c.renderer, c.input);
}

void cmdSubscribe(Ctx& c) {
  if (c.args["off"] | false) {
    logSubscribed = false;
  } else {
    if (!logLock) logLock = bobo::os::mutex_create();
    if (!logSlots)
      logSlots = static_cast<LogSlot*>(bobo::mem::calloc(kLogSlots, sizeof(LogSlot), bobo::mem::Psram | bobo::mem::Byte));
    if (!logLock || !logSlots) {
      sendError(c.id, "no_memory", "no memory for the log queue");
      return;
    }
    bobo::os::mutex_lock(logLock);
    snprintf(logFilter, sizeof(logFilter), "%s", c.args["app"] | "");
    bobo::os::mutex_unlock(logLock);
    logSubscribed = true;
  }
  Reply reply(c.id);
  auto d = reply.data();
  d["subscribed"] = logSubscribed.load();
  d["app"] = logFilter[0] ? logFilter : "*";
  reply.send();
}

void cmdCrash(Ctx& c) {
  std::string text;
  Reply reply(c.id);
  auto d = reply.data();
  if (bobo::storage::readFileToString("DEV", sdpaths::kCrashReportJson, 64 * 1024, text)) {
    JsonDocument report(psramJson());
    if (!deserializeJson(report, text)) {
      d["exists"] = true;
      d["report"] = report.as<JsonObjectConst>();
      reply.send();
      return;
    }
  }
  if (bobo::storage::readFileToString("DEV", sdpaths::kCrashReport, 16 * 1024, text)) {
    d["exists"] = true;
    d["text"] = text;  // a report from before the JSON twin existed
  } else {
    d["exists"] = false;
  }
  reply.send();
}

void cmdCrashClear(Ctx& c) {
  bobo::storage::remove(sdpaths::kCrashReportJson);
  bobo::storage::remove(sdpaths::kCrashReport);
  Reply reply(c.id);
  reply.data()["cleared"] = true;
  reply.send();
}

// font.* (FontUsb.cpp, docs/font-protocol.md): the handler fills the reply's data or its error, which
// go out as one frame.
void runFont(Ctx& c, const fontusb::Handler handler) {
  JsonDocument reply(psramJson());
  JsonDocument error(psramJson());
  reply["id"] = serialized(c.id);
  const bool ok = handler(c.renderer, c.input, c.args, reply["data"].to<JsonObject>(), error.to<JsonObject>());
  reply["ok"] = ok;
  if (!ok) {
    reply.remove("data");
    reply["error"] = error.as<JsonObjectConst>();
  }
  emit(reply);
}

// The one command table: dispatch, Developer Mode gating and sys.commands.
const Command kCommands[] = {
    {"sys.commands", "{}", false, "this list", cmdCommands},
    {"sys.info", "{}", false, "board, target, firmware build, app API level, screen, heap, Developer Mode", cmdInfo},
    {"ui.state", "{}", false, "screen stack, the ELF app in front, keyboard, last app exit", cmdUiState},
    {"screen.capture", "{\"format\":\"pbm|png?\"}", false,
     "the screen as the user sees it; chunk events (base64, crc32), then size and sha256", cmdCapture},
    {"blob.get", "{\"seq\":\"int\"}", false, "one chunk of the last capture or fs.get again", cmdBlobGet},
    {"input.tap", "{\"x\":\"int\",\"y\":\"int\",\"long\":\"bool?\"}", false, "tap (or long-press) a screen point",
     cmdTap},
    {"input.swipe", "{\"dir\":\"left|right|up|down?\",\"x1\":\"int?\",\"y1\":\"int?\",\"x2\":\"int?\",\"y2\":\"int?\"}",
     false, "swipe across the screen", cmdSwipe},
    {"input.key", "{\"key\":\"back|confirm|left|right|up|down|page_back|page_forward|home\"}", false,
     "press and release a key (home: go to the home screen)", cmdKey},
    {"input.text", "{\"text\":\"string\",\"submit\":\"bool?\"}", false, "type into the on-screen keyboard", cmdText},
    {"fs.list", "{\"path\":\"apps|apps/<id>/..|dev|dev/..\"}", true, "list a folder", cmdList},
    {"fs.get", "{\"path\":\"string\",\"offset\":\"int?\",\"length\":\"int?\"}", true,
     "read a file (chunk events like screen.capture)", cmdGet},
    {"fs.put",
     "{\"op\":\"begin|data|commit|abort\",\"path\":\"string?\",\"size\":\"int?\",\"sha256\":\"hex?\",\"offset\":\"int?\","
     "\"data\":\"base64?\",\"crc32\":\"hex?\"}",
     true, "write a file in chunks; commit checks the sha256", cmdPut},
    {"fs.rm", "{\"path\":\"string\",\"recursive\":\"bool?\"}", true, "remove a file or folder", cmdRemove},
    {"app.list", "{\"all\":\"bool?\"}", false, "installed apps (all: built-ins too)", cmdAppList},
    {"app.install", "{\"from\":\"dev/<folder>\",\"run\":\"bool?\"}", true,
     "install an uploaded app folder (state.json and user/ are kept)", cmdInstall},
    {"app.run", "{\"id\":\"string\"}", false, "open an app (an ELF app in front is stopped first)", cmdRun},
    {"app.stop", "{\"id\":\"string?\"}", false, "stop the ELF app in front without a reboot", cmdStop},
    {"app.uninstall", "{\"id\":\"string\"}", true, "remove an installed app and its data", cmdUninstall},
    {"log.subscribe", "{\"app\":\"string?\",\"off\":\"bool?\"}", false,
     "stream bobo_log messages and app start/exit as events", cmdSubscribe},
    {"crash.get", "{}", false, "the last crash report (app, registers, backtrace, stack)", cmdCrash},
    {"crash.clear", "{}", true, "delete the crash report", cmdCrashClear},
    // USB font transfer: font families only, every file checked, so no Developer Mode.
    {"font.info", "{}", false, "font families on the card, the system font's state, what would refuse font.begin",
     [](Ctx& c) { runFont(c, fontusb::cmdInfo); }},
    {"font.begin", "{\"family\":\"string\",\"display_name\":\"string?\",\"mode\":\"replace|add?\",\"total\":\"int?\"}",
     false, "start importing one font family (docs/font-protocol.md)", [](Ctx& c) { runFont(c, fontusb::cmdBegin); }},
    {"font.open", "{\"s\":\"int\",\"name\":\"string\",\"size\":\"int\",\"sha256\":\"hex\"}", false,
     "start (or restart) a file of the session", [](Ctx& c) { runFont(c, fontusb::cmdOpen); }},
    {"font.data", "{\"s\":\"int\",\"off\":\"int\",\"len\":\"int\",\"crc\":\"int\"}", false,
     "the next chunk: len raw bytes follow the request line", [](Ctx& c) { runFont(c, fontusb::cmdData); }},
    {"font.close", "{\"s\":\"int\"}", false, "check the file's size and sha256",
     [](Ctx& c) { runFont(c, fontusb::cmdClose); }},
    {"font.commit", "{\"s\":\"int\"}", false, "install the checked files",
     [](Ctx& c) { runFont(c, fontusb::cmdCommit); }},
    {"font.abort", "{\"s\":\"int?\"}", false, "end the session and drop its staged files",
     [](Ctx& c) { runFont(c, fontusb::cmdAbort); }},
    {"font.rm", "{\"family\":\"string\"}", false, "remove an installed font family (not the last system font)",
     [](Ctx& c) { runFont(c, fontusb::cmdRemove); }},
};
const size_t kCommandCount = sizeof(kCommands) / sizeof(kCommands[0]);

bool devNamespace(const char* cmd) {
  static constexpr const char* kSpaces[] = {"sys.", "ui.",  "screen.", "blob.",  "input.",
                                            "fs.",  "app.", "log.",    "crash.", "font."};
  for (const char* space : kSpaces)
    if (!strncmp(cmd, space, strlen(space))) return true;
  return false;
}

}  // namespace

bool handle(const char* json, GfxRenderer& renderer, MappedInputManager& input, bool& userActivity) {
  JsonDocument request(psramJson());
  if (deserializeJson(request, json)) return false;  // WebSetupService answers invalid_json
  const char* cmd = request["cmd"] | "";
  if (!devNamespace(cmd)) return false;
  lastRequestMs = bobo::time::millis();
  userActivity = true;
  std::string id;
  serializeJson(request["id"], id);
  const Command* command = nullptr;
  for (size_t i = 0; i < kCommandCount; ++i)
    if (!strcmp(kCommands[i].name, cmd)) command = &kCommands[i];
  if (!command) {
    sendError(id, "unknown_command", "unknown command %s (sys.commands lists them)", cmd);
    return true;
  }
  if (command->devMode && !SETTINGS.developerMode) {
    sendError(id, "dev_mode_off", "%s needs Developer Mode: turn on 设置 > 系统 > 开发者模式 on the device", cmd);
    return true;
  }
  Ctx ctx{renderer, input, id, request["args"].as<JsonObjectConst>()};
  command->run(ctx);
  return true;
}

void loop(GfxRenderer& renderer, MappedInputManager& input) {
  stepPending(renderer, input);
  if (logSubscribed.load()) drainLogs();
  watchApps();
  if (upload.open && bobo::time::millis() - upload.touched > kPutIdleMs) {
    LOG_ERR("DEV", "upload of %s abandoned", upload.path.c_str());
    dropUpload();
  }
  fontusb::loop();
}

bool hostActive() { return lastRequestMs && bobo::time::millis() - lastRequestMs < kHostActiveMs; }

void appLog(const char* appId, const char* message) {
  if (!logSubscribed.load() || !logLock || !logSlots) return;
  if (!bobo::os::mutex_lock(logLock, bobo::os::ms(50))) return;
  if (logFilter[0] && strcmp(logFilter, appId)) {
    bobo::os::mutex_unlock(logLock);
    return;
  }
  if (logCount == kLogSlots) {  // the host is not keeping up: drop the oldest
    logHead = (logHead + 1) % kLogSlots;
    --logCount;
    ++logDropped;
  }
  LogSlot& slot = logSlots[(logHead + logCount) % kLogSlots];
  slot.t = bobo::time::millis();
  snprintf(slot.app, sizeof(slot.app), "%s", appId);
  snprintf(slot.text, sizeof(slot.text), "%s", message);
  ++logCount;
  bobo::os::mutex_unlock(logLock);
}

}  // namespace devproto
