#pragma once

#include <cstdint>

#include "FontCatalog.h"
#include "FontDownloadJob.h"

class GfxRenderer;

// Font downloads off the main loop: FontDownloadJob::download() runs on a worker task, so
// the screen, the keys and the loop stay live through megabytes (2.5.0 r5f blocked the
// loop for 37 s on a 5.2 MB library font). One job at a time:
//   foreground  a page that shows the progress and offers cancel (the system-font setup,
//               the library's detail page): start(), then status() every loop pass and
//               collect() once it is Done.
//   background  the system font's Bold after its Regular (sysfont::pendingStyles()),
//               started by tick() while the radio is up anyway; no UI, retried later on
//               failure.
// The commit (FontDownloadJob::commit: the family's open handles released, the files
// moved into place) runs on the main loop in tick(), and a background one waits until no
// book is open.
namespace fontdl {

enum class Phase : uint8_t { Idle, Downloading, Committing, Done };

struct Status {
  Phase phase = Phase::Idle;
  uint32_t done = 0;   // bytes received
  uint32_t total = 0;  // bytes of the job
  FontDownloadJob::Failure failure = FontDownloadJob::Failure::None;
};

// A foreground job (entry is copied). Returns its ticket; 0 when the task cannot start,
// or while a background job is still stopping (busy(): ask again on a later pass).
uint32_t start(GfxRenderer& renderer, const FontCatalogEntry& entry, FontDownloadJob::Mode mode);
// Idle for a ticket that is not the current job.
Status status(uint32_t ticket);
// Stops the job (a download in flight ends as Cancelled; a downloaded one is dropped, not
// committed). A page that leaves calls it too: the job then ends on its own.
void cancel(uint32_t ticket);
// The result of a Done job, which then ends (false while it runs).
bool collect(uint32_t ticket, FontDownloadJob::Failure& failure);
bool busy();

// Main loop, every pass: commits a downloaded job, collects abandoned ones, and starts
// pending background styles while the radio is up.
void tick(GfxRenderer& renderer);
// Look for pending background styles soon (after an install).
void kick();

}  // namespace fontdl
