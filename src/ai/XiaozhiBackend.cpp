// Xiaozhi (xiaozhi.me) voice chat, websocket protocol version 1.
// Verified against api.tenclass.net (tools/helpers/ai/xz-*-probe.mjs):
//  - POST <ota> with Device-Id/Client-Id returns websocket {url, token} and,
//    until the device is added in the xiaozhi.me console, activation {code}.
//    POST <ota>/activate answers 202 while unbound and 200 once bound.
//  - The socket carries JSON control frames and bare Opus packets: 16 kHz
//    60 ms frames up, server-rate (24 kHz) 60 ms frames down. "listen" mode
//    "auto" lets the server detect the end of speech; it answers with stt,
//    then tts start / sentence_start (subtitle) / stop around the audio.
#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <bobo/time.h>
#include <ArduinoJson.h>
#include <BoardConfig.h>
#include <CryptoPsa.h>
#include <DeviceSecret.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <WeReadHttpClient.h>
#include <bobo/mem.h>
#include <esp_mac.h>
#include <esp_system.h>
#include <cstring>
#include <string>
#include <vector>

#include "AudioUtil.h"
#include "BargeIn.h"
#include "CrossPointSettings.h"
#include "OpusCodec.h"
#include "VoiceAssistant.h"
#include "VoiceAudio.h"
#include <bobo/net_ws.h>
#include "mcp/McpService.h"
#include "network/BoBoCloud.h"
#include "util/PsramJson.h"
#include <bobo/sys.h>
namespace voice {
namespace {

constexpr const char* kOtaUrl = "https://api.tenclass.net/xiaozhi/ota/";
constexpr const char* kToolPrefix = "self.";
constexpr size_t kToolsPageBytes = 6000;  // one tools/list reply, before JSON overhead
constexpr uint32_t kUpRate = VoiceAudio::kSampleRate;
constexpr size_t kUpFrame = kUpRate * 60 / 1000;  // 960 samples per packet
constexpr size_t kMaxPacket = 1500;
constexpr size_t kMaxDownFrame = 48000 * 120 / 1000;  // longest Opus frame
constexpr uint32_t kHelloTimeoutMs = 10000;
constexpr uint32_t kThinkingTimeoutMs = 20000;
constexpr uint32_t kIdleTimeoutMs = 90000;
constexpr uint32_t kResumeAfterPlaybackMs = 300;
constexpr uint32_t kActivationPollMs = 3000;
constexpr uint32_t kActivationTimeoutMs = 10 * 60 * 1000;

template <typename T>
T* psramAlloc(size_t count) {
  return static_cast<T*>(bobo::mem::alloc(count * sizeof(T), bobo::mem::Psram));
}

// The language the service is told (the OTA request's "language" and its
// Accept-Language), the UI's. xiaozhi-esp32 sends its Lang::CODE there: the
// name of one of its locale folders (main/assets/locales: zh-CN, zh-TW, en-US,
// ja-JP ...), so English is "en-US", not "en".
const char* serviceLanguage() {
  switch (I18N.getLanguage()) {
    case Language::ZH_TW:
      return "zh-TW";
    case Language::EN:
      return "en-US";
    default:
      return "zh-CN";
  }
}

// Device-Id is the Wi-Fi MAC, as on xiaozhi hardware. Client-Id is a UUID
// derived from the per-device secret, so it is stable without being stored.
struct Identity {
  char mac[18] = {};
  char uuid[37] = {};
};

bool makeIdentity(Identity& id) {
  uint8_t mac[6];
  if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) return false;
  snprintf(id.mac, sizeof(id.mac), "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  uint8_t secret[32];
  if (!deviceSecret(secret)) return false;
  static constexpr char kLabel[] = "xiaozhi-client-id:";
  uint8_t input[sizeof(kLabel) - 1 + sizeof(secret)];
  memcpy(input, kLabel, sizeof(kLabel) - 1);
  memcpy(input + sizeof(kLabel) - 1, secret, sizeof(secret));
  uint8_t h[crypto::SHA256_SIZE];
  if (!crypto::sha256(input, sizeof(input), h)) return false;
  h[6] = (h[6] & 0x0F) | 0x40;  // version 4
  h[8] = (h[8] & 0x3F) | 0x80;  // variant 1
  snprintf(id.uuid, sizeof(id.uuid), "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", h[0], h[1],
           h[2], h[3], h[4], h[5], h[6], h[7], h[8], h[9], h[10], h[11], h[12], h[13], h[14], h[15]);
  return true;
}

// The board description xiaozhi firmware posts (the server only needs the
// identity; the rest shows up in the xiaozhi.me device list).
std::string systemInfo(const Identity& id) {
  JsonDocument doc(psramJson());
  doc["version"] = 2;
  doc["language"] = serviceLanguage();
  doc["flash_size"] = bobo::sys::flash_size();
  doc["minimum_free_heap_size"] = std::to_string(esp_get_minimum_free_heap_size());
  doc["mac_address"] = id.mac;
  doc["uuid"] = id.uuid;
  doc["chip_model_name"] = CONFIG_IDF_TARGET;
  JsonObject app = doc["application"].to<JsonObject>();
  app["name"] = "bobo-os";
  app["version"] = CROSSPOINT_VERSION;
  app["idf_version"] = esp_get_idf_version();
  JsonObject board = doc["board"].to<JsonObject>();
  board["type"] = BoardConfig::ACTIVE.name;
  board["name"] = BoardConfig::ACTIVE.name;
  board["mac"] = id.mac;
  std::string out;
  serializeJson(doc, out);
  return out;
}

bool otaPost(const char* url, const Identity& id, const std::string& body, int& status, std::string& response) {
  char userAgent[64];
  snprintf(userAgent, sizeof(userAgent), "%s/%s", BoardConfig::ACTIVE.name, CROSSPOINT_VERSION);
  const WeReadHttpClient::Header headers[] = {
      {"Device-Id", id.mac},
      {"Client-Id", id.uuid},
      {"Activation-Version", "1"},
      {"User-Agent", userAgent},
      {"Accept-Language", serviceLanguage()},
      {"Content-Type", "application/json"},
  };
  uint8_t rx[1024];
  WeReadHttpClient::RequestOptions options;
  options.method = "POST";
  options.headers = headers;
  options.headerCount = sizeof(headers) / sizeof(headers[0]);
  options.body = reinterpret_cast<const uint8_t*>(body.data());
  options.bodySize = body.size();
  options.timeoutMs = 10000;
  options.readBuffer = rx;
  options.readBufferSize = sizeof(rx);
  response.clear();
  auto onData = [&](const uint8_t* data, size_t len) {
    if (response.size() + len > 16 * 1024) return false;
    response.append(reinterpret_cast<const char*>(data), len);
    return true;
  };
  status = 0;
  return WeReadHttpClient::request(url, options, onData, nullptr, status) == WeReadHttpClient::Result::Ok;
}

class XiaozhiBackend final : public Backend {
 public:
  explicit XiaozhiBackend(VoiceAssistant& owner) : a_(owner), down_(24000, kUpRate) {}
  ~XiaozhiBackend() override { close(); }

