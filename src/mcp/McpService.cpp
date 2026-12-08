#include "McpService.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <ArduinoJson.h>
#include <Logging.h>
#include <Memory.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <cstring>

#include "McpCatalog.h"
#include "util/PsramJson.h"
#include <bobo/os.h>
#include <bobo/time.h>
namespace mcp {
namespace {

// Internal RAM, not PSRAM: building the catalog reads the device secret from
// NVS, and flash access with the cache disabled must not run on a PSRAM
// stack. 12 KB is what the other HTTPS workers (BoBoCloud, WeRead jobs) use
// for mbedTLS handshakes plus ArduinoJson.
constexpr uint32_t kStackBytes = 12 * 1024;
// Core 1 (APP_CPU) at priority 1: core 0 keeps Wi-Fi/lwIP and the voice task,
// which must stay free to stream audio while a tool's TLS handshake burns CPU
// here. Priority 1 equals the Arduino loop, so the UI time-slices with it, and
// the audio I/O tasks (priority 10 on core 1) still preempt it.
constexpr bobo::os::Core kCore = portNUM_PROCESSORS > 1 ? bobo::os::Core::App : bobo::os::Core::Background;
constexpr uint8_t kPriority = 1;
// A finished result nobody polled is dropped after this long.
constexpr uint32_t kResultKeepMs = 60000;
// A catalog missing a remote server's tools is retried no sooner than this.
constexpr uint32_t kRetryIncompleteMs = 60000;

class Guard {
 public:
  explicit Guard(bobo::os::MutexHandle lock) : lock_(lock) { bobo::os::mutex_lock(lock_); }
  ~Guard() { bobo::os::mutex_unlock(lock_); }

