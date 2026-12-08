#pragma once

#include <ArduinoJson.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "AssistantEvents.h"
#include "agent/AgentContext.h"
#include "PsramTask.h"
#include "mcp/McpService.h"

// The worker's handle: bobo::os::TaskHandle (<bobo/os.h>, through PsramTask.h).
struct QueueDefinition;

namespace voice {

// Which voice-chat service the assistant talks to (CrossPointSettings::aiVoiceRoute).
// Cloud: the BoBo AI service picked in the settings (StepFun, MOSS Live...;
// CrossPointSettings::aiService), through the BoBo AI gateway.
enum class Route : uint8_t { Off = 0, Xiaozhi = 1, Cloud = 2 };

enum class Phase : uint8_t {
  Idle,        // no session
  Connecting,  // network / handshake
  Activating,  // waiting for the device to be bound (Snapshot::reply holds the code)
  Listening,   // mic open, waiting for the user
  Thinking,    // user finished, waiting for the reply
  Speaking,    // reply audio playing
  Error,       // session ended with an error (see Snapshot::error)
};

// What the sheet shows: the latest user utterance, the reply to it, the app
// the model used for it and the to-do it created or changed.
struct Snapshot {
  Phase phase = Phase::Idle;
  Route route = Route::Off;
  uint32_t revision = 0;
  uint16_t micPeak = 0;
  // The error is "no network": the sheet offers the Wi-Fi list.
  bool offline = false;
  // The user took the result card's change back (撤销).
  bool cardUndone = false;
  // The card's row is one this answer created: 撤销 drops it. A row it only changed has no 撤销.
  bool cardNew = false;
  // planner::Glyph of the result card's row.
  uint8_t cardGlyph = 0;
  // A2: what the BoBo gateway said it used from this session's context
  // (bobo.context): the sheet names it (本次引用). Never set for Xiaozhi.
  bool usedReading = false;
  bool usedMemory = false;
  // A tool call is in flight (an app's through the gateway, or the device's own):
  // the sheet shows its card, with the seconds since toolSince (millis()).
  bool toolBusy = false;
  uint32_t toolSince = 0;
  char user[384] = {};
  char reply[1536] = {};
  char error[96] = {};
  // The app the model used for this answer (bobo.tool's label, or the device's
  // own tools); empty when none.
  char tool[48] = {};
  // The result card: the first row of the latest bobo.planner.delta. Empty id = none.
  char cardId[40] = {};
  char cardTitle[96] = {};
  char cardWhen[48] = {};
};

// One conversation protocol. All methods run on the assistant task.
class Backend {
 public:
  virtual ~Backend() = default;
  // Connects and configures the session; false (with setError) on failure.
  virtual bool open() = 0;
  // One iteration: stream mic audio, read server events. false ends the session.
  virtual bool pump() = 0;
  virtual void close() = 0;
  // Sends `text` as if the user had said it (serial testing without a voice).
  virtual void say(const char* text) = 0;
  // Barge-in: drops the reply that is playing or pending and listens again.
  virtual void interrupt() = 0;
};

// How the user can cut into a spoken reply (CrossPointSettings::aiBargeIn).
// There is no full duplex (the mic streaming while the reply plays): without
// echo cancellation the service hears its own reply, see RealtimeBackend.cpp.
enum class BargeIn : uint8_t {
  KeyOnly = 0,  // half duplex: mic off while the reply plays, the key interrupts
  Voice = 1,    // mic stays on; speaking clearly over the echo interrupts (local detection)
};

// Owns the conversation task and the state the UI renders. start()/stop() are
// called from the UI task; backends report through the set*/append* methods.
class VoiceAssistant {
 public:
  // How long a session start waits for an out-of-date tool catalog (after an
  // app change). It keeps building for the next session when this runs out;
  // every second here is a second before the user can talk.
  static constexpr uint32_t kToolsWaitMs = 3000;
  // A tool call the model waits for gives up after this.
  static constexpr uint32_t kToolTimeoutMs = 20000;

  // Never blocks: while a previous session is still tearing down, the new one
  // is queued and starts as soon as the old one has ended.
  bool start(Route route);
  // Requests the session to end (and drops a queued restart); the task tears
  // down asynchronously.
  void stop();
  // Asks the running session to cut off the current reply and listen again.
  void interrupt() { interruptRequested_ = true; }
  bool running() const { return task_ != nullptr; }

  uint32_t revision() const { return revision_; }
  void snapshot(Snapshot& out) const;