  bool open() override;
  bool pump() override;
  void close() override;
  void say(const char* text) override;
  void interrupt() override;

 private:
  enum class Ota : uint8_t { Ready, NeedsActivation, Failed };

  static void onMessage(void* ctx, bool binary, uint8_t* data, size_t len) {
    auto* self = static_cast<XiaozhiBackend*>(ctx);
    if (binary)
      self->play(data, len);
    else
      self->handle(reinterpret_cast<char*>(data), len);
  }
  Ota checkOta();
  bool waitForActivation();
  bool connect();
  void handle(char* json, size_t len);
  void onHello(JsonDocument& doc);
  void onMcp(JsonVariantConst request);
  void pollTools();
  void play(const uint8_t* packet, size_t len);
  void listen();
  void stopListening(Phase next);
  void sendMic();
  void watchForBargeIn();
  bool send(JsonDocument& doc);

  VoiceAssistant& a_;
  // Voice barge-in is local detection while the reply plays (BargeIn.h).
  BargeIn mode_ = BargeIn::KeyOnly;
  BargeInDetector detector_;
  bool aborted_ = false;  // ignore the aborted reply's tts frames until the next turn
  Identity id_;
  bobo::net::WsClient ws_;
  OpusEnc enc_;
  OpusDec dec_;
  Resampler down_;
  std::string wsUrl_;
  std::string wsToken_;
  char code_[16] = {};
  char session_[64] = {};
  bool ready_ = false;  // server hello received
  bool listening_ = false;
  bool ttsStopped_ = false;
  bool speaking_ = false;
  bool playedAudio_ = false;
  bool newTurn_ = false;
  uint32_t phaseSince_ = 0;
  uint32_t idleSince_ = 0;
  uint32_t drainedAt_ = 0;
  int16_t* mic_ = nullptr;  // one 60 ms uplink frame
  size_t micFill_ = 0;
  uint8_t* packet_ = nullptr;   // encoded uplink frame
  int16_t* decoded_ = nullptr;  // downlink frame at the server rate
  int16_t* pcm16_ = nullptr;    // the same at 16 kHz
  // tools/call requests running on mcp::service(); answered from pump().
  struct ToolCall {
    uint32_t id;        // 0: the service queue was full
    std::string rpcId;  // the request's JSON-RPC id, as JSON
  };
  std::vector<ToolCall> toolCalls_;
};

XiaozhiBackend::Ota XiaozhiBackend::checkOta() {
  int status = 0;
  std::string response;
  if (!otaPost(kOtaUrl, id_, systemInfo(id_), status, response) || status != 200) {
    LOG_ERR("VOICE", "xiaozhi OTA failed: HTTP %d", status);
    return Ota::Failed;
  }
  JsonDocument doc(psramJson());
  if (deserializeJson(doc, response)) return Ota::Failed;
  wsUrl_ = doc["websocket"]["url"] | "";
  wsToken_ = doc["websocket"]["token"] | "";
  snprintf(code_, sizeof(code_), "%s", doc["activation"]["code"] | "");
  if (code_[0]) return Ota::NeedsActivation;
  return wsUrl_.empty() ? Ota::Failed : Ota::Ready;
}

bool XiaozhiBackend::waitForActivation() {
  char text[256];
  snprintf(text, sizeof(text), tr(STR_AI_XZ_ACTIVATE_FMT), code_);
  a_.clearReply();
  a_.appendReply(text);
  a_.setPhase(Phase::Activating);
  // BoBo 网页据此一键绑定；离开这里（绑定成功、超时或停止）时撤回。
  bobocloud::setXiaozhiActivation(code_);
  struct Withdraw {
    ~Withdraw() { bobocloud::setXiaozhiActivation(""); }
  } withdraw;
  std::string activateUrl = kOtaUrl;
  if (activateUrl.back() != '/') activateUrl += '/';
  activateUrl += "activate";
  const uint32_t start = bobo::time::millis();
  while (!a_.stopRequested() && bobo::time::millis() - start < kActivationTimeoutMs) {
    int status = 0;
    std::string response;
    otaPost(activateUrl.c_str(), id_, "{}", status, response);
    if (status == 200) {
      LOG_INF("VOICE", "xiaozhi device activated");
      a_.clearReply();
      return checkOta() == Ota::Ready;
    }
    for (uint32_t waited = 0; waited < kActivationPollMs && !a_.stopRequested(); waited += 100) bobo::time::delay(100);
  }
  if (!a_.stopRequested()) a_.setError(tr(STR_AI_XZ_BIND_TIMEOUT));
  return false;
}

bool XiaozhiBackend::connect() {
  // The token is used as-is when it already carries a scheme ("Bearer x").
  std::string auth = wsToken_.find(' ') == std::string::npos ? "Bearer " + wsToken_ : wsToken_;
  char headers[384];
  snprintf(headers, sizeof(headers), "Authorization: %s\r\nProtocol-Version: 1\r\nDevice-Id: %s\r\nClient-Id: %s\r\n",
           auth.c_str(), id_.mac, id_.uuid);
  if (!ws_.connect(wsUrl_.c_str(), headers, 15000)) return false;
  JsonDocument hello(psramJson());
  hello["type"] = "hello";
  hello["version"] = 1;
  hello["transport"] = "websocket";
  hello["features"]["mcp"] = true;  // the server then drives MCP over "mcp" messages
  JsonObject audio = hello["audio_params"].to<JsonObject>();
  audio["format"] = "opus";
  audio["sample_rate"] = kUpRate;
  audio["channels"] = 1;
  audio["frame_duration"] = 60;
  std::string out;
  serializeJson(hello, out);
  return ws_.sendText(out.data(), out.size());
}

bool XiaozhiBackend::open() {
  if (!makeIdentity(id_)) {
    a_.setError(tr(STR_AI_ERR_DEVICE_ID));
    return false;
  }
  voiceAudio().prepare(VoiceAudio::Purpose::Chat);  // the module wakes during the OTA check below
  mode_ = SETTINGS.aiBargeIn == static_cast<uint8_t>(BargeIn::KeyOnly) ? BargeIn::KeyOnly : BargeIn::Voice;
  mic_ = psramAlloc<int16_t>(kUpFrame);
  packet_ = psramAlloc<uint8_t>(kMaxPacket);
  decoded_ = psramAlloc<int16_t>(kMaxDownFrame);
  pcm16_ = psramAlloc<int16_t>(kMaxDownFrame);
  if (!mic_ || !packet_ || !decoded_ || !pcm16_ || !enc_.begin(kUpRate)) {
    a_.setError(tr(STR_AI_ERR_MEMORY));
    return false;
  }
  switch (checkOta()) {
    case Ota::Failed:
      a_.setError(tr(STR_AI_XZ_CONNECT));
      return false;
    case Ota::NeedsActivation:
      if (!waitForActivation()) return false;
      break;
    case Ota::Ready:
      break;
  }
  a_.setPhase(Phase::Connecting);
  if (!voiceAudio().begin(VoiceAudio::Purpose::Chat)) {
    a_.setError(tr(STR_AI_ERR_AUDIO));
    return false;
  }
  if (!connect()) {
    a_.setError(tr(STR_AI_XZ_CONNECT));
    return false;
  }
  phaseSince_ = bobo::time::millis();
  return true;  // listen() runs once the server hello arrives
}

void XiaozhiBackend::close() {
  for (const auto& call : toolCalls_) mcp::service().cancel(call.id);
  toolCalls_.clear();
  ws_.close();
  voiceAudio().setCapture(false);
  enc_.end();
  dec_.end();
  bobo::mem::free(mic_);
  bobo::mem::free(packet_);
  bobo::mem::free(decoded_);
  bobo::mem::free(pcm16_);
  mic_ = nullptr;
  packet_ = nullptr;
  decoded_ = nullptr;
  pcm16_ = nullptr;
}

bool XiaozhiBackend::send(JsonDocument& doc) {
  doc["session_id"] = session_;
  std::string out;
  serializeJson(doc, out);
  return ws_.sendText(out.data(), out.size());
}

void XiaozhiBackend::say(const char* text) {
  if (!ready_) return;
  stopListening(Phase::Thinking);
  // What a wake word sends: the server treats the text as the user's turn.
  JsonDocument doc(psramJson());
  doc["type"] = "listen";
  doc["state"] = "detect";
  doc["text"] = text;
  send(doc);
}

// Barge-in: tell the server to stop the reply, drop what is queued for the
// speaker and start a new turn. Late audio of the aborted reply is ignored by
// play() (listening) and its tts frames by handle() (aborted_).
void XiaozhiBackend::interrupt() {
  if (!ready_ || listening_) return;
  LOG_INF("VOICE", "xiaozhi abort");
  JsonDocument doc(psramJson());
  doc["type"] = "abort";
  send(doc);
  aborted_ = true;
  a_.cancelReplyEvents();
  voiceAudio().flushSpeaker();
  listen();
}

// Voice mode, while the reply plays: the mic keeps capturing (nothing is
// sent); talking over the echo interrupts.
void XiaozhiBackend::watchForBargeIn() {
  auto& audio = voiceAudio();
  for (int frames = 0; frames < 2; ++frames) {
    micFill_ += audio.readMic(mic_ + micFill_, kUpFrame - micFill_, 0);
    if (micFill_ < kUpFrame) return;
    micFill_ = 0;
    if (detector_.feed(mic_, kUpFrame, voiceAudio().speakerLevel())) {
      LOG_INF("VOICE", "barge-in (voice, mic %u over expected %u)", unsigned(detector_.last()),
              unsigned(detector_.expected()));
      interrupt();
      return;
    }
  }
}

void XiaozhiBackend::listen() {
  auto& audio = voiceAudio();
  audio.flushMic();  // drop the tail of our own reply picked up by the mic
  audio.setCapture(true);
  micFill_ = 0;
  listening_ = true;
  speaking_ = false;
  ttsStopped_ = false;
  newTurn_ = true;
  idleSince_ = phaseSince_ = bobo::time::millis();
  JsonDocument doc(psramJson());
  doc["type"] = "listen";
  doc["state"] = "start";
  doc["mode"] = "auto";
  send(doc);
  a_.setPhase(Phase::Listening);
}

void XiaozhiBackend::stopListening(Phase next) {
  if (listening_) {
    listening_ = false;
    if (mode_ == BargeIn::KeyOnly) voiceAudio().setCapture(false);
    detector_.reset();
    micFill_ = 0;
  }
  phaseSince_ = bobo::time::millis();
  a_.setPhase(next);
}

void XiaozhiBackend::sendMic() {
  auto& audio = voiceAudio();
  for (int frames = 0; frames < 2; ++frames) {
    micFill_ += audio.readMic(mic_ + micFill_, kUpFrame - micFill_, 0);
    if (micFill_ < kUpFrame) return;
    micFill_ = 0;
    const int bytes = enc_.encode(mic_, kUpFrame, packet_, kMaxPacket);
    if (bytes <= 0) {
      LOG_ERR("VOICE", "opus encode: %d", bytes);
      return;
    }
    if (!ws_.sendBinary(packet_, static_cast<size_t>(bytes))) return;
  }
}

void XiaozhiBackend::play(const uint8_t* packet, size_t len) {
  if (listening_ || !ready_) return;  // stale audio from an aborted reply
  const int samples = dec_.decode(packet, len, decoded_, kMaxDownFrame);
  if (samples <= 0) {
    LOG_ERR("VOICE", "opus decode: %d", samples);
    return;
  }
  const size_t n = down_.process(decoded_, static_cast<size_t>(samples), pcm16_, kMaxDownFrame);
  auto& audio = voiceAudio();
  for (size_t off = 0; off < n && !a_.stopRequested();) {
    const size_t wrote = audio.writeSpeaker(pcm16_ + off, n - off, 200);
    playedAudio_ |= wrote > 0;
    off += wrote;
  }
  phaseSince_ = bobo::time::millis();
}

void XiaozhiBackend::onHello(JsonDocument& doc) {
  snprintf(session_, sizeof(session_), "%s", doc["session_id"] | "");
  const uint32_t rate = doc["audio_params"]["sample_rate"] | 24000;
  if (!dec_.begin(rate)) {
    a_.setError(tr(STR_AI_ERR_MEMORY));
    return;
  }
  down_ = Resampler(rate, kUpRate);
  ready_ = true;
  LOG_INF("VOICE", "xiaozhi downlink %u Hz", unsigned(rate));
  listen();
}

// MCP server side of the device (JSON-RPC 2.0 inside "mcp" messages). Tools
// carry xiaozhi's "self." prefix, which marks device-local tools.
void XiaozhiBackend::onMcp(JsonVariantConst request) {
  const char* method = request["method"] | "";
  if (request["id"].isNull()) return;  // notifications need no answer
  JsonDocument reply(psramJson());
  reply["type"] = "mcp";
  JsonObject payload = reply["payload"].to<JsonObject>();
  payload["jsonrpc"] = "2.0";
  payload["id"] = request["id"];
  if (!strcmp(method, "initialize")) {
    JsonObject result = payload["result"].to<JsonObject>();
    result["protocolVersion"] = "2024-11-05";
    result["capabilities"]["tools"].to<JsonObject>();
    result["serverInfo"]["name"] = "bobo-reader";
    result["serverInfo"]["version"] = CROSSPOINT_VERSION;
  } else if (!strcmp(method, "tools/list")) {
    // Device tools plus installed apps' tools (mcp::Service), paged like
    // xiaozhi-esp32 does so one reply stays a modest WebSocket frame.
    JsonArray list = payload["result"]["tools"].to<JsonArray>();
    const auto& all = a_.tools();
    size_t i = static_cast<size_t>(atoi(request["params"]["cursor"] | "0"));
    size_t bytes = 0;
    for (; i < all.size(); ++i) {
      const size_t size = all[i].name.size() + all[i].description.size() + all[i].schema.size() + 64;
      if (bytes && bytes + size > kToolsPageBytes) break;
      bytes += size;
      JsonObject tool = list.add<JsonObject>();
      tool["name"] = std::string(kToolPrefix) + all[i].name.c_str();
      tool["description"] = all[i].description;
      tool["inputSchema"] = serialized(all[i].schema);
    }
    if (i < all.size()) payload["result"]["nextCursor"] = std::to_string(i);
  } else if (!strcmp(method, "tools/call")) {
    // Runs on the MCP service so audio keeps flowing; pollTools() answers.
    const char* name = request["params"]["name"] | "";
    if (!strncmp(name, kToolPrefix, strlen(kToolPrefix))) name += strlen(kToolPrefix);
    std::string args;
    serializeJson(request["params"]["arguments"], args);
    std::string rpcId;
    serializeJson(request["id"], rpcId);
    toolCalls_.push_back({mcp::service().submit(name, args.c_str(), VoiceAssistant::kToolTimeoutMs), std::move(rpcId)});
    // The device's own tools (the sheet's card, then "用了 这台设备").
    a_.setToolBusy(tr(STR_AI_THIS_DEVICE));
    return;
  } else {
    payload["error"]["code"] = -32601;
    payload["error"]["message"] = "Method not found";
  }
  send(reply);
}

void XiaozhiBackend::pollTools() {
  for (size_t i = 0; i < toolCalls_.size();) {
    std::string output;
    bool ok = false;
    if (!toolCalls_[i].id) {
      output = R"({"error":"busy: too many tool calls in progress"})";
    } else if (!mcp::service().poll(toolCalls_[i].id, output, ok)) {
      ++i;
      continue;
    }
    JsonDocument reply(psramJson());
    reply["type"] = "mcp";
    JsonObject payload = reply["payload"].to<JsonObject>();
    payload["jsonrpc"] = "2.0";
    payload["id"] = serialized(toolCalls_[i].rpcId);
    JsonObject result = payload["result"].to<JsonObject>();
    JsonObject text = result["content"].to<JsonArray>().add<JsonObject>();
    text["type"] = "text";
    text["text"] = output;
    result["isError"] = !ok;
    send(reply);
    toolCalls_.erase(toolCalls_.begin() + static_cast<std::ptrdiff_t>(i));
    phaseSince_ = bobo::time::millis();
    if (toolCalls_.empty()) a_.setToolDone();
  }
}

void XiaozhiBackend::handle(char* json, size_t len) {
  JsonDocument doc(psramJson());
  if (deserializeJson(doc, json, len)) return;
  const char* type = doc["type"] | "";

  const char* id = doc["session_id"] | "";
  if (ready_ && id[0] && strcmp(id, session_) != 0) return;
  if (!strcmp(type, "llm")) {
    if (ready_ && !aborted_ && doc["emotion"].is<const char*>()) {
      a_.setReplyEmotion(events::fromToken(doc["emotion"].as<const char*>()));
    }
  } else if (!strcmp(type, "tts")) {
    const char* state = doc["state"] | "";
    if (aborted_) {
      // Frames of the reply we aborted; its stop ends them.
      if (!strcmp(state, "stop")) aborted_ = false;
      return;
    }
    if (!strcmp(state, "start")) {
      if (newTurn_) a_.clearReply();
      newTurn_ = false;
      if (!speaking_) playedAudio_ = false;
      speaking_ = true;
      ttsStopped_ = false;
      down_.reset();
      stopListening(Phase::Speaking);
      if (mode_ != BargeIn::KeyOnly) {
        // Fresh echo floor for this reply; drop mic audio from the wait.
        voiceAudio().flushMic();
        detector_.reset();
        micFill_ = 0;
      }
    } else if (!strcmp(state, "sentence_start")) {
      // "% self.get_device_status..." lines narrate tool calls, not speech.
      const char* text = doc["text"] | "";
      if (speaking_ && text[0] != '%') {
        a_.appendReply(text);
        a_.hintReply();
      }
    } else if (!strcmp(state, "stop")) {
      ttsStopped_ = true;
      phaseSince_ = bobo::time::millis();
    }
  } else if (!strcmp(type, "stt")) {
    speaking_ = ttsStopped_ = false;  // a previous stop cannot finish the new STT
    aborted_ = false;  // a new turn
    a_.newTurn();
    a_.setUserText(doc["text"] | "");
    newTurn_ = false;
    stopListening(Phase::Thinking);
  } else if (!strcmp(type, "mcp")) {
    onMcp(doc["payload"]);
  } else if (!strcmp(type, "hello")) {
    onHello(doc);
  } else if (!strcmp(type, "alert")) {
    a_.setError(doc["message"] | tr(STR_AI_ERR_SERVICE));
  }
}

bool XiaozhiBackend::pump() {
  if (!toolCalls_.empty()) pollTools();
  if (listening_) {
    sendMic();
  } else if (mode_ != BargeIn::KeyOnly && speaking_ && !voiceAudio().speakerIdle()) {
    watchForBargeIn();
  }
  if (!ws_.poll(listening_ ? 5 : 20, &XiaozhiBackend::onMessage, this)) {
    if (!a_.stopRequested()) a_.setError(tr(STR_AI_ERR_DISCONNECTED));
    return false;
  }
  const uint32_t now = bobo::time::millis();
  if (!ready_) {
    if (now - phaseSince_ > kHelloTimeoutMs) {
      a_.setError(tr(STR_AI_XZ_NO_RESPONSE));
      return false;
    }
    return true;
  }
  const bool drained = speaking_ && ttsStopped_ && voiceAudio().speakerIdle();
  if (!drained) drainedAt_ = 0;
  if (drained) {
    if (!drainedAt_) drainedAt_ = now;
    if (now - drainedAt_ > kResumeAfterPlaybackMs) {
      if (!aborted_) a_.completeReply(playedAudio_);
      listen();
    }
  } else if (!listening_ && !speaking_ && toolCalls_.empty() && now - phaseSince_ > kThinkingTimeoutMs) {
    LOG_INF("VOICE", "no reply, listening again");
    listen();
  } else if (listening_ && now - idleSince_ > kIdleTimeoutMs) {
    LOG_INF("VOICE", "idle, ending session");
    return false;
  }
  return true;
}

}  // namespace

std::unique_ptr<Backend> makeXiaozhiBackend(VoiceAssistant& owner) { return makeUniqueNoThrow<XiaozhiBackend>(owner); }

}  // namespace voice
