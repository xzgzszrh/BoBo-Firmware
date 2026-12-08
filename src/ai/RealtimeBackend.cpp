// OpenAI-Realtime-compatible voice chat through the BoBo AI gateway: the
// device signs in with its BoBo device token and the gateway holds the
// provider key and bills the account (bobo-cloud API §6.5). The service is the
// one picked in the AI settings (?provider=<id>). StepFun StepAudio realtime is
// relayed as is; for MOSS Live the gateway translates its protocol, so the
// device speaks the same events to both, plus the gateway's own:
// bobo.playback.stop (the service stopped its reply: flush and listen),
// bobo.transcript.replace (the service rewrote the reply text so far),
// bobo.tool (the model called a cloud tool: the sheet names its app) and
// bobo.planner.delta (to-dos the model created or changed: into the planner
// table, the first one onto the sheet's result card).
// Wire format (verified against wss://api.stepfun.com/v1/realtime): JSON text
// frames, audio as base64 PCM16 mono at 24 kHz both ways, server-side VAD.
// The board runs at 16 kHz, so audio is resampled in both directions.
//
// Barge-in (CrossPointSettings::aiBargeIn, see voice::BargeIn):
//  - KeyOnly: half duplex. The mic is muted while the reply plays; only the
//    voice key interrupts.
//  - Voice: the mic keeps capturing during the reply but nothing is sent; a
//    local detector (BargeIn.h) notices the user talking over the echo, cuts
//    the reply and sends that speech as the next turn.
// There is no full duplex (the mic streaming while the reply plays and the
// service's VAD taking the turns), not even for MOSS Live, a full-duplex model:
// the boards have no working echo cancellation (esp-sr AEC is off on the
// 3.97" board, the S31 build has no esp-sr) and the speaker reaches the mic
// about 3x louder than it plays, near clipping. Measured on the 3.97" board:
// with the raw echo sent the server VAD cut every reply within ~4 s, and with
// digital silence sent instead it ended a half-heard noise "turn" mid-reply
// and replaced the answer.
// Interrupting = response.cancel (or cancel the response that is about to be
// created), drop queued playback locally, ignore the cancelled response's
// remaining deltas, listen again.
#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include "apps/WeReadInstall.h"
#include <ArduinoJson.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <bobo/mem.h>

#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "AiProviderSettings.h"
#include "agent/AgentContext.h"
#include "AiVoices.h"
#include "AudioUtil.h"
#include "BargeIn.h"
#include "CrossPointSettings.h"
#include "VoiceAssistant.h"
#include "VoiceAudio.h"
#include <bobo/net_ws.h>
#include "network/BoBoCloud.h"
#include "planner/Agenda.h"
#include "planner/PlannerTable.h"
#include "util/PsramJson.h"
#include <bobo/time.h>
namespace voice {
namespace {

// Covers the S31's post-association stall (WsClient::connect).
constexpr uint32_t kConnectMs = 25000;
constexpr uint32_t kServerRate = 24000;
constexpr size_t kMicChunk = 640;  // 40 ms at 16 kHz
constexpr size_t kMicChunkOut = kMicChunk * kServerRate / VoiceAudio::kSampleRate + 2;
constexpr size_t kAppendCap = 64 + (kMicChunkOut * 2 + 2) / 3 * 4;  // JSON wrapper + base64
constexpr size_t kPreroll = VoiceAudio::kSampleRate / 2;            // speech heard while detecting (500 ms)
constexpr uint32_t kThinkingTimeoutMs = 20000;
constexpr uint32_t kIdleTimeoutMs = 90000;
constexpr uint32_t kResumeAfterPlaybackMs = 300;

template <typename T>
T* psramAlloc(size_t count) {
  return static_cast<T*>(bobo::mem::alloc(count * sizeof(T), bobo::mem::Psram));
}

class RealtimeBackend final : public Backend {
 public:
  explicit RealtimeBackend(VoiceAssistant& owner)
      : a_(owner), up_(VoiceAudio::kSampleRate, kServerRate), down_(kServerRate, VoiceAudio::kSampleRate) {}
  ~RealtimeBackend() override { close(); }