  void setPhase(Phase phase);
  void setUserText(const char* text);
  // The backends publish only to RAM; the main loop drains this session once.
  void setReplyEmotion(events::Emotion face);
  void hintReply();  // final transcript or Xiaozhi sentence, never user/tool text
  void completeReply(bool playedAudio);
  void cancelReplyEvents();
  // The system-level pet path (pet::pumpAssistantSignals) drains this once per
  // main-loop pass; ownerEpoch is the bobocloud::ownerEpoch() of the turn's session.
  events::Signals takePetSignals(uint32_t& ownerEpoch);
#if !defined(BOBO_DEV_TOOLS) || BOBO_DEV_TOOLS
  // Development builds (serial PET_EMOTION / PET_TURN): one round's events as a
  // backend would report them, for boards without a working voice service.
  // Refused while a session runs.
  bool devInjectTurn(events::Emotion face, bool completedTurn);
  // Completes the turn devInjectTurn(face, false) opened (PET:TURN:END), so a check-in
  // can be placed between the start and the end of one turn.
  bool devCompleteTurn();
#endif
  void clearReply();
  void appendReply(const char* text);
  // `offline`: the session could not start for want of a network.
  void setError(const char* message, bool offline = false);
  // A new user turn: the last exchange (words, reply, app, result card) goes.
  void newTurn();
  // The app the model used for the current answer (the sheet's "用了 ..." chip).
  void setTool(const char* label);
  // A tool call started (`label`: its app, or 这台设备 for the device's own tools)
  // or every one ended: the sheet shows a card while one runs. Any phase other
  // than Thinking ends it too (the answer is playing, or the chat moved on).
  void setToolBusy(const char* label);
  void setToolDone();
  // A to-do the current answer created or changed (the sheet's result card);
  // `glyph` is its planner::Glyph, `created` whether the answer made it.
  // Ignored when the id does not fit the snapshot.
  void setCard(const char* id, const char* title, const char* when, uint8_t glyph, bool created);
  // 撤销 on the result card: marks card `id` as taken back. False when it is no
  // longer the card on the sheet or was taken back already.
  bool undoCard(const char* id);

  // Queues a typed utterance for the running session (see Backend::say).
  void say(const char* text);

  // The session's tools: the device's own plus installed apps' MCP tools, a
  // snapshot of mcp::service()'s catalog taken when the session starts.
  // Assistant task only.
  const mcp::ToolVector& tools() const;
  // Blocking call through mcp::service(); backends should prefer
  // mcp::service().submit()/poll() so audio keeps flowing meanwhile.
  bool callTool(const char* name, JsonObjectConst args, std::string& out);

  bool stopRequested() const { return stopRequested_; }
  const std::atomic<bool>& stopFlag() const { return stopRequested_; }

  // BoBo AI gateway URL and Authorization header, read when the session was
  // started (the session task may not read NVS). False when the device has
  // no BoBo device token yet.
  bool gateway(std::string& url, std::string& authorization) const;

  // A2: the bobo_context JSON of this session (agent::sessionContext, built on
  // the caller when a BoBo session starts) and the owner it was built for;
  // false when there is none. Assistant task.
  bool sessionContext(std::string& json, std::string& owner) const;
  // The gateway's answer to it (assistant task) and the main task taking it
  // (agent::applyAck needs the SD card). One slot: a later ack replaces an
  // earlier one that was not taken (same owner, newer state).
  void setContextAck(const agent::Ack& ack);
  bool takeContextAck(agent::Ack& out);

 private:
  // Everything that touches flash, done on the caller's stack before the
  // session task (PSRAM stack) runs: Wi-Fi start, device token and secret.
  void prepareOnCaller(Route route, std::string& url, std::string& auth);
  static void taskEntry(void* self);
  void run();
  void runSession();
  void bump() { revision_++; }
  // Hands a queued say() to the backend; called on the assistant task.
  void deliverSay(Backend& backend);

  std::atomic<bobo::os::TaskHandle> task_{nullptr};
  // Only start() creates it; a render-task snapshot may race the first launch.
  // Once published the mutex is never replaced or deleted.
  std::atomic<QueueDefinition*> lock_{nullptr};
  Route route_ = Route::Off;
  std::atomic<bool> stopRequested_{false};
  std::atomic<bool> interruptRequested_{false};
  bool restartPending_ = false;  // guarded by lock_
  Route restartRoute_ = Route::Off;
  bool carryTurn_ = false;  // A completed turn of the previous session, not yet drained (fills padding)
  std::atomic<uint32_t> revision_{0};
  Snapshot state_;
  events::TurnEvents turnEvents_;
  uint32_t eventAccount_ = 0;  // owner epoch captured on caller before preparing the session
  uint32_t carryAccount_ = 0;  // The owner epoch of carryTurn_
  mcp::ToolListPtr tools_;
  char pendingSay_[256] = {};
  std::string gatewayUrl_;   // guarded by lock_
  std::string gatewayAuth_;  // guarded by lock_
  // A2: this session's bobo_context and the gateway's answer to it. On the heap
  // (PSRAM where present) only while a BoBo session has a context or an ack waits
  // for the main task; a Xiaozhi user pays one pointer (3.97: ~190 B of static DRAM).
  struct ContextSlot {
    std::string json;   // "" = none
    std::string owner;  // the account `json` was built for
    agent::Ack ack;
    bool ackPending = false;
  };
  std::unique_ptr<ContextSlot> context_;  // guarded by lock_
  void releaseIdleContextLocked();         // lock_ held: frees the slot when it holds nothing
  PsramTask taskStack_{16 * 1024};
};

VoiceAssistant& assistant();

// Backends (one per route); null on OOM.
std::unique_ptr<Backend> makeRealtimeBackend(VoiceAssistant& owner);
std::unique_ptr<Backend> makeXiaozhiBackend(VoiceAssistant& owner);

// In the UI language.
const char* phaseLabel(Phase phase);

}  // namespace voice
