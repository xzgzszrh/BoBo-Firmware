#include "FontDownloadTask.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <Logging.h>
#include <bobo/os.h>

#include <atomic>

#include <bobo/net.h>
#include "activities/Activity.h"
#include "activities/ActivityManager.h"
#include "fonts/SystemFont.h"
#include <bobo/time.h>
namespace fontdl {
namespace {

using Failure = FontDownloadJob::Failure;
using Mode = FontDownloadJob::Mode;

constexpr uint32_t kStack = 12 * 1024;  // TLS, like the 画报, weather and check-in workers
constexpr uint32_t kWifiWaitMs = 30000;
constexpr uint32_t kSlotWaitMs = 15000;  // a foreground download behind a running 画报 pull
constexpr uint32_t kFirstLookMs = 30000;  // background styles: first look after boot
constexpr uint32_t kLookEveryMs = 5 * 60 * 1000;
constexpr uint32_t kRetryMs = 10 * 60 * 1000;  // times the failures so far
constexpr uint8_t kMaxBackgroundFailures = 5;  // then not again until a kick() or a reboot

// Main loop only, and the worker reads them while it runs (nothing writes them then).
FontCatalogEntry s_entry;
Mode s_mode = Mode::Replace;
bool s_background = false;
uint32_t s_ticket = 0;
uint32_t s_nextTicket = 1;
bool s_abandoned = false;  // cancelled by its page: tick() ends it
GfxRenderer* s_renderer = nullptr;
uint32_t s_nextLookMs = kFirstLookMs;
uint8_t s_backgroundFailures = 0;

std::atomic<uint8_t> s_phase{static_cast<uint8_t>(Phase::Idle)};
std::atomic<bool> s_workerRunning{false};
std::atomic<uint32_t> s_done{0};
std::atomic<uint32_t> s_total{0};
std::atomic<bool> s_cancel{false};
std::atomic<uint8_t> s_failure{static_cast<uint8_t>(Failure::None)};

Phase phase() { return static_cast<Phase>(s_phase.load()); }
void setPhase(const Phase p) { s_phase.store(static_cast<uint8_t>(p)); }
void setFailure(const Failure f) { s_failure.store(static_cast<uint8_t>(f)); }
Failure failure() { return static_cast<Failure>(s_failure.load()); }

void worker(void*) {
  Failure result = Failure::None;
  {
    // The radio stays up for the whole transfer (the page's own lease may let go).
    bobo::net::Lease wifi(true, !s_background);
    // One TLS job at a time. A background job took the slot before it started (tick());
    // a foreground one waits a little for a running 画报 pull or check-in, then goes on.
    bobo::net::JobSlot slot(s_background ? 0 : kSlotWaitMs, &s_cancel);
    if (!wifi.wait(kWifiWaitMs, &s_cancel)) {
      result = s_cancel.load() ? Failure::Cancelled : Failure::Network;
    } else {
      FontDownloadJob::Hooks hooks;
      hooks.releaseCaches = false;  // the render and layout code own them
      hooks.progress = [](const uint32_t done, const uint32_t total) {
        s_done.store(done);
        s_total.store(total);
      };
      hooks.cancelled = [] { return s_cancel.load(); };
      result = FontDownloadJob::download(*s_renderer, s_entry, s_mode, hooks);
    }
  }
  // Only the staging folder: no font handle is involved.
  if (result != Failure::None) FontDownloadJob::abort(s_entry, s_mode);
  LOG_INF("FONTDL", "%s %s: download %s (%d)", s_background ? "background" : "foreground", s_entry.family.c_str(),
          result == Failure::None ? "verified" : "failed", static_cast<int>(result));
  setFailure(result);
  setPhase(result == Failure::None ? Phase::Committing : Phase::Done);
  if (s_background) bobo::net::endJob();
  s_workerRunning.store(false);
  bobo::os::task_exit();
}

bool launch(GfxRenderer& renderer, const FontCatalogEntry& entry, const Mode mode, const bool background) {
  s_renderer = &renderer;
  s_entry = entry;
  s_mode = mode;
  s_background = background;
  s_ticket = s_nextTicket++;
  if (s_nextTicket == 0) s_nextTicket = 1;
  s_abandoned = false;
  s_done.store(0);
  s_total.store(entry.totalSize);
  s_cancel.store(false);
  setFailure(Failure::None);
  setPhase(Phase::Downloading);
  s_workerRunning.store(true);
  if (!bobo::os::spawn({"fontdl", kStack, 1, bobo::os::Core::Background}, worker, nullptr)) {
    LOG_ERR("FONTDL", "worker allocation failed (stack/TCB)");
    s_workerRunning.store(false);
    setPhase(Phase::Idle);
    s_ticket = 0;
    return false;
  }
  LOG_INF("FONTDL", "%s %s: %u file(s), %u bytes%s", background ? "Background" : "Download", entry.family.c_str(),
          static_cast<unsigned>(entry.files.size()), static_cast<unsigned>(entry.totalSize),
          mode == Mode::Add ? " (added to the installed family)" : "");
  return true;
}

void endBackground(const Failure f) {
  const uint32_t now = bobo::time::millis();
  if (f == Failure::None) {
    s_backgroundFailures = 0;
    s_nextLookMs = now + 3000;  // the other edition's styles, if any
  } else if (f == Failure::Cancelled) {
    s_nextLookMs = now + kLookEveryMs;  // made way for a foreground download
  } else {
    ++s_backgroundFailures;
    s_nextLookMs = now + kRetryMs * s_backgroundFailures;
    LOG_ERR("FONTDL", "Background styles failed (%d), attempt %u", static_cast<int>(f),
            static_cast<unsigned>(s_backgroundFailures));
  }
}

}  // namespace

uint32_t start(GfxRenderer& renderer, const FontCatalogEntry& entry, const Mode mode) {
  if (s_workerRunning.load() || phase() != Phase::Idle) {
    // A background style makes way: the page asks again on a later pass.
    if (s_background && phase() == Phase::Downloading) {
      s_cancel.store(true);
      s_abandoned = true;
    }
    return 0;
  }
  return launch(renderer, entry, mode, false) ? s_ticket : 0;
}

Status status(const uint32_t ticket) {
  Status out;
  if (ticket == 0 || ticket != s_ticket) return out;
  out.phase = phase();
  out.done = s_done.load();
  out.total = s_total.load();
  out.failure = failure();
  return out;
}

void cancel(const uint32_t ticket) {
  if (ticket == 0 || ticket != s_ticket || phase() == Phase::Idle) return;
  s_cancel.store(true);
  s_abandoned = true;
}

bool collect(const uint32_t ticket, Failure& out) {
  if (ticket == 0 || ticket != s_ticket || phase() != Phase::Done || s_workerRunning.load()) return false;
  out = failure();
  setPhase(Phase::Idle);
  return true;
}

bool busy() { return s_workerRunning.load() || phase() != Phase::Idle; }

void kick() {
  s_nextLookMs = bobo::time::millis() + 2000;
  s_backgroundFailures = 0;
}

void tick(GfxRenderer& renderer) {
  s_renderer = &renderer;
  if (s_workerRunning.load()) return;

  if (phase() == Phase::Committing) {
    if (s_cancel.load()) {
      FontDownloadJob::abort(s_entry, s_mode);
      setFailure(Failure::Cancelled);
      setPhase(Phase::Done);
    } else if (s_background && activityManager.isReaderActivity()) {
      return;  // the open book streams this family: the files move in after it closes
    } else {
      const Failure f = FontDownloadJob::commit(renderer, s_entry, s_mode);
      LOG_INF("FONTDL", "%s: %s", s_entry.family.c_str(), f == Failure::None ? "installed" : "install failed");
      setFailure(f);
      setPhase(Phase::Done);
    }
  }
  if (phase() == Phase::Done) {
    if (s_background) {
      endBackground(failure());
      setPhase(Phase::Idle);
    } else if (s_abandoned) {
      setPhase(Phase::Idle);  // its page is gone or stopped it
    }
    return;
  }
  if (phase() != Phase::Idle) return;

  // The system font's other styles (Bold), while a network window is open anyway.
  const uint32_t now = bobo::time::millis();
  if (static_cast<int32_t>(now - s_nextLookMs) < 0) return;
  s_nextLookMs = now + kLookEveryMs;
  if (s_backgroundFailures >= kMaxBackgroundFailures || !bobo::net::online()) return;
  FontCatalogEntry entry;
  if (!sysfont::pendingStyles(entry)) return;
  if (!bobo::net::tryJob(kStack)) {
    s_nextLookMs = now + 30000;  // another job, a voice chat, a book opening or low RAM
    return;
  }
  if (!launch(renderer, entry, Mode::Add, true)) bobo::net::endJob();
}

}  // namespace fontdl
