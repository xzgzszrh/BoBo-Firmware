#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "FontCatalog.h"

// The system reading font (BoBo 宋体) lives on the SD card: the firmware only
// carries a small base font. Setup installs it (SystemFontActivity), and later
// boots check it is still there; the UI keeps working on the base font while it
// is missing.
//
// Two editions (fonts/SystemFontPin.h): 标准版 (the cloud manifest's `system`
// entry) is required; 完整版 (the entry named BoBoSerifSC-Full) is optional and,
// being a superset, satisfies the requirement too. What an edition is comes from
// a spec: the files (name, size, sha256) of its manifest entry, remembered in NVS
// from the last manifest seen (so it survives SD swaps and works offline), else
// the files pinned in SystemFontPin.h. Without a standard spec the check does not
// apply.
namespace sysfont {

struct Spec {
  std::string family;
  std::string displayName;
  std::string baseUrl;  // where the files download from (empty: pinned, never seen)
  uint32_t totalSize = 0;
  std::vector<FontCatalogFile> files;  // name, size, sha256
  bool known() const { return !family.empty() && !files.empty(); }
};

enum class State : uint8_t {
  NotRequired,  // no spec: nothing published yet, nothing pinned
  Ok,           // every required file there, matching its files.sha256 receipt
  Unverified,   // the files are there (right size) but not hashed yet (copied from a PC)
  NoCard,       // no SD card
  Missing,      // a file is missing or has another size
  Corrupt,      // a file's hash matches neither its receipt nor the spec
};

enum class Edition : uint8_t { Standard, Full };

// 标准版 (the requirement) and 完整版.
bool loadSpec(Spec& out);
bool loadFullSpec(Spec& out);
bool loadEdition(Edition edition, Spec& out);

// Only the regular file is required (the forced download, the gate); a bold or
// italic file is optional: missing or damaged, it neither gates nor fails check().
bool requiredFile(const std::string& name);
uint32_t requiredBytes(const Spec& spec);
// A manifest's system entry becomes the standard spec (NVS).
void saveSpec(const FontCatalogEntry& entry);
// Remembers both editions the manifest names (its system entry, and the 完整版 entry).
void rememberCatalog(const FontCatalog& catalog);
const FontCatalogEntry* fullEntry(const FontCatalog& catalog);
// Family folder names: the standard edition (spec, else the pin) and the full one.
std::string family();
std::string fullFamily();
bool isEditionFamily(const std::string& name);
std::string displayName();
std::string fullDisplayName();
// The files of an edition's spec as a download entry (only the required ones when
// requiredOnly); false without a spec or a download address.
bool editionEntry(Edition edition, bool requiredOnly, FontCatalogEntry& out);

// quick: presence, sizes and the receipt. deep: also hashes every file whose
// receipt is missing or disagrees (megabytes: progress(done, total)) and writes
// the receipt when it matches. Ok when either edition is complete (标准版 first).
// Updates the cached state gateNeeded() reads.
State check(bool deep, const std::function<void(uint32_t, uint32_t)>& progress = nullptr);
// One edition alone (no cached state).
State checkEdition(Edition edition, bool deep, const std::function<void(uint32_t, uint32_t)>& progress = nullptr);
State cachedState();

// The system font's folder holds a TrueType font, whatever its hash: enough for
// onboarding when no spec is known yet (installed offline before first contact).
bool presentUnverified();

// The cloud's manifest names no system font: onboarding has nothing to install,
// the gate lifts, and the remembered spec is dropped so later boots do not ask
// for a font the cloud no longer names (a pinned spec still applies).
void noteNotPublished();
bool notPublished();

// After a verified install of an edition's Regular: its spec follows the entry, the
// state is Ok, the developer skip ends, and a reader still on the built-in face
// switches to it.
void noteInstalled(const FontCatalogEntry& entry);
// The same for an edition whose Regular was checked against its known spec without a
// manifest (imported over USB, debug/FontUsb): the spec stays as it is.
void noteVerified(const std::string& family);
// Rises with every noteInstalled() / noteVerified(): a screen waiting for the font (the
// gate, onboarding's font step) checks again when it moves.
uint32_t installCount();

// Background styles (fonts/FontDownloadTask): an installed edition whose optional
// files (Bold) are not on the card yet. out: that edition's entry with just those
// files. False when nothing is pending or no download address is known.
bool pendingStyles(FontCatalogEntry& out);

// The boot / Home gate applies: a spec is known, the font is not Ok, and no
// developer skip. The first call runs a quick check; later ones read the cache.
bool gateNeeded();
// Onboarding's 系统字库 step is done (also without a spec: see presentUnverified()).
bool stepSatisfied();

// Hidden developer skip (hold Back 8 s on the system-font screen): stored in
// NVS until the font is installed, so silent restarts do not bring it back.
void devSkip();
bool devSkipped();

// Sizes on the setup screens, in decimal megabytes as the cloud page lists them ("9.7 MB").
std::string sizeText(uint32_t bytes);

}  // namespace sysfont
