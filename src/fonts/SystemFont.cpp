#include "SystemFont.h"

#include <bobo/storage.h>
#include <Logging.h>
#include <bobo/kv_store.h>
#include <SdCardFontRegistry.h>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <strings.h>  // strcasecmp

#include "CrossPointSettings.h"
#include "FontInstaller.h"
#include "FontSource.h"
#include "fonts/FontCoverage.h"
#include "fonts/SystemFontPin.h"

namespace sysfont {
namespace {

constexpr const char* kNvs = "sysfont";
constexpr const char* kKeySkip = "devskip";
// Per edition: the spec text and the manifest's download address.
constexpr const char* kKeySpec[2] = {"spec", "fullspec"};
// The old base/fullbase have no provenance; leave them unread. Specs and
// receipts still serve SD/USB verification even when no cloud is configured.
constexpr const char* kKeyBase[2] = {"source2", "fullsource2"};

State s_state = State::NotRequired;
bool s_checked = false;
// loadSpec() is read on every paint of the guide's font page: keep it in RAM.
struct Slot {
  Spec spec;
  int loaded = -1;  // -1 not read, 0 none, 1 spec
};
Slot s_slots[2];
bool s_notPublished = false;
bool s_present = false;  // presentUnverified() at the last check without a spec
int s_skip = -1;  // -1 not read yet
// installCount()
uint32_t s_installs = 0;

int indexOf(const Edition edition) { return edition == Edition::Full ? 1 : 0; }

bool pinnedSpec(const Edition edition, Spec& out) {
  out = Spec{};
  const bool full = edition == Edition::Full;
  const pin::File* begin = full ? std::begin(pin::kFullFiles) : std::begin(pin::kFiles);
  const pin::File* end = full ? std::end(pin::kFullFiles) : std::end(pin::kFiles);
  for (const pin::File* file = begin; file != end; ++file) {
    if (!file->name || !file->sha256) continue;
    FontCatalogFile f;
    f.name = file->name;
    f.size = file->size;
    if (!parseSha256Hex(file->sha256, f.sha256)) continue;
    out.totalSize += f.size;
    out.files.push_back(std::move(f));
  }
  if (out.files.empty()) return false;
  out.family = full ? pin::kFullFamily : pin::kFamily;
  out.displayName = full ? pin::kFullDisplayName : pin::kDisplayName;
  return true;
}

// "family\ndisplay\nname\tsize\tsha256\n..."
bool parseSpec(const String& text, Spec& out) {
  out = Spec{};
  int line = 0;
  int from = 0;
  while (from < static_cast<int>(text.length())) {
    int end = text.indexOf('\n', from);
    if (end < 0) end = static_cast<int>(text.length());
    const String part = text.substring(from, end);
    from = end + 1;
    if (line == 0) {
      out.family = part.c_str();
    } else if (line == 1) {
      out.displayName = part.c_str();
    } else {
      const int tab1 = part.indexOf('\t');
      const int tab2 = tab1 < 0 ? -1 : part.indexOf('\t', tab1 + 1);
      if (tab2 < 0) continue;
      FontCatalogFile f;
      f.name = part.substring(0, tab1).c_str();
      f.size = static_cast<uint32_t>(strtoul(part.substring(tab1 + 1, tab2).c_str(), nullptr, 10));
      if (!parseSha256Hex(part.substring(tab2 + 1).c_str(), f.sha256) ||
          !FontInstaller::isValidFontFilename(f.name.c_str())) {
        continue;
      }
      out.totalSize += f.size;
      out.files.push_back(std::move(f));
    }
    ++line;
  }
  return out.known() && FontInstaller::isValidFamilyName(out.family.c_str());
}

bool pinned() {
  Spec spec;
  return pinnedSpec(Edition::Standard, spec);
}

bool readSkip() {
  if (s_skip < 0) {
    bobo::storage::kv::Store prefs;
    s_skip = prefs.begin(kNvs, true) && prefs.getBool(kKeySkip, false) ? 1 : 0;
    prefs.end();
  }
  return s_skip == 1;
}

void writeSkip(const bool on) {
  if (readSkip() == on) return;
  bobo::storage::kv::Store prefs;
  if (prefs.begin(kNvs, false)) {
    if (on) {
      prefs.putBool(kKeySkip, true);
    } else {
      prefs.remove(kKeySkip);
    }
    prefs.end();
  }
  s_skip = on ? 1 : 0;
}

State finish(const State state) {
  s_state = state;
  s_checked = true;
  if (state == State::Ok) writeSkip(false);
  return state;
}

void saveEdition(const Edition edition, const FontCatalogEntry& entry) {
  if (entry.files.empty() || !FontInstaller::isValidFamilyName(entry.family.c_str())) return;
  const int i = indexOf(edition);
  std::string text = entry.family + "\n" + entry.displayName + "\n";
  for (const auto& file : entry.files) {
    char hex[65];
    formatSha256Hex(file.sha256, hex);
    text += file.name + "\t" + std::to_string(file.size) + "\t" + hex + "\n";
  }
  bobo::storage::kv::Store prefs;
  if (!prefs.begin(kNvs, false)) return;
  bool changed = false;
  if (prefs.getString(kKeySpec[i], "") != String(text.c_str())) {
    prefs.putString(kKeySpec[i], text.c_str());
    changed = true;
    LOG_INF("SYSFONT", "%s is now %s (%u files)", i ? "Full edition" : "System font", entry.family.c_str(),
            static_cast<unsigned>(entry.files.size()));
  }
  const std::string source = fontsource::packBase(entry.baseUrl);
  if (prefs.getString(kKeyBase[i], "") != String(source.c_str())) {
    prefs.putString(kKeyBase[i], source.c_str());
    changed = true;
  }
  prefs.end();
  if (changed) {
    s_checked = false;  // the next gateNeeded() checks against the new files
    s_slots[i].loaded = -1;
  }
}

bool fileThere(const char* path, uint32_t* size) {
  bobo::storage::File f;
  if (!bobo::storage::exists(path) || !bobo::storage::openFileForRead("SYSFONT", path, f)) return false;
  if (size) *size = static_cast<uint32_t>(f.fileSize());
  f.close();
  return true;
}

bool folderHasTrueType(const std::string& name) {
  const char* root = SdCardFontRegistry::findFamilyRoot(name.c_str());
  if (!root) return false;
  const std::string dir = std::string(root) + "/" + name;
  bobo::storage::File folder = bobo::storage::open(dir.c_str());
  if (!folder || !folder.isDirectory()) return false;
  char entry[128];
  bool found = false;
  while (!found) {
    bobo::storage::File file = folder.openNextFile();
    if (!file) break;
    const bool isDir = file.isDirectory();
    file.getName(entry, sizeof(entry));
    file.close();
    if (isDir || entry[0] == '.' || entry[0] == '_') continue;
    const size_t len = strlen(entry);
    if (len < 5 || (strcasecmp(entry + len - 4, ".ttf") != 0 && strcasecmp(entry + len - 4, ".otf") != 0)) continue;
    const std::string path = dir + "/" + entry;
    found = fontcoverage::sniffOutline(path.c_str()) == FontCoverageInfo::Outline::TrueType;
  }
  folder.close();
  return found;
}

}  // namespace

bool loadEdition(const Edition edition, Spec& out) {
  Slot& slot = s_slots[indexOf(edition)];
  if (slot.loaded < 0) {
    bobo::storage::kv::Store prefs;
    String text;
    String base;
    if (prefs.begin(kNvs, true)) {
      text = prefs.getString(kKeySpec[indexOf(edition)], "");
      base = prefs.getString(kKeyBase[indexOf(edition)], "");
      prefs.end();
    }
    const bool hasSpec = text.length() > 0 && parseSpec(text, slot.spec);
    const bool ok = hasSpec || pinnedSpec(edition, slot.spec);
    if (hasSpec) slot.spec.baseUrl = fontsource::unpackBase(base.c_str());
    slot.loaded = ok ? 1 : 0;
  }
  if (slot.loaded != 1) return false;
  out = slot.spec;
  return true;
}

bool loadSpec(Spec& out) { return loadEdition(Edition::Standard, out); }
bool loadFullSpec(Spec& out) { return loadEdition(Edition::Full, out); }

void saveSpec(const FontCatalogEntry& entry) {
  if (!entry.system) return;
  saveEdition(Edition::Standard, entry);
}

const FontCatalogEntry* fullEntry(const FontCatalog& catalog) {
  for (const auto& entry : catalog.entries) {
    if (!entry.system && entry.family == pin::kFullFamily) return &entry;
  }
  return nullptr;
}

void rememberCatalog(const FontCatalog& catalog) {
  if (const auto* system = catalog.systemEntry()) saveSpec(*system);
  if (const auto* full = fullEntry(catalog)) saveEdition(Edition::Full, *full);
}

bool requiredFile(const std::string& name) {
  // The registry's style tokens: a "bold" or "italic" file is an extra style.
  std::string lower = name;
  for (char& c : lower) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
  return lower.find("bold") == std::string::npos && lower.find("italic") == std::string::npos;
}

uint32_t requiredBytes(const Spec& spec) {
  uint32_t total = 0;
  for (const auto& file : spec.files)
    if (requiredFile(file.name)) total += file.size;
  return total;
}

std::string family() {
  Spec spec;
  return loadSpec(spec) ? spec.family : std::string(pin::kFamily);
}

std::string fullFamily() {
  Spec spec;
  return loadFullSpec(spec) ? spec.family : std::string(pin::kFullFamily);
}

bool isEditionFamily(const std::string& name) { return !name.empty() && (name == family() || name == fullFamily()); }

std::string displayName() {
  Spec spec;
  if (loadSpec(spec) && !spec.displayName.empty()) return spec.displayName;
  return pin::kDisplayName;
}

std::string fullDisplayName() {
  Spec spec;
  if (loadFullSpec(spec) && !spec.displayName.empty()) return spec.displayName;
  return pin::kFullDisplayName;
}

bool editionEntry(const Edition edition, const bool requiredOnly, FontCatalogEntry& out) {
  Spec spec;
  if (!loadEdition(edition, spec) || spec.baseUrl.empty()) return false;
  out = FontCatalogEntry{};
  out.family = spec.family;
  out.displayName = spec.displayName;
  out.baseUrl = spec.baseUrl;
  out.system = edition == Edition::Standard;
  for (const auto& file : spec.files) {
    if (requiredOnly && !requiredFile(file.name)) continue;
    out.totalSize += file.size;
    out.files.push_back(file);
  }
  return !out.files.empty();
}

State checkEdition(const Edition edition, const bool deep, const std::function<void(uint32_t, uint32_t)>& progress) {
  Spec spec;
  if (!loadEdition(edition, spec)) return State::NotRequired;
  if (!bobo::storage::ready()) return State::NoCard;
  const char* root = SdCardFontRegistry::findFamilyRoot(spec.family.c_str());
  if (!root) return State::Missing;
  char dir[160];
  snprintf(dir, sizeof(dir), "%s/%s", root, spec.family.c_str());

  State result = State::Ok;
  uint32_t base = 0;
  for (const auto& file : spec.files) {
    char path[192];
    snprintf(path, sizeof(path), "%s/%s", dir, file.name.c_str());
    const bool required = requiredFile(file.name);
    uint32_t size = 0;
    if (!fileThere(path, &size)) {
      if (!required) continue;  // an optional style (Bold) not installed (yet)
      LOG_ERR("SYSFONT", "Missing: %s", path);
      return State::Missing;
    }
    uint8_t receipt[32];
    const bool hasReceipt = FontInstaller::readReceipt(dir, file.name.c_str(), receipt);
    const bool current = hasReceipt && memcmp(receipt, file.sha256, sizeof(receipt)) == 0;
    if ((current || !hasReceipt) && size != file.size) {
      LOG_ERR("SYSFONT", "%s: %u bytes, expected %u%s", path, static_cast<unsigned>(size),
              static_cast<unsigned>(file.size), required ? "" : " (optional style, ignored)");
      if (!required) continue;
      return current ? State::Corrupt : State::Missing;
    }
    if (!deep) {
      // An older version (intact per its own receipt) still serves; the library offers the update.
      if (!hasReceipt && required) result = State::Unverified;
      base += size;
      continue;
    }
    uint8_t sha[32];
    const auto step = [&](const uint32_t done, uint32_t) {
      if (progress) progress(base + done, spec.totalSize);
    };
    if (!FontInstaller::hashFile(path, sha, step)) {
      LOG_ERR("SYSFONT", "Cannot read %s", path);
      if (!required) continue;
      return State::Corrupt;
    }
    base += size;
    if (hasReceipt ? memcmp(sha, receipt, sizeof(sha)) == 0 : memcmp(sha, file.sha256, sizeof(sha)) == 0) {
      if (!hasReceipt) FontInstaller::setReceipt(dir, file.name.c_str(), sha);
      continue;
    }
    char hex[65];
    formatSha256Hex(sha, hex);
    LOG_ERR("SYSFONT", "Corrupt: %s (sha256 %s)%s", path, hex, required ? "" : " (optional style, ignored)");
    if (!required) continue;
    return State::Corrupt;
  }
  return result;
}

State check(const bool deep, const std::function<void(uint32_t, uint32_t)>& progress) {
  Spec spec;
  if (!bobo::storage::ready()) return finish(loadSpec(spec) ? State::NoCard : State::NotRequired);
  if (!loadSpec(spec)) {
    s_present = presentUnverified();
    return finish(State::NotRequired);
  }
  const State standard = checkEdition(Edition::Standard, deep, progress);
  if (standard == State::Ok) return finish(State::Ok);
  // 完整版 is a superset of 标准版: it satisfies the requirement as well.
  const State full = checkEdition(Edition::Full, deep, progress);
  if (full == State::Ok) {
    LOG_INF("SYSFONT", "%s is not complete (state %d); %s serves as the system font", spec.family.c_str(),
            static_cast<int>(standard), fullFamily().c_str());
    return finish(State::Ok);
  }
  // A full edition copied from a PC (not hashed yet) is worth the deep check.
  if (full == State::Unverified && standard == State::Missing) return finish(State::Unverified);
  return finish(standard);
}

State cachedState() {
  if (!s_checked) check(false);
  return s_state;
}

bool presentUnverified() { return folderHasTrueType(family()) || folderHasTrueType(fullFamily()); }

void noteNotPublished() {
  s_notPublished = true;
  bobo::storage::kv::Store prefs;
  if (prefs.begin(kNvs, false)) {
    if (prefs.isKey(kKeySpec[0])) {
      prefs.remove(kKeySpec[0]);
      LOG_INF("SYSFONT", "The cloud names no system font: requirement dropped");
    }
    prefs.end();
  }
  s_slots[0].loaded = -1;
  s_checked = false;
}
bool notPublished() { return s_notPublished; }

void noteInstalled(const FontCatalogEntry& entry) {
  if (entry.system) {
    saveSpec(entry);
  } else if (entry.family == pin::kFullFamily) {
    saveEdition(Edition::Full, entry);
  }
  noteVerified(entry.family);
}

void noteVerified(const std::string& family) {
  finish(State::Ok);
  ++s_installs;
  // The reader still on the firmware's built-in face moves to the full font.
  if (strcmp(SETTINGS.sdFontFamilyName, CrossPointSettings::DEFAULT_SD_FONT_FAMILY) == 0) {
    snprintf(SETTINGS.sdFontFamilyName, sizeof(SETTINGS.sdFontFamilyName), "%s", family.c_str());
    SETTINGS.saveToFile();
  }
}

uint32_t installCount() { return s_installs; }

bool pendingStyles(FontCatalogEntry& out) {
  if (!bobo::storage::ready()) return false;
  for (const Edition edition : {Edition::Standard, Edition::Full}) {
    Spec spec;
    if (!loadEdition(edition, spec) || spec.baseUrl.empty()) continue;
    const char* root = SdCardFontRegistry::findFamilyRoot(spec.family.c_str());
    if (!root) continue;
    char dir[160];
    snprintf(dir, sizeof(dir), "%s/%s", root, spec.family.c_str());
    bool installed = true;
    std::vector<FontCatalogFile> missing;
    for (const auto& file : spec.files) {
      char path[192];
      snprintf(path, sizeof(path), "%s/%s", dir, file.name.c_str());
      const bool there = fileThere(path, nullptr);
      if (requiredFile(file.name)) {
        // This very version (its receipt): a Bold of the new cut never joins an older
        // Regular (the full cut r5 installed under this name); the library updates both.
        uint8_t receipt[32];
        installed = installed && there && FontInstaller::readReceipt(dir, file.name.c_str(), receipt) &&
                    memcmp(receipt, file.sha256, sizeof(receipt)) == 0;
      } else if (!there) {
        missing.push_back(file);  // a style on the card (any version) stays as it is
      }
    }
    if (!installed || missing.empty()) continue;
    out = FontCatalogEntry{};
    out.family = spec.family;
    out.displayName = spec.displayName;
    out.baseUrl = spec.baseUrl;
    out.system = edition == Edition::Standard;
    for (auto& file : missing) {
      out.totalSize += file.size;
      out.files.push_back(std::move(file));
    }
    return true;
  }
  return false;
}

bool gateNeeded() {
#if defined(BOBO_LITE) && BOBO_LITE
  // BoBoLite (no PSRAM): no gate. The download needs Wi-Fi and TLS next to the UI fonts, which this
  // board's internal RAM cannot hold; the built-in base font reads books.
  return false;
#endif
  // The pinned (published) font stays required whatever a manifest says: the gate is
  // the policy, not a reminder.
  if (s_notPublished && !pinned()) return false;
  const State state = cachedState();
  if (state == State::NotRequired || state == State::Ok) return false;
  return !readSkip();
}

bool stepSatisfied() {
#if defined(BOBO_LITE) && BOBO_LITE
  return true;  // no system-font step on BoBoLite (gateNeeded)
#endif
  if (readSkip() || (s_notPublished && !pinned())) return true;
  const State state = cachedState();
  if (state == State::Ok) return true;
  if (state == State::NotRequired) return s_present;
  return false;
}

void devSkip() {
  LOG_INF("SYSFONT", "Developer skip: the system-font check is off until the font is installed");
  writeSkip(true);
}

bool devSkipped() { return readSkip(); }

std::string sizeText(const uint32_t bytes) {
  char buf[16];
  snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / 1e6);
  return buf;
}

}  // namespace sysfont