  bool open() override;
  bool pump() override;
  void close() override;
  void say(const char* text) override;
  void interrupt() override;

 private:
  static void onMessage(void* ctx, bool binary, uint8_t* data, size_t len) {
    if (!binary) static_cast<RealtimeBackend*>(ctx)->handle(reinterpret_cast<char*>(data), len);
  }
  void handle(char* json, size_t len);
  void configure();
  void runTool(const char* name, const char* callId, const char* arguments);
  void pollTools();
  void listen(bool dropMic = true);
  void sendMic();
  void appendAudio(const int16_t* pcm, size_t samples);
  void watchForBargeIn();

  void cutReply(bool clearInput);
  void play(const char* b64, size_t len);
  bool send(const JsonDocument& doc);
  bool sendType(const char* type);
  bool replyInProgress() const { return responseActive_ || !voiceAudio().speakerIdle(); }

  VoiceAssistant& a_;
  bobo::net::WsClient ws_;
  Resampler up_;
  Resampler down_;
  BargeIn mode_ = BargeIn::KeyOnly;
  BargeInDetector detector_;
  bool configured_ = false;      // session.updated received
  // A2: the gateway announced "context.v1" (bobo.session) before session.created:
  // session.update may carry bobo_context. Older gateways would forward an
  // unknown field to the service, so nothing is attached without it.
  bool contextFeature_ = false;
  std::string contextOwner_;  // the owner the attached context was built for
  void contextAck(JsonDocument& doc);
  bool listening_ = false;       // the user's turn: mic audio goes to the server
  bool responseActive_ = false;  // between response.created and response.done
  bool responseDone_ = false;
  bool completedReply_ = false;
  bool playedAudio_ = false;
  events::ReplyFence replyFence_;
  bool dropReply_ = false;        // ignore the rest of a cancelled response
  bool replyAudio_ = false;       // this response's audio has started
  bool cancelNext_ = false;       // interrupted while the server was about to answer
  bool toolOutputsSent_ = false;  // this response called tools; ask for the answer
  // Tool calls running on mcp::service(); their outputs go out from pump()
  // as they finish, and the answer is requested once the response is done
  // and every output was sent.
  struct ToolCall {
    uint32_t id;  // 0: the service queue was full
    std::string callId;
  };
  std::vector<ToolCall> toolCalls_;
  bool toolTurnDone_ = false;  // response.done arrived for a response that called tools
  bool heardSpeech_ = false;
  bool serverError_ = false;  // the gateway/provider explained why it ended
  uint32_t phaseSince_ = 0;
  uint32_t idleSince_ = 0;
  uint32_t drainedAt_ = 0;  // when playback was first seen idle after response.done
  int16_t mic_[kMicChunk] = {};
  size_t micFill_ = 0;
  char* append_ = nullptr;      // reusable input_audio_buffer.append frame
  uint8_t* decoded_ = nullptr;  // base64-decoded 24 kHz delta
  size_t decodedCap_ = 0;
  int16_t* pcm16_ = nullptr;    // the same delta at 16 kHz
  int16_t* preroll_ = nullptr;  // mic audio heard while the detector was deciding
  size_t prerollFill_ = 0;
};

bool RealtimeBackend::open() {
  std::string url, authorization;
  if (!a_.gateway(url, authorization)) {
    a_.setError(tr(STR_AI_ERR_NO_TOKEN));
    return false;
  }
  const char* service = selectedService();
  if (!settings::validServiceSlug(service)) {
    a_.setError(tr(STR_AI_SERVICE_GONE));
    return false;
  }
  voiceAudio().prepare(VoiceAudio::Purpose::Chat);  // the module wakes while TLS connects below
  mode_ = SETTINGS.aiBargeIn == static_cast<uint8_t>(BargeIn::KeyOnly) ? BargeIn::KeyOnly : BargeIn::Voice;
  // The gateway picks the service's default model (set in the BoBo back office).
  url += "?provider=";
  url += service;
  append_ = psramAlloc<char>(kAppendCap);
  decodedCap_ = 48 * 1024;
  decoded_ = psramAlloc<uint8_t>(decodedCap_);
  pcm16_ = psramAlloc<int16_t>(decodedCap_ / 2);
  preroll_ = psramAlloc<int16_t>(kPreroll);
  if (!append_ || !decoded_ || !pcm16_ || !preroll_) {
    a_.setError(tr(STR_AI_ERR_MEMORY));
    return false;
  }
  const std::string headers = "Authorization: " + authorization + "\r\nX-BoBo-WeRead-Installed: " +
                              (weread::installed() ? "1\r\n" : "0\r\n");
  if (!ws_.connect(url.c_str(), headers.c_str(), kConnectMs, &a_.stopFlag())) {
    a_.setError(tr(STR_AI_ERR_CLOUD_CONNECT));
    return false;
  }
  if (!voiceAudio().begin(VoiceAudio::Purpose::Chat)) {
    a_.setError(tr(STR_AI_ERR_AUDIO));
    return false;
  }
  phaseSince_ = bobo::time::millis();
  return true;  // configure() runs on session.created
}

void RealtimeBackend::close() {
  for (const auto& call : toolCalls_) mcp::service().cancel(call.id);
  toolCalls_.clear();
  ws_.close();
  voiceAudio().setCapture(false);
  bobo::mem::free(append_);
  bobo::mem::free(decoded_);
  bobo::mem::free(pcm16_);
  bobo::mem::free(preroll_);
  append_ = nullptr;
  decoded_ = nullptr;
  pcm16_ = nullptr;
  preroll_ = nullptr;
}

bool RealtimeBackend::send(const JsonDocument& doc) {
  std::string out;
  serializeJson(doc, out);
  return ws_.sendText(out.data(), out.size());
}

bool RealtimeBackend::sendType(const char* type) {
  char frame[64];
  const int n = snprintf(frame, sizeof(frame), "{\"type\":\"%s\"}", type);
  return ws_.sendText(frame, static_cast<size_t>(n));
}

void RealtimeBackend::configure() {
  JsonDocument doc(psramJson());
  doc["type"] = "session.update";
  JsonObject session = doc["session"].to<JsonObject>();
  const bool tools = selectedServiceHas(kCapTools) && !a_.tools().empty();
  const bool webSearch = SETTINGS.aiWebSearch && selectedServiceHas(kCapWebSearch);
  // In the UI language. Replies are spoken and shown in a small e-ink sheet:
  // short and free of list or Markdown structure (the model numbers lists otherwise).
  std::string instructions = tr(STR_AI_PROMPT);
  if (tools) instructions += tr(STR_AI_PROMPT_TOOLS);
  if (webSearch) instructions += tr(STR_AI_PROMPT_SEARCH);
  session["instructions"] = instructions;
  if (SETTINGS.aiVoice[0] && selectedServiceHas(kCapVoices)) session["voice"] = SETTINGS.aiVoice;
  JsonObject vad = session["turn_detection"].to<JsonObject>();
  vad["type"] = "server_vad";
  // End of the user's turn after this much silence (0.7 s felt sluggish).
  vad["silence_duration_ms"] = 450;
  // StepFun takes the Chat Completions tool shape ({type, function: {...}}),
  // not OpenAI realtime's flat one (verified: tools/helpers/ai/step-tool-probe.mjs).
  JsonArray list = session["tools"].to<JsonArray>();
  if (webSearch) {
    // Built-in tool that runs on StepFun's side; the device sees only the answer.
    JsonObject search = list.add<JsonObject>();
    search["type"] = "web_search";
    JsonObject fn = search["function"].to<JsonObject>();
    fn["description"] = tr(STR_AI_PROMPT_WEB_SEARCH);
    fn["options"]["top_k"] = 5;
    fn["options"]["timeout_seconds"] = 3;
  }
  for (const auto& tool : a_.tools()) {  // device tools plus installed apps' tools
    JsonObject entry = list.add<JsonObject>();
    entry["type"] = "function";
    JsonObject fn = entry["function"].to<JsonObject>();
    fn["name"] = tool.name;
    fn["description"] = tool.description;
    fn["parameters"] = serialized(tool.schema);
  }
  session["tool_choice"] = "auto";
  // A2: consent changes and, when allowed, the reading-habit projection (the
  // gateway strips this field, applies the changes and decides what to use).
  std::string context;
  if (contextFeature_ && a_.sessionContext(context, contextOwner_)) session["bobo_context"] = serialized(context);
  send(doc);
}

// bobo.context: what the account's consent is now, which of our changes it
// took, and what this conversation uses. Parsed here, folded into the SD book
// on the main task (VoiceAssistant::takeContextAck). Never logged beyond counts.
void RealtimeBackend::contextAck(JsonDocument& doc) {
  agent::Ack ack;
  const char* owner = doc["owner"] | "";
  if (contextOwner_.empty() || contextOwner_ != owner || !agent::isUuid(owner)) {
    LOG_ERR("VOICE", "context ack for another account: dropped");
    return;
  }
  memcpy(ack.owner, owner, agent::kUuidLen + 1);
  for (JsonVariantConst c : doc["consent"].as<JsonArrayConst>()) {
    agent::Purpose purpose;
    if (strcmp(c["recipient"] | "", agent::kRecipient) != 0 || !agent::purposeFromToken(c["purpose"] | "", purpose) ||
        !c["granted"].is<bool>() || !c["version"].is<uint32_t>() || ack.stateCount == agent::kPurposes)
      continue;
    ack.states[ack.stateCount++] = {purpose, c["granted"].as<bool>(), c["version"].as<uint32_t>()};
  }
  for (JsonVariantConst r : doc["ops"].as<JsonArrayConst>()) {
    const char* id = r["id"] | "";
    agent::OpResult result;
    if (!agent::isUuid(id) || !agent::outcomeFromToken(r["outcome"] | "", result.outcome) ||
        ack.resultCount == agent::kPurposes)
      continue;
    memcpy(result.id, id, agent::kUuidLen + 1);
    ack.results[ack.resultCount++] = result;
  }
  ack.usedReading = doc["used"]["reading"] | false;
  ack.usedMemory = doc["used"]["memory"] | false;
  LOG_INF("VOICE", "context ack: %u states, %u ops, reading %d, memory %d", unsigned(ack.stateCount),
          unsigned(ack.resultCount), ack.usedReading ? 1 : 0, ack.usedMemory ? 1 : 0);
  a_.setContextAck(ack);
}

// Hands the call to the MCP service and returns at once, so mic and speaker
// audio keep flowing while a slow HTTPS tool runs; pollTools() sends the output.
void RealtimeBackend::runTool(const char* name, const char* callId, const char* arguments) {
  // Garbage arguments become an empty object on the service side.
  toolCalls_.push_back({mcp::service().submit(name, arguments, VoiceAssistant::kToolTimeoutMs), callId});
  toolOutputsSent_ = true;
  // Calls that reach the device run its own tools (the cloud names its apps with bobo.tool).
  a_.setToolBusy(tr(STR_AI_THIS_DEVICE));
}

void RealtimeBackend::pollTools() {
  for (size_t i = 0; i < toolCalls_.size();) {
    std::string output;
    bool ok = false;
    if (!toolCalls_[i].id) {
      output = R"({"error":"busy: too many tool calls in progress"})";
    } else if (!mcp::service().poll(toolCalls_[i].id, output, ok)) {
      ++i;
      continue;
    }
    JsonDocument item(psramJson());
    item["type"] = "conversation.item.create";
    item["item"]["type"] = "function_call_output";
    item["item"]["call_id"] = toolCalls_[i].callId;
    item["item"]["output"] = output;
    send(item);
    toolCalls_.erase(toolCalls_.begin() + static_cast<std::ptrdiff_t>(i));
    phaseSince_ = bobo::time::millis();
    if (toolCalls_.empty()) a_.setToolDone();
  }
  if (toolTurnDone_ && toolCalls_.empty()) {
    // The model asked for tools; have it answer with their results.
    toolTurnDone_ = false;
    toolOutputsSent_ = false;
    JsonDocument create(psramJson());
    create["type"] = "response.create";
    send(create);
    phaseSince_ = bobo::time::millis();
    a_.setPhase(Phase::Thinking);
  }
}

void RealtimeBackend::say(const char* text) {
  if (replyInProgress()) cutReply(true);
  listening_ = false;
  if (mode_ == BargeIn::KeyOnly) voiceAudio().setCapture(false);
  replyFence_.newInput();
  a_.newTurn();
  a_.setUserText(text);
  JsonDocument item(psramJson());
  item["type"] = "conversation.item.create";
  item["item"]["type"] = "message";
  item["item"]["role"] = "user";
  JsonObject part = item["item"]["content"].add<JsonObject>();
  part["type"] = "input_text";
  part["text"] = text;
  send(item);
  sendType("response.create");
  phaseSince_ = bobo::time::millis();
  a_.setPhase(Phase::Thinking);
}

void RealtimeBackend::listen(bool dropMic) {
  auto& audio = voiceAudio();
  if (dropMic) audio.flushMic();  // drop the tail of our own reply picked up by the mic
  audio.setCapture(true);
  micFill_ = 0;
  up_.reset();
  listening_ = true;
  responseDone_ = false;
  heardSpeech_ = false;
  idleSince_ = bobo::time::millis();
  phaseSince_ = bobo::time::millis();
  a_.setPhase(Phase::Listening);
}

// Stops the reply on both ends. `clearInput` also drops audio the server has
// buffered but not yet turned into a user turn (stale when the key cut in;
// it is the user's new speech when the server's own VAD did).
void RealtimeBackend::cutReply(bool clearInput) {
  replyFence_.newInput();
  completedReply_ = false;
  a_.cancelReplyEvents();
  if (responseActive_) {
    sendType("response.cancel");
    dropReply_ = true;
  } else if (!listening_) {
    // The user's turn ended but no response.created yet: cancel that one.
    cancelNext_ = true;
  }
  if (clearInput) sendType("input_audio_buffer.clear");
  voiceAudio().flushSpeaker();
  down_.reset();
  // Tool results for the dropped reply are no longer wanted.
  for (const auto& call : toolCalls_) mcp::service().cancel(call.id);
  toolCalls_.clear();
  a_.setToolDone();
  toolTurnDone_ = false;
  toolOutputsSent_ = false;
  responseDone_ = false;
  drainedAt_ = 0;
}

void RealtimeBackend::interrupt() {
  if (!configured_) return;
  LOG_INF("VOICE", "interrupt (key)");
  cutReply(true);
  listen();
}

void RealtimeBackend::appendAudio(const int16_t* pcm, size_t samples) {
  while (samples > 0) {
    const size_t take = samples < kMicChunk ? samples : kMicChunk;
    int16_t resampled[kMicChunkOut];
    const size_t n = up_.process(pcm, take, resampled, kMicChunkOut);
    pcm += take;
    samples -= take;
    static constexpr char kHead[] = "{\"type\":\"input_audio_buffer.append\",\"audio\":\"";
    size_t len = sizeof(kHead) - 1;
    memcpy(append_, kHead, len);
    len += base64Encode(reinterpret_cast<const uint8_t*>(resampled), n * sizeof(int16_t), append_ + len,
                        kAppendCap - len - 3);
    append_[len++] = '"';
    append_[len++] = '}';
    if (!ws_.sendText(append_, len)) return;
  }
}

void RealtimeBackend::sendMic() {
  auto& audio = voiceAudio();
  for (int chunks = 0; chunks < 4; ++chunks) {
    micFill_ += audio.readMic(mic_ + micFill_, kMicChunk - micFill_, 0);
    if (micFill_ < kMicChunk) return;
    micFill_ = 0;
    appendAudio(mic_, kMicChunk);
  }
}

// While the reply plays (Voice barge-in): listen locally, nothing is
// sent, and cut in when the user talks over the echo. The speech heard while
// deciding is kept and sent as the start of the new turn.
void RealtimeBackend::watchForBargeIn() {
  auto& audio = voiceAudio();
  for (int chunks = 0; chunks < 4; ++chunks) {
    micFill_ += audio.readMic(mic_ + micFill_, kMicChunk - micFill_, 0);
    if (micFill_ < kMicChunk) return;
    micFill_ = 0;
    if (prerollFill_ + kMicChunk > kPreroll) {
      memmove(preroll_, preroll_ + kMicChunk, (prerollFill_ - kMicChunk) * sizeof(int16_t));
      prerollFill_ -= kMicChunk;
    }
    memcpy(preroll_ + prerollFill_, mic_, kMicChunk * sizeof(int16_t));
    prerollFill_ += kMicChunk;
    if (detector_.feed(mic_, kMicChunk, audio.speakerLevel())) {
      LOG_INF("VOICE", "barge-in (voice, mic %u over expected %u)", unsigned(detector_.last()),
              unsigned(detector_.expected()));
      cutReply(true);
      listen(false);
      heardSpeech_ = true;
      appendAudio(preroll_, prerollFill_);
      prerollFill_ = 0;
      return;
    }
  }
}

void RealtimeBackend::play(const char* b64, size_t len) {
  const size_t bytes = base64Decode(b64, len, decoded_, decodedCap_);
  const size_t samples = bytes / sizeof(int16_t);
  const size_t n = down_.process(reinterpret_cast<const int16_t*>(decoded_), samples, pcm16_, decodedCap_ / 2);
  auto& audio = voiceAudio();
  for (size_t off = 0; off < n && !a_.stopRequested();) {
    const size_t wrote = audio.writeSpeaker(pcm16_ + off, n - off, 200);
    playedAudio_ |= wrote > 0;
    off += wrote;
  }
}

void RealtimeBackend::handle(char* json, size_t len) {
  JsonDocument doc(psramJson());
  // Deep enough for the services' echoes: session.updated repeats every tool with its
  // parameter schema (StepFun's reached 22 levels; at ArduinoJson's default 10 the frame
  // was dropped and the session never left 连接中). The gateway now strips that echo.
  const DeserializationError error = deserializeJson(doc, json, len, DeserializationOption::NestingLimit(48));
  if (error) {
    LOG_ERR("VOICE", "realtime frame dropped: %s (%u bytes)", error.c_str(), static_cast<unsigned>(len));
    return;
  }
  const char* type = doc["type"] | "";

  const char* frameId = doc["response_id"] | "";
  if (strcmp(type, "response.created") != 0 && !replyFence_.allows(frameId)) return;
  if (!strcmp(type, "response.audio.delta")) {
    if (dropReply_) return;
    if (!replyAudio_) {  // first audio of the reply
      replyAudio_ = true;
      listening_ = false;
      if (mode_ == BargeIn::KeyOnly) {
        voiceAudio().setCapture(false);
      } else {
        // Fresh echo floor for this reply; drop mic audio from the wait.
        voiceAudio().flushMic();
        detector_.reset();
        prerollFill_ = 0;
        micFill_ = 0;
      }
    }
    a_.setPhase(Phase::Speaking);
    phaseSince_ = bobo::time::millis();
    const char* delta = doc["delta"] | "";
    play(delta, strlen(delta));
  } else if (!strcmp(type, "response.audio_transcript.delta")) {
    if (!dropReply_) a_.appendReply(doc["delta"] | "");
  } else if (!strcmp(type, "response.audio_transcript.done")) {
    if (responseActive_ && !dropReply_ && doc["transcript"].is<const char*>()) {
      a_.clearReply();
      a_.appendReply(doc["transcript"].as<const char*>());
      if (replyFence_.current()) a_.hintReply();
    }
  } else if (!strcmp(type, "input_audio_buffer.speech_started")) {
    replyFence_.newInput();
    completedReply_ = false;
    heardSpeech_ = true;
    cancelNext_ = false;  // a new turn; the response it creates is wanted
    a_.newTurn();
  } else if (!strcmp(type, "input_audio_buffer.speech_stopped")) {
    listening_ = false;
    if (mode_ == BargeIn::KeyOnly) voiceAudio().setCapture(false);
    phaseSince_ = bobo::time::millis();
    a_.setPhase(Phase::Thinking);
  } else if (!strcmp(type, "conversation.item.input_audio_transcription.completed")) {
    a_.setUserText(doc["transcript"] | "");
  } else if (!strcmp(type, "response.created")) {
    const char* id = doc["response"]["id"] | "";
    if (!replyFence_.open(id)) return;  // repeated create
    completedReply_ = playedAudio_ = false;
    responseActive_ = true;
    if (cancelNext_) {
      cancelNext_ = false;
      dropReply_ = true;
      sendType("response.cancel");
      return;
    }
    dropReply_ = false;
    replyAudio_ = false;
    a_.clearReply();
    down_.reset();
    responseDone_ = false;
  } else if (!strcmp(type, "response.function_call_arguments.done")) {
    if (!dropReply_) runTool(doc["name"] | "", doc["call_id"] | "", doc["arguments"] | "{}");
  } else if (!strcmp(type, "response.done")) {
    const char* id = doc["response"]["id"] | "";
    if (!replyFence_.allows(id)) return;
    const bool completed = responseActive_ && replyFence_.finish(id, doc["response"]["status"] | "");
    responseActive_ = false;
    if (dropReply_) {
      // The cancelled response ended; we are already listening again.
      dropReply_ = false;
      toolOutputsSent_ = false;
      return;
    }
    phaseSince_ = bobo::time::millis();
    if (toolOutputsSent_) {
      // The model asked for tools: answer once every output went out.
      toolTurnDone_ = true;
      a_.setPhase(Phase::Thinking);
      pollTools();
      return;
    }
    if (!responseDone_) completedReply_ = completed;
    responseDone_ = true;
  } else if (!strcmp(type, "bobo.playback.stop")) {
    // The service stopped its reply (MOSS Live heard the user cut in): drop
    // what is queued and listen; the reply's response.done follows.
    LOG_INF("VOICE", "reply stopped by the service");
    replyFence_.newInput();
    completedReply_ = false;
    if (responseActive_) dropReply_ = true;
    voiceAudio().flushSpeaker();
    down_.reset();
    responseDone_ = false;
    drainedAt_ = 0;
    listen(false);
    heardSpeech_ = true;
    a_.newTurn();
  } else if (!strcmp(type, "bobo.transcript.replace")) {
    if (!dropReply_) {
      a_.clearReply();
      a_.appendReply(doc["text"] | "");
    }
  } else if (!strcmp(type, "bobo.tool")) {
    // The model called one of the cloud's tools: the sheet shows its app's card
    // until bobo.tool.done (or the answer starts playing, from older gateways).
    a_.setToolBusy(doc["label"] | "");
  } else if (!strcmp(type, "bobo.tool.done")) {
    a_.setToolDone();
  } else if (!strcmp(type, "bobo.planner.delta")) {
    // To-dos the model created or changed: the planner table takes them (the
    // main loop applies them). The sheet's result card shows the first one the
    // answer created (`created`: those ids), else the first one it changed.
    const JsonArrayConst rows = doc["upsert"].as<JsonArrayConst>();
    if (rows.isNull() || rows.size() == 0) return;
    planner::pushDelta(rows);
    JsonVariantConst shown = rows[0];
    bool created = false;
    for (JsonVariantConst r : rows) {
      for (JsonVariantConst id : doc["created"].as<JsonArrayConst>())
        if (strcmp(id | "", r["id"] | "") == 0) created = true;
      if (created) {
        shown = r;
        break;
      }
    }
    planner::Row row;
    planner::parseRow(shown, row);
    a_.setCard(row.id.c_str(), row.title.c_str(), row.when.c_str(), static_cast<uint8_t>(planner::glyphOf(row)),
               created);
  } else if (!strcmp(type, "bobo.session")) {
    // The gateway's hello, before the service's session.created.
    for (JsonVariantConst f : doc["features"].as<JsonArrayConst>())
      if (!strcmp(f | "", "context.v1")) contextFeature_ = true;
  } else if (!strcmp(type, "bobo.context")) {
    contextAck(doc);
  } else if (!strcmp(type, "session.created")) {
    configure();
  } else if (!strcmp(type, "session.updated")) {
    LOG_INF("VOICE", "realtime session ready (barge-in mode %u, web search %u)", unsigned(mode_),
            unsigned(SETTINGS.aiWebSearch));
    if (!configured_) {
      configured_ = true;
      listen();
    }
  } else if (!strcmp(type, "error")) {
    const char* message = doc["error"]["message"] | (doc["message"] | tr(STR_AI_ERR_SERVICE));
    LOG_ERR("VOICE", "realtime error: %s", message);
    // Racing a cancel against the end of a response is harmless.
    if (strstr(message, "cancel") || strstr(message, "no active response")) return;
    a_.setError(message);
    // Balance, sign-in and limit messages from the gateway are shown as sent.
    serverError_ = true;
  }
}

bool RealtimeBackend::pump() {
  if (!toolCalls_.empty() || toolTurnDone_) pollTools();
  if (listening_) {
    sendMic();
  } else if (mode_ != BargeIn::KeyOnly && !voiceAudio().speakerIdle()) {
    watchForBargeIn();
  }
  if (!ws_.poll(listening_ ? 5 : 20, &RealtimeBackend::onMessage, this)) {
    if (!a_.stopRequested() && !serverError_) a_.setError(tr(STR_AI_ERR_DISCONNECTED));
    return false;
  }
  const uint32_t now = bobo::time::millis();
  const bool drained = !listening_ && responseDone_ && voiceAudio().speakerIdle();
  if (!drained) drainedAt_ = 0;
  if (drained) {
    if (!drainedAt_) drainedAt_ = now;
    if (now - drainedAt_ > kResumeAfterPlaybackMs) {
      if (completedReply_) a_.completeReply(playedAudio_);
      listen();
    }
  } else if (!listening_ && !responseDone_ && !responseActive_ && toolCalls_.empty() && !toolTurnDone_ &&
             now - phaseSince_ > kThinkingTimeoutMs) {
    LOG_INF("VOICE", "no reply, listening again");
    listen();
  } else if (listening_ && !heardSpeech_ && now - idleSince_ > kIdleTimeoutMs) {
    LOG_INF("VOICE", "idle, ending session");
    return false;
  }
  return true;
}

}  // namespace

std::unique_ptr<Backend> makeRealtimeBackend(VoiceAssistant& owner) {
  return makeUniqueNoThrow<RealtimeBackend>(owner);
}

}  // namespace voice
