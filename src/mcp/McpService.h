#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

#include "McpTool.h"

struct tskTaskControlBlock;
struct QueueDefinition;

namespace mcp {

class Catalog;

// Marks the tool catalog out of date (apps installed, updated or removed, an
// app's state.json written, a remote tool list forgotten). Cheap, any task;
// the catalog is rebuilt on the service task the next time someone needs it.
void invalidateCatalog();

// The one place MCP runs (docs/apps-platform.md, "MCP service"): a single
// long-lived task, "mcp", owns the catalog of device and app tools for the
// whole system. Apps only ship mcp.json; voice backends and debug commands
// ask this service for the tool list and hand it tool calls. Catalog builds,
// remote tools/list and every tool call run on the service task, so a slow
// HTTPS tool never blocks the caller (e.g. the voice task streaming audio).
//
// All methods are thread-safe. The task starts on first use.
class Service {
 public:
  static constexpr uint32_t kDefaultTimeoutMs = 30000;

  Service();
  Service(const Service&) = delete;
  Service& operator=(const Service&) = delete;

  // The current tool list. Rebuilds it first when it is out of date, waiting
  // up to `waitMs` for that; on timeout returns the previous list (or an empty
  // one before the first build). Never null.
  ToolListPtr tools(uint32_t waitMs = 0);

  // Queues a call of tool `name` with JSON object `argsJson` (null or "" for
  // none). Returns its id, or 0 when the queue is full. The call fails with a
  // timeout error once `timeoutMs` has passed since submit, queued or not.
  uint32_t submit(const char* name, const char* argsJson, uint32_t timeoutMs = kDefaultTimeoutMs);
  // True once call `id` finished (or timed out, or is unknown): `out` gets the
  // result text for the model, `ok` whether the tool succeeded, and the id is
  // released. False while it is still queued or running.
  bool poll(uint32_t id, std::string& out, bool& ok);
  // Forgets call `id`; a call that is already running finishes unobserved.
  void cancel(uint32_t id);
  // submit() + poll() until done, the timeout or `*cancel` turns true.
  bool call(const char* name, const char* argsJson, std::string& out, uint32_t timeoutMs = kDefaultTimeoutMs,
            const std::atomic<bool>* cancel = nullptr);

  // For MCP:STATUS.
  struct Stats {
    bool running = false;
    bool current = false;  // the catalog matches the apps on the card
    uint32_t tools = 0;
    uint32_t pending = 0;
    uint32_t builds = 0;
    uint32_t stackFree = 0;  // bytes, high-water mark
  };
  Stats stats();

  void invalidate();

 private:
  enum class JobState : uint8_t { Free, Queued, Running, Done };
  struct Job {
    uint32_t id = 0;
    JobState state = JobState::Free;
    bool abandoned = false;  // timed out or cancelled while running
    bool ok = false;
    uint32_t submitted = 0;
    uint32_t timeoutMs = 0;
    uint32_t doneAt = 0;
    std::string name;
    std::string args;
    std::string result;
  };
  static constexpr int kMaxJobs = 6;

  static void taskEntry(void* self);
  void run();
  bool ensureStarted();
  bool needsBuild(uint32_t now);
  void build();
  bool runNextJob();
  void wake();

  QueueDefinition* lock_ = nullptr;
  tskTaskControlBlock* task_ = nullptr;
  std::atomic<uint32_t> wanted_{1};  // bumped by invalidate()
  uint32_t builtFor_ = 0;           // value of wanted_ the catalog reflects; under lock_
  uint32_t builtAt_ = 0;            // under lock_
  bool incomplete_ = false;         // under lock_: a remote server could not be listed
  uint32_t builds_ = 0;
  std::atomic<bool> toolsWanted_{false};
  std::unique_ptr<Catalog> catalog_;  // service task only
  ToolListPtr published_;             // under lock_
  Job jobs_[kMaxJobs];                // under lock_
  uint32_t nextId_ = 1;
};

Service& service();

}  // namespace mcp