 private:
  bobo::os::MutexHandle lock_;
};

std::string errorText(const char* message) {
  JsonDocument doc;
  doc["error"] = message;
  std::string out;
  serializeJson(doc, out);
  return out;
}

const ToolListPtr& emptyList() {
  static const ToolListPtr kEmpty = std::make_shared<ToolList>();
  return kEmpty;
}

}  // namespace

void invalidateCatalog() { service().invalidate(); }

void Service::invalidate() {
  wanted_.fetch_add(1);
  // A rebuild is lazy: nothing happens until tools() or a call needs one.
}

bool Service::ensureStarted() {
  if (task_) return true;
  Guard g(lock_);
  if (task_) return true;
  bobo::os::TaskHandle handle = nullptr;
  if (!bobo::os::spawn({"mcp", kStackBytes, kPriority, kCore}, &Service::taskEntry, this, &handle)) {
    LOG_ERR("MCP", "cannot start the MCP service task");
    return false;
  }
  task_ = handle;
  LOG_INF("MCP", "service started");
  return true;
}

void Service::wake() {
  if (task_) bobo::os::notify_give(task_);
}

void Service::taskEntry(void* self) { static_cast<Service*>(self)->run(); }

ToolListPtr Service::tools(const uint32_t waitMs) {
  if (!ensureStarted()) return emptyList();
  const uint32_t start = bobo::time::millis();
  for (;;) {
    {
      Guard g(lock_);
      const bool current = published_ && builtFor_ == wanted_.load();
      if (current && incomplete_ && bobo::time::millis() - builtAt_ > kRetryIncompleteMs) {
        toolsWanted_ = true;  // try the missing remote server again, in the background
        wake();
      }
      if (current || bobo::time::millis() - start >= waitMs) {
        if (!current) {
          toolsWanted_ = true;  // keep building for the next caller
          wake();
        }
        return published_ ? published_ : emptyList();
      }
    }
    toolsWanted_ = true;
    wake();
    bobo::os::sleep_ms(20);
  }
}

uint32_t Service::submit(const char* name, const char* argsJson, const uint32_t timeoutMs) {
  if (!name || !name[0] || !ensureStarted()) return 0;
  uint32_t id = 0;
  {
    Guard g(lock_);
    const uint32_t now = bobo::time::millis();
    Job* slot = nullptr;
    for (auto& job : jobs_) {
      // Reclaim results nobody came back for.
      if (job.state == JobState::Done && now - job.doneAt > kResultKeepMs) job = Job{};
      if (!slot && job.state == JobState::Free) slot = &job;
    }
    if (!slot) {
      LOG_ERR("MCP", "call queue full");
      return 0;
    }
    id = nextId_++;
    if (!nextId_) nextId_ = 1;
    slot->id = id;
    slot->state = JobState::Queued;
    slot->abandoned = false;
    slot->ok = false;
    slot->submitted = now;
    slot->timeoutMs = timeoutMs ? timeoutMs : kDefaultTimeoutMs;
    slot->name = name;
    slot->args = argsJson ? argsJson : "";
    slot->result.clear();
  }
  wake();
  return id;
}

bool Service::poll(const uint32_t id, std::string& out, bool& ok) {
  if (!lock_) return false;
  Guard g(lock_);
  for (auto& job : jobs_) {
    if (job.id != id || job.state == JobState::Free || job.abandoned) continue;
    if (job.state == JobState::Done) {
      out = std::move(job.result);
      ok = job.ok;
      job = Job{};
      return true;
    }
    if (bobo::time::millis() - job.submitted < job.timeoutMs) return false;
    LOG_ERR("MCP", "tool call timed out");
    out = errorText("timeout: the tool did not answer in time");
    ok = false;
    if (job.state == JobState::Queued)
      job = Job{};
    else
      job.abandoned = true;  // the task frees it when the call returns
    return true;
  }
  out = errorText("unknown call");
  ok = false;
  return true;
}

void Service::cancel(const uint32_t id) {
  if (!lock_ || !id) return;
  Guard g(lock_);
  for (auto& job : jobs_) {
    if (job.id != id || job.state == JobState::Free) continue;
    if (job.state == JobState::Running)
      job.abandoned = true;
    else
      job = Job{};
  }
}

bool Service::call(const char* name, const char* argsJson, std::string& out, const uint32_t timeoutMs,
                   const std::atomic<bool>* cancelFlag) {
  const uint32_t id = submit(name, argsJson, timeoutMs);
  if (!id) {
    out = errorText("busy: too many tool calls in progress");
    return false;
  }
  bool ok = false;
  while (!poll(id, out, ok)) {
    if (cancelFlag && cancelFlag->load()) {
      cancel(id);
      out = errorText("cancelled");
      return false;
    }
    bobo::os::sleep_ms(20);
  }
  return ok;
}

Service::Stats Service::stats() {
  Stats s;
  if (!lock_) return s;
  Guard g(lock_);
  s.running = task_ != nullptr;
  s.current = published_ && builtFor_ == wanted_.load();
  s.tools = published_ ? static_cast<uint32_t>(published_->tools.size()) : 0;
  for (const auto& job : jobs_)
    if (job.state == JobState::Queued || job.state == JobState::Running) ++s.pending;
  s.builds = builds_;
  s.stackFree = task_ ? static_cast<uint32_t>(bobo::os::stack_low_water(task_)) * sizeof(bobo::os::StackWord) : 0;
  return s;
}

bool Service::needsBuild(const uint32_t now) {
  bool queued = false;
  {
    Guard g(lock_);
    for (const auto& job : jobs_)
      if (job.state == JobState::Queued) queued = true;
  }
  if (!queued && !toolsWanted_) return false;  // lazy: nobody needs tools yet
  if (!catalog_ || builtFor_ != wanted_.load()) return true;
  // A remote server was unreachable (often: no Wi-Fi yet). Try again when
  // someone asks for the list, but not on every call.
  return toolsWanted_ && incomplete_ && now - builtAt_ > kRetryIncompleteMs;
}

void Service::build() {
  const uint32_t generation = wanted_.load();
  const uint32_t start = bobo::time::millis();
  auto fresh = makeUniqueNoThrow<Catalog>();
  if (!fresh) {
    LOG_ERR("MCP", "out of memory for the catalog");
    bobo::os::sleep_ms(1000);
    return;
  }
  fresh->build();
  ToolListPtr list = fresh->toolList();
  catalog_ = std::move(fresh);  // drops the old one (and its remote sessions)
  ++builds_;
  {
    Guard g(lock_);
    builtAt_ = bobo::time::millis();
    incomplete_ = catalog_->incomplete();
    published_ = std::move(list);
    builtFor_ = generation;
  }
  toolsWanted_ = false;
  LOG_INF("MCP", "catalog built in %u ms", static_cast<unsigned>(bobo::time::millis() - start));
}

bool Service::runNextJob() {
  Job* job = nullptr;
  std::string name;
  std::string args;
  uint32_t timeoutMs = 0;
  {
    Guard g(lock_);
    for (auto& j : jobs_)
      if (j.state == JobState::Queued && (!job || static_cast<int32_t>(j.id - job->id) < 0)) job = &j;
    if (!job) return false;
    const uint32_t elapsed = bobo::time::millis() - job->submitted;
    if (elapsed >= job->timeoutMs) {  // waited too long behind other calls
      job->state = JobState::Done;
      job->ok = false;
      job->result = errorText("timeout: the tool did not answer in time");
      job->doneAt = bobo::time::millis();
      return true;
    }
    job->state = JobState::Running;
    name = job->name;
    args = std::move(job->args);
    timeoutMs = job->timeoutMs - elapsed;
  }

  JsonDocument doc(psramJson());
  if (args.empty() || deserializeJson(doc, args) || !doc.is<JsonObject>()) doc.to<JsonObject>();
  std::string out;
  bool ok = false;
  if (catalog_) {
    ok = catalog_->call(name.c_str(), doc.as<JsonObjectConst>(), out, timeoutMs);
  } else {
    out = errorText("tools unavailable");
  }

  Guard g(lock_);
  if (job->abandoned) {
    *job = Job{};
  } else {
    job->state = JobState::Done;
    job->ok = ok;
    job->result = std::move(out);
    job->doneAt = bobo::time::millis();
  }
  return true;
}

void Service::run() {
  for (;;) {
    if (needsBuild(bobo::time::millis())) build();
    if (runNextJob()) continue;
    // Woken by submit()/tools(); the timeout drops expired queued jobs.
    bobo::os::notify_take(true, bobo::os::ms(1000));
    {
      Guard g(lock_);
      const uint32_t now = bobo::time::millis();
      for (auto& job : jobs_) {
        if (job.state == JobState::Queued && now - job.submitted >= job.timeoutMs + kResultKeepMs) job = Job{};
        if (job.state == JobState::Done && now - job.doneAt > kResultKeepMs) job = Job{};
      }
    }
  }
}

Service::Service() : lock_(bobo::os::mutex_create()) {}

Service& service() {
  static Service* instance = new Service();  // never destroyed: the task keeps running
  return *instance;
}

}  // namespace mcp
