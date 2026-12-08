#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "BoBoVersion.h"

class GfxRenderer;
class FontInstaller;

// fonts.json v2, the BoBo cloud font library's manifest: per file its size,
// sha256 and hanzi coverage; per family the licence text URL, the coverage
// summary, the recommended order, the minimum firmware, the system-font flag
// and an owner (null: the public catalog; reserved for per-user private fonts
// the cloud lists to their owner only). The cloud keeps serving v1 to firmware
// 2.4.x; this firmware reads v2 only.
struct FontCatalogFile {
  std::string name;
  uint32_t size = 0;
  uint8_t sha256[32] = {};
};

// One family of the library (the detail page and the download job take a copy).
struct FontCatalogEntry {
  std::string family;  // directory name on the card
  std::string displayName;
  std::string description;
  std::string license;     // e.g. "SIL OFL 1.1"
  std::string licenseUrl;  // v2: the licence as plain text; installed as LICENSE.txt
  std::string baseUrl;
  std::vector<FontCatalogFile> files;
  uint32_t totalSize = 0;
  uint32_t hanzi = 0;              // v2: CJK ideographs with a glyph (regular face)
  uint16_t gb2312Permille = 0;     // v2: share of the 6763 GB2312 hanzi
  uint16_t tongyongPermille = 0;   // v2: share of 通用规范汉字表 levels 1 + 2 (6500)
  uint16_t recommended = 0;        // v2: 1 = the first recommendation, 0 = not recommended
  uint8_t styleCount = 1;
  bool cjk = true;                 // draws Chinese (manifest "coverage", else its scripts)
  bool hanziKnown = false;
  bool system = false;             // v2: the system reading font (BoBo 宋体)
  bool installed = false;
  bool hasUpdate = false;
};

class FontCatalog {
 public:
  enum class Fetch : uint8_t { Running, Loaded, Failed };

  // Downloads fonts.json to the card and parses it. Families that need a newer
  // firmware, have an invalid name or no file are left out. On failure `error`
  // holds a translated message. Blocks the calling task: the fetch runs on the
  // worker below and ends at its deadline at the latest.
  bool load(GfxRenderer& renderer, std::string& error);

  // fonts.json off the main loop (2.5.5). Until then the library page fetched it
  // on the main loop and ignored every key while it ran: a server that never
  // finished (60 s per socket operation, up to 20 resumed attempts) left the page
  // on 加载字体列表中... with no way out. Now a worker task only downloads the file
  // (it never touches the page, so a page that leaves mid-fetch is safe); the page
  // keeps its keys (Back cancels) and a fetch that never completes fails at a
  // deadline. One fetch at a time.
  //   startFetch  main task: frees the SD font caches, checks the TLS floor, starts
  //               the worker. 0 = not started: `error` set, or left empty while an
  //               earlier (cancelled) fetch is still stopping: ask again on a later
  //               pass.
  //   pollFetch   main task, every pass: Running until the worker ends; then parses
  //               the file into this catalog (Loaded) or sets `error` (Failed).
  //   cancelFetch the page leaves: the worker stops at its next check (waitMs: wait
  //               that long for it to end); its file is dropped.
  static uint32_t startFetch(GfxRenderer& renderer, std::string& error);
  Fetch pollFetch(uint32_t ticket, std::string& error);
  static void cancelFetch(uint32_t ticket, uint32_t waitMs = 0);
  void clear();
  // installed / hasUpdate of every entry against the card: a file that is
  // missing, has another size, or another hash in the family's files.sha256
  // receipt (or no receipt) marks an update.
  void refreshInstalled(const FontInstaller& installer);
  static void refreshInstalled(FontCatalogEntry& entry, const FontInstaller& installer);
  const FontCatalogEntry* systemEntry() const;

  std::vector<FontCatalogEntry> entries;

 private:
  bool parse(const char* path, std::string& error);
};

// True when this firmware (BOBO_FIRMWARE_VERSION, e.g. "2.4.0") is at least
// `required` ("2.5", "2.5.1"; empty = any).
bool firmwareAtLeast(const char* required);

// "e3b0c442..." (64 hex digits) -> 32 bytes.
bool parseSha256Hex(const char* hex, uint8_t out[32]);
void formatSha256Hex(const uint8_t sha[32], char out[65]);
