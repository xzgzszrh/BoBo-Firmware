#include "VoiceAssistant.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <DeviceSecret.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <bobo/mem.h>
#include <bobo/os.h>

#include <cstring>

#include "AiVoices.h"
#include "CapsuleQueue.h"
#include "CapsuleRecorder.h"
#include <bobo/net.h>
#include "PlaybackFocus.h"
#include "VoiceAudio.h"
#include "VoiceTools.h"
#include <bobo/net_https.h>
#include "network/BoBoCloud.h"
#include "network/BoBoCloudOrigin.h"
#include <bobo/time.h>
namespace voice {
namespace {

// Copies `src` into `dst` (capacity `cap`) at `offset`, never splitting a UTF-8 sequence.
void copyUtf8(char* dst, size_t cap, size_t offset, const char* src) {
  size_t n = strlen(src);
  if (offset + n >= cap) {
    n = cap - 1 - offset;
    while (n > 0 && (static_cast<uint8_t>(src[n]) & 0xC0) == 0x80) n--;
  }
  memcpy(dst + offset, src, n);
  dst[offset + n] = 0;
}

class Guard {
 public:
  explicit Guard(bobo::os::MutexHandle lock) : lock_(lock) { bobo::os::mutex_lock(lock_); }
  ~Guard() { bobo::os::mutex_unlock(lock_); }

