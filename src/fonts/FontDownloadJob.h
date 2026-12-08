#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

#include "FontCatalog.h"

class GfxRenderer;

// Downloads and installs one library family in two phases:
//   download()  every file to a staging folder, checked as it streams in. Touches no
//               open font handle, so it runs on a worker task (fonts/FontDownloadTask)
//               while the main loop keeps the screen and the keys alive.
//   commit()    main task: releases the family's open handles and moves the files
//               into place, then refreshes the registry and the system-font fallback.
// run() does both on the calling (main) task.
class FontDownloadJob {
 public:
  enum class Failure : uint8_t { None, Cancelled, Network, CardFull, Format, Checksum, Memory, SdCard };
  // Replace: the whole family is staged (_dl_<family>/) and swapped in as a set.
  // Add: the files join the installed family one by one (_up_<family>/), as a browser
  // upload does: an extra style, the system font's Bold after its Regular.
  enum class Mode : uint8_t { Replace, Add };

  struct Hooks {
    // After each received chunk: bytes of the whole family so far, its total.
    std::function<void(uint32_t done, uint32_t total)> progress;
    // Polled through the transfer; true stops it (Failure::Cancelled).
    std::function<bool()> cancelled;
    // Every file arrived and verified; the swap into place follows (run() only).
    std::function<void()> installing;
    // Free the SD font caches before each TLS session. Main task only (the render and
    // layout code use them); a worker task leaves them alone.
    bool releaseCaches = true;
  };

  // Each file's first bytes are checked against the TrueType / .cpfont magic (a CFF
  // font stops after its first chunk) and the whole file against the manifest's size
  // and sha256. Replace also saves the licence text (licence URL) as LICENSE.txt.
  // https peers are verified against the CA bundle. A failure leaves the staging
  // folder for abort().
  static Failure download(GfxRenderer& renderer, const FontCatalogEntry& entry, Mode mode, const Hooks& hooks);
  // Main task. Replace swaps the staged folder in with name.txt and files.sha256 (the
  // installed copy stays as it was on failure); Add moves each file into the family
  // and records its hash.
  static Failure commit(GfxRenderer& renderer, const FontCatalogEntry& entry, Mode mode);
  // Drops the staging folder of a failed or cancelled download.
  static void abort(const FontCatalogEntry& entry, Mode mode);

  static Failure run(GfxRenderer& renderer, const FontCatalogEntry& entry, const Hooks& hooks);

  // The failure for an info line; needBytes for CardFull.
  static const char* failureText(Failure failure, char* buf, size_t len, uint32_t needBytes);
};