 private:
  bobo::os::MutexHandle lock_;
};

// A chat needs this much internal RAM (I2S DMA, Wi-Fi/lwIP buffers, the
// audio task control blocks); below it the session would die mid-handshake,
// so it refuses to start with a clear message instead.
constexpr size_t kMinInternalFree = 28 * 1024;
constexpr size_t kMinInternalBlock = 8 * 1024;

// BoBoLite (E39P1, no PSRAM): a voice chat does not fit. What it keeps in PSRAM
// elsewhere is internal RAM here: the chat task's stack (16 KB), the Opus
// encoder and decoder (~20 + ~18 KB) and their pseudo-stack (20 KB), the mic
// path (~22 KB), the WebSocket and JSON buffers - next to TLS (~40 KB) and
// Wi-Fi (~40 KB), well past the ~100-150 KB the board has free. So start()
// refuses it up front with its own message: nothing is allocated, no session
// dies half-way. The 闪念胶囊 still record (CapsuleRecorder).
#if defined(BOBO_LITE) && BOBO_LITE
constexpr bool kVoiceChatFits = false;
#else
constexpr bool kVoiceChatFits = true;
#endif

}  // namespace

const char* phaseLabel(Phase phase) {
  switch (phase) {
    case Phase::Connecting:
      return tr(STR_AI_PHASE_CONNECTING);
    case Phase::Activating:
      return tr(STR_AI_PHASE_ACTIVATING);
    case Phase::Listening:
      return tr(STR_AI_PHASE_LISTENING);
    case Phase::Thinking:
      return tr(STR_AI_PHASE_THINKING);
    case Phase::Speaking:
      return tr(STR_AI_PHASE_SPEAKING);
    case Phase::Error:
      return tr(STR_AI_PHASE_ERROR);
    default:
      return tr(STR_AI_PHASE_ENDED);
  }
}

bool VoiceAssistant::gateway(std::string& url, std::string& authorization) const {
  Guard g(lock_);
  if (stopRequested_) return false;
  url = gatewayUrl_;
  authorization = gatewayAuth_;
  return !url.empty();
}

bool VoiceAssistant::sessionContext(std::string& json, std::string& owner) const {
  Guard g(lock_);
  if (stopRequested_ || !context_ || context_->json.empty()) return false;
  json = context_->json;
  owner = context_->owner;
  return true;
}

void VoiceAssistant::releaseIdleContextLocked() {
  if (context_ && context_->json.empty() && !context_->ackPending) context_.reset();
}

void VoiceAssistant::setContextAck(const agent::Ack& ack) {
  {
    Guard g(lock_);
    if (!context_) context_ = makeUniqueNoThrow<ContextSlot>();
    if (context_) {
      context_->ack = ack;
      context_->ackPending = true;
    } else {
      // The ops it settles stay pending in the book and ride the next BoBo session
      // again (same ids, the server applies each once).
      LOG_ERR("VOICE", "no memory for the context ack: dropped");
    }
    if (stopRequested_) return;
    state_.usedReading = ack.usedReading;
    state_.usedMemory = ack.usedMemory;
  }
  bump();
}

bool VoiceAssistant::takeContextAck(agent::Ack& out) {
  if (!lock_) return false;
  Guard g(lock_);
  if (!context_ || !context_->ackPending) return false;
  out = context_->ack;
  context_->ackPending = false;
  releaseIdleContextLocked();
  return true;
}

void VoiceAssistant::prepareOnCaller(Route route, std::string& url, std::string& auth) {
  bobo::net::request();  // asks the radio's task for the join, returns at once
  bobo::net::https::trimIdle(true);         // the session's internal RAM: no kept-alive TLS beside it
  if (route == Route::Xiaozhi) {
    uint8_t secret[32];
    deviceSecret(secret);  // NVS, cached after the first read
  }
  if (route == Route::Cloud) bobocloud::aiGateway(url, auth);  // token from NVS
}

bool VoiceAssistant::start(Route route) {
  // Refused before anything is prepared (no radio, no audio); the chat page shows why.
  const char* refusal = nullptr;
  if (route != Route::Xiaozhi && route != Route::Cloud) {
    refusal = tr(STR_AI_ERR_NO_ROUTE);
  } else if (!kVoiceChatFits) {
    refusal = tr(STR_AI_ERR_VOICE_LITE);
  } else if (route == Route::Cloud && !bobocloud::origin::configured) {
    refusal = tr(STR_AI_SERVICE_GONE);
  }
  if (refusal) {
    stop();
    if (!lock_) lock_ = bobo::os::mutex_create();
    if (!lock_) return false;
    Guard g(lock_);
    state_ = Snapshot{};
    state_.phase = Phase::Error;
    copyUtf8(state_.error, sizeof(state_.error), 0, refusal);
    bump();
    return false;
  }
  // A capsule recording holds the microphone and the Opus pseudo-stack.
  if (capsule::busy() || !playbackFocus::acquire()) return false;
  // The chat goes first: a capsule upload gives up the network (main task).
  capsule::cancelUpload();
  if (!lock_) lock_ = bobo::os::mutex_create();
  // A failed launch has no worker to return a key prewarm. Clean up outside
  // lock_; only the main loop's focus tick may restart the decoder.
  auto failed = [] {
    capsule::cancelPrewarm();
    return false;
  };
  if (!lock_) return failed();
  const uint32_t account = bobocloud::ownerEpoch();  // local, no token or network lookup (owner epoch)
  const size_t freeInternal = bobo::mem::free_size(bobo::mem::Internal);
  const size_t largestInternal = bobo::mem::largest_free_block(bobo::mem::Internal);
  if (!task_ && (freeInternal < kMinInternalFree || largestInternal < kMinInternalBlock)) {
    LOG_ERR("VOICE", "not enough internal RAM to start (free %u, largest %u)", unsigned(freeInternal),
            unsigned(largestInternal));
    setError(tr(STR_AI_ERR_MEMORY_RESTART));
    return failed();
  }
  std::string url, auth;
  prepareOnCaller(route, url, auth);
  // A2: consent changes and the reading-habit projection ride this session's
  // session.update (BoBo only; Xiaozhi has no context slot). SD + readingstats: main task.
  agent::SessionContext context;
  if (route == Route::Cloud) agent::sessionContext(context);
  {
    Guard g(lock_);
    // A completed turn of the previous session that the main loop has not
    // drained yet keeps its own owner; never reset it away with the mailbox.
    if (turnEvents_.take().interaction) {
      carryTurn_ = true;
      carryAccount_ = eventAccount_;
    }
    turnEvents_ = {};
    eventAccount_ = account;
    // Publish the credentials and stop the old backend under the same lock.
    gatewayUrl_ = std::move(url);
    gatewayAuth_ = std::move(auth);
    if (!context.json.empty() && !context_) {
      context_ = makeUniqueNoThrow<ContextSlot>();
      // The consent ops stay pending in the book and ride the next BoBo session.
      if (!context_) LOG_ERR("VOICE", "no memory for the BoBo context: session without it");
    }
    if (context_) {
      context_->json = std::move(context.json);
      context_->owner = std::move(context.owner);
      releaseIdleContextLocked();
    }
    if (task_) {
      // A previous session is still tearing down after stop() (Wi-Fi wait,
      // TLS close, audio shutdown). Don't block the UI task on it: run()
      // starts this session as soon as the old one has ended.
      capsule::handPrewarmToChat();
      restartPending_ = true;
      restartRoute_ = route;
      stopRequested_ = true;
      state_ = Snapshot{};
      state_.route = route;
      state_.phase = Phase::Connecting;
      bump();
      return true;
    }
    state_ = Snapshot{};
    state_.route = route;
    state_.phase = Phase::Connecting;
    pendingSay_[0] = 0;
    route_ = route;
    stopRequested_ = false;
    interruptRequested_ = false;
    bump();
    // TLS plus the Opus encoder's fixed-size locals (its big scratch is in
    // PSRAM), on a PSRAM stack. Created under the lock so run() cannot clear
    // task_ before it is set.
    if (bobo::os::TaskHandle handle = taskStack_.start(&VoiceAssistant::taskEntry, "voice_chat", this, 5, bobo::os::Core::Background)) {
      task_ = handle;
      capsule::handPrewarmToChat();
      return true;
    }
  }
  setError(tr(STR_AI_ERR_TASK));
  return failed();
}

void VoiceAssistant::stop() {
  if (lock_) {
    Guard g(lock_);
    restartPending_ = false;
    stopRequested_ = true;
    // A2: the session's context is never read again (sessionContext() refuses after a
    // stop and the next start() brings its own); an ack still waiting keeps the slot.
    if (context_) {
      context_->json.clear();
      context_->json.shrink_to_fit();
      context_->owner.clear();
      releaseIdleContextLocked();
    }
    // Closing the sheet ends the turn in flight (no new face, no reward for an
    // unfinished turn) but keeps one that already completed for the system pump.
    turnEvents_.cancel();
    state_ = Snapshot{};
    bump();
  }
}

void VoiceAssistant::snapshot(Snapshot& out) const {
  if (!lock_) {
    out = Snapshot{};
    return;
  }
  Guard g(lock_);
  out = state_;
  out.revision = revision_;
  out.micPeak = voiceAudio().micPeak();
}

void VoiceAssistant::setPhase(Phase phase) {
  {
    Guard g(lock_);
    if (stopRequested_ || state_.phase == phase) return;
    state_.phase = phase;
    if (phase != Phase::Thinking) state_.toolBusy = false;
  }
  LOG_INF("VOICE", "phase -> %s (internal heap %u, low %u)", phaseLabel(phase),
          unsigned(bobo::mem::free_size(bobo::mem::Internal)),
          unsigned(bobo::mem::min_free_size(bobo::mem::Internal)));
  bump();
}

void VoiceAssistant::setUserText(const char* text) {
  {
    Guard g(lock_);
    if (stopRequested_) return;
    copyUtf8(state_.user, sizeof(state_.user), 0, text);
    turnEvents_.noteInput(state_.user[strspn(state_.user, " \t\r\n")] != 0);
  }
  bump();
}

void VoiceAssistant::setReplyEmotion(events::Emotion face) {
  Guard g(lock_);
  if (!stopRequested_ && !interruptRequested_) turnEvents_.face(face, true);
}

void VoiceAssistant::hintReply() {
  Guard g(lock_);
  if (!stopRequested_ && !interruptRequested_) turnEvents_.face(events::replyHint(state_.reply), false);
}

void VoiceAssistant::completeReply(bool playedAudio) {
  Guard g(lock_);
  if (stopRequested_ || interruptRequested_) return;
  const bool hasText = state_.reply[strspn(state_.reply, " \t\r\n")] != 0;
  turnEvents_.face(events::replyHint(state_.reply), false);
  turnEvents_.completed(playedAudio || hasText);
}

void VoiceAssistant::cancelReplyEvents() {
  Guard g(lock_);
  turnEvents_.cancel();
}

// Drained by the system pump (pet/PetBridge.cpp) on every main-loop pass,
// whatever page is in front. The owner fence is applied by the consumer
// (pet::aiInteraction checks the epoch itself); a closed chat yields no new face
// because stop() cancels the turn and the setters refuse after stop.
events::Signals VoiceAssistant::takePetSignals(uint32_t& ownerEpoch) {
  if (!lock_) return {};
  Guard g(lock_);
  if (carryTurn_) {  // the previous session's completed turn first, under its own owner
    carryTurn_ = false;
    ownerEpoch = carryAccount_;
    events::Signals carried;
    carried.interaction = true;
    return carried;
  }
  ownerEpoch = eventAccount_;
  return turnEvents_.take();
}

#if !defined(BOBO_DEV_TOOLS) || BOBO_DEV_TOOLS
bool VoiceAssistant::devInjectTurn(events::Emotion face, bool completedTurn) {
  if (!lock_) lock_ = bobo::os::mutex_create();
  if (!lock_) return false;
  Guard g(lock_);
  if (task_) return false;  // a live session owns the mailbox
  if (turnEvents_.take().interaction) {  // never drop an undrained real turn
    carryTurn_ = true;
    carryAccount_ = eventAccount_;
  }
  turnEvents_ = {};
  eventAccount_ = bobocloud::ownerEpoch();
  // Exactly what a backend reports for one round: user input, the reply's
  // emotion (explicit, as Xiaozhi's llm.emotion), then a delivered reply.
  turnEvents_.noteInput(true);
  if (face != events::Emotion::None) turnEvents_.face(face, true);
  if (completedTurn) turnEvents_.completed(true);
  return true;
}

bool VoiceAssistant::devCompleteTurn() {
  if (!lock_) return false;
  Guard g(lock_);
  if (task_) return false;
  turnEvents_.completed(true);  // the reply of the turn devInjectTurn(face, false) opened
  return true;
}
#endif

void VoiceAssistant::clearReply() {
  {
    Guard g(lock_);
    if (stopRequested_) return;
    state_.reply[0] = 0;
  }
  bump();
}

void VoiceAssistant::appendReply(const char* text) {
  {
    Guard g(lock_);
    if (stopRequested_) return;
    copyUtf8(state_.reply, sizeof(state_.reply), strlen(state_.reply), text);
  }
  bump();
}

void VoiceAssistant::setError(const char* message, const bool offline) {
  {
    Guard g(lock_);
    if (task_ && stopRequested_) return;
    turnEvents_.cancel();
    copyUtf8(state_.error, sizeof(state_.error), 0, message);
    state_.phase = Phase::Error;
    state_.offline = offline;
  }
  LOG_ERR("VOICE", "%s", message);
  bump();
}

void VoiceAssistant::newTurn() {
  {
    Guard g(lock_);
    if (stopRequested_) return;
    turnEvents_.nextTurn();
    if (!state_.user[0] && !state_.reply[0] && !state_.tool[0] && !state_.cardId[0] && !state_.toolBusy) return;
    state_.user[0] = 0;
    state_.reply[0] = 0;
    state_.tool[0] = 0;
    state_.toolBusy = false;
    state_.cardId[0] = 0;
    state_.cardTitle[0] = 0;
    state_.cardWhen[0] = 0;
    state_.cardUndone = false;
  }
  bump();
}

void VoiceAssistant::setTool(const char* label) {
  if (!label || !label[0]) return;
  {
    Guard g(lock_);
    if (stopRequested_ || !strcmp(state_.tool, label)) return;
    copyUtf8(state_.tool, sizeof(state_.tool), 0, label);
  }
  LOG_INF("VOICE", "tool: %s", label);
  bump();
}

void VoiceAssistant::setToolBusy(const char* label) {
  {
    Guard g(lock_);
    if (stopRequested_) return;
    if (label && label[0]) copyUtf8(state_.tool, sizeof(state_.tool), 0, label);
    if (!state_.toolBusy) state_.toolSince = bobo::time::millis();
    state_.toolBusy = true;
  }
  LOG_INF("VOICE", "tool: %s (calling)", label ? label : "");
  bump();
}

void VoiceAssistant::setToolDone() {
  uint32_t ms = 0;
  {
    Guard g(lock_);
    if (stopRequested_ || !state_.toolBusy) return;
    state_.toolBusy = false;
    ms = bobo::time::millis() - state_.toolSince;
  }
  LOG_INF("VOICE", "tool done in %lu ms", static_cast<unsigned long>(ms));
  bump();
}

void VoiceAssistant::setCard(const char* id, const char* title, const char* when, const uint8_t glyph,
                             const bool created) {
  if (!id || !id[0]) return;
  if (strlen(id) >= sizeof(state_.cardId)) {
    // A cut id would make 撤销 drop another row (or none).
    LOG_ERR("VOICE", "card id too long (%u bytes)", unsigned(strlen(id)));
    return;
  }
  {
    Guard g(lock_);
    if (stopRequested_) return;
    copyUtf8(state_.cardId, sizeof(state_.cardId), 0, id);
    copyUtf8(state_.cardTitle, sizeof(state_.cardTitle), 0, title ? title : "");
    copyUtf8(state_.cardWhen, sizeof(state_.cardWhen), 0, when ? when : "");
    state_.cardGlyph = glyph;
    state_.cardUndone = false;
    state_.cardNew = created;
  }
  LOG_INF("VOICE", "card: %s (%s)", id, created ? "new" : "changed");
  bump();
}

bool VoiceAssistant::undoCard(const char* id) {
  if (!lock_ || !id || !id[0]) return false;
  {
    Guard g(lock_);
    if (state_.cardUndone || strcmp(state_.cardId, id) != 0) return false;
    state_.cardUndone = true;
  }
  bump();
  return true;
}

void VoiceAssistant::say(const char* text) {
  if (!lock_) return;
  Guard g(lock_);
  copyUtf8(pendingSay_, sizeof(pendingSay_), 0, text);
}

void VoiceAssistant::deliverSay(Backend& backend) {
  char text[sizeof(pendingSay_)];
  {
    Guard g(lock_);
    if (!pendingSay_[0]) return;
    memcpy(text, pendingSay_, sizeof(text));
    pendingSay_[0] = 0;
  }
  backend.say(text);
}

void VoiceAssistant::taskEntry(void* self) {
  static_cast<VoiceAssistant*>(self)->run();
  PsramTask::finish();
}

void VoiceAssistant::run() {
  for (;;) {
    runSession();
    Guard g(lock_);
    if (restartPending_) {
      // The UI asked for a new session while this one was ending.
      restartPending_ = false;
      route_ = restartRoute_;
      state_ = Snapshot{};
      state_.route = route_;
      state_.phase = Phase::Connecting;
      pendingSay_[0] = 0;
      stopRequested_ = false;
      interruptRequested_ = false;
      bump();
      LOG_INF("VOICE", "restarting session");
      continue;
    }
    if (state_.phase != Phase::Error) state_.phase = Phase::Idle;
    bump();
    task_ = nullptr;
    break;
  }
  LOG_INF("VOICE", "session ended");
}

void VoiceAssistant::runSession() {
  std::unique_ptr<Backend> backend;
  // The chat holds Wi-Fi for the whole session, as the user's need (no backoff wait).
  // prepareOnCaller() asked for the join (the radio's task does it); this task (PSRAM stack) only waits.
  // The chat has the radio and the internal RAM to itself: no background TLS beside it, a
  // running job finishes first (NetworkStartup).
  bobo::net::Exclusive alone(&stopRequested_);
  bobo::net::Lease wifi(true, /*user=*/true);
  if (!wifi.wait(15000, &stopRequested_)) {
    if (!stopRequested_) setError(tr(STR_AI_OFFLINE_TITLE), /*offline=*/true);
  } else if (route_ == Route::Cloud || route_ == Route::Xiaozhi) {
    backend = route_ == Route::Cloud ? makeRealtimeBackend(*this) : makeXiaozhiBackend(*this);
    if (!backend) setError(tr(STR_AI_ERR_MEMORY));
  } else {
    setError(tr(STR_AI_ERR_NO_ROUTE));
  }
  if (backend) {
    {
      // Modem sleep holds every packet until the next beacon: tens to hundreds
      // of milliseconds on each round trip of the handshake and of every turn.
      bobo::net::Transfer noModemSleep;
      // Before open(): both routes announce tools while connecting. The MCP
      // service usually has the list cached; a rebuild after an app change is
      // waited for briefly, otherwise the previous list is used. A service
      // without tool calls (MOSS Live) skips the wait.
      if (route_ == Route::Xiaozhi || selectedServiceHas(kCapTools)) tools_ = mcp::service().tools(kToolsWaitMs);
      if (!stopRequested_ && backend->open()) {
        while (!stopRequested_ && backend->pump()) {
          deliverSay(*backend);
          if (interruptRequested_.exchange(false)) backend->interrupt();
        }
      }
    }
    // The session is over (sheet closed, error, idle): the radio's need and the full-speed
    // transfer end here; the radio lingers as usual while the rest is torn down.
    wifi.release();
    backend->close();
    backend.reset();
  }
  tools_.reset();
  voiceAudio().end();
}

const mcp::ToolVector& VoiceAssistant::tools() const {
  static const mcp::ToolVector kNone;
  return tools_ ? tools_->tools : kNone;
}

bool VoiceAssistant::callTool(const char* name, JsonObjectConst args, std::string& out) {
  std::string json;
  serializeJson(args, json);
  return mcp::service().call(name, json.c_str(), out, kToolTimeoutMs, &stopRequested_);
}

VoiceAssistant& assistant() {
  static VoiceAssistant instance;
  return instance;
}

}  // namespace voice
