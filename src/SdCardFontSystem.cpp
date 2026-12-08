#include "SdCardFontSystem.h"

#include <BoardConfig.h>
#include <Epub.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <bobo/storage.h>
#include <Logging.h>
#include <Memory.h>
#include <SdPaths.h>
#include <TtfEpdFont.h>
#include <bobo/mem.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>

#include "BuiltinFonts.h"
#include "CrossPointSettings.h"
#include "FontInstaller.h"
#include "fonts/SystemFont.h"
#include "ReaderFontSizes.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include <bobo/sys.h>
#if BOBO_DISPLAY_INK4
#include <HalDisplay.h>
#endif
namespace {

#if CROSSPOINT_VECTOR_FONTS
// Stable, non-zero renderer font id for a vector family at a size (FNV-1a of
// name + size). 0 is the "not found" sentinel, so bump collisions to 1.
int computeTtfFontId(const char* familyName, uint8_t pointSize) {
  uint32_t hash = 2166136261u;
  for (const char* p = familyName; p && *p; ++p) {
    hash ^= static_cast<uint8_t>(*p);
    hash *= 16777619u;
  }
  hash ^= pointSize;
  hash *= 16777619u;
  hash ^= 0x54544600u;  // "TTF\0" salt to avoid colliding with cpfont ids
  const int id = static_cast<int>(hash);
  return id != 0 ? id : 1;
}

// The reader face's id also names its Latin chain and size scale: sections
// cache their layout under the font id, so any change of either re-lays them.
// A book font (使用出版方字体) is named too: the setting switches a book's
// sections between two ids, so each keeps its own layout; without one the id is
// what it always was, so existing section caches stay valid.
int readerFontId(const std::string& family, const std::string& latin, const uint16_t scale, const uint8_t size,
                 const std::string& book) {
  char key[96];
  snprintf(key, sizeof(key), "%s\x1f%s\x1f%u\x1fn2", family.c_str(), latin.c_str(), static_cast<unsigned>(scale));
  if (book.empty()) return computeTtfFontId(key, size);
  return computeTtfFontId((std::string(key) + "\x1f" "book\x1f" + book).c_str(), size);
}

constexpr uint16_t kMinScalePermille = 800;
constexpr uint16_t kMaxScalePermille = 1250;
#endif  // CROSSPOINT_VECTOR_FONTS

// Built-in UI fonts and their physical point sizes (at 150 DPI, matching the
// SD-font converter). Each is paired with a same-size SD fallback so UI text
// in scripts the built-ins lack (CJK, Greek, Cyrillic, ...) matches the
// surrounding Latin. See SdCardFontSystem::setupUiFallbacks.
struct UiFontSize {
  int fontId;
  uint8_t pointSize;
};
// Base UI faces from BuiltinFonts.cpp. Bitmap packs keep their available sizes;
// vector fallbacks follow the Plus optical scale.
constexpr UiFontSize kUiFontSizes[] = {
    {SMALL_FONT_ID, ui::pick(8, 10)},
    {UI_10_FONT_ID, ui::pick(10, 12)},
    {UI_12_FONT_ID, ui::pick(12, 15)},
};

}  // namespace

// Out-of-line ctor/dtor: TtfEpdFont is complete here, so unique_ptr<TtfEpdFont>
// can be constructed/destroyed. (Declared in the header where it is only
// forward-declared.)
SdCardFontSystem::SdCardFontSystem() = default;
SdCardFontSystem::~SdCardFontSystem() = default;

void SdCardFontSystem::begin(GfxRenderer& renderer) {
#if CROSSPOINT_VECTOR_FONTS
  if (HalBuiltinFont::begin()) registry_.setBuiltinVectorFont(HalBuiltinFont::FAMILY, HalBuiltinFont::PATH);
#endif
  registry_.discover();
#if CROSSPOINT_VECTOR_FONTS
  applyDefaultFamily();
  attachSystemFallback();  // before the reader face below loads, so it chains it
#endif

  // Register this system as the SD font ID resolver in settings.
  // Uses a static trampoline since CrossPointSettings stores a plain function pointer.
  SETTINGS.sdFontIdResolver = [](void* ctx, const char* familyName, uint8_t pointSize) -> int {
    return static_cast<SdCardFontSystem*>(ctx)->resolveFontId(familyName, pointSize);
  };
  SETTINGS.sdFontResolverCtx = this;

  // If user has a saved SD font selection, load it
#if defined(BOBO_LITE) && BOBO_LITE
  // BoBoLite (no PSRAM): not at boot. The reader face (FreeType faces, glyph caches) would hold the
  // internal RAM the UI fonts rasterize in (on the E39P1 the home screen drew blank: FT error 0x40).
  // ReaderActivity's ensureLoaded() loads it on book open and its onExit releases it again.
  if (false) {
#else
  if (SETTINGS.sdFontFamilyName[0] != '\0') {
#endif
    const auto* family = registry_.findFamily(SETTINGS.sdFontFamilyName);
    if (family) {
#if CROSSPOINT_VECTOR_FONTS
      if (family->vector) {
        // Vector (.ttf/.otf) families load through the FreeInkFont path; the
        // .cpfont manager below rejects them ("Invalid magic bytes") and would
        // wipe the user's selection on every boot. loadTtfFamily keeps the
        // selection on transient failures and registers UI fallbacks itself.
        loadTtfFamily(*family, renderer, /*registryWasDirty=*/false);
      } else
#endif
          // The saved size is the user's choice; the manager renders the
          // nearest size the family ships without overwriting it.
          if (manager_.loadFamily(*family, renderer, SETTINGS.fontPointSize)) {
        setupUiFallbacks(renderer);
        LOG_DBG("SDFS", "Loaded SD card font family: %s", SETTINGS.sdFontFamilyName);
      } else {
        LOG_ERR("SDFS", "Failed to load SD font family: %s (back to the built-in)", SETTINGS.sdFontFamilyName);
        SETTINGS.resetReaderFont();
      }
    } else {
      LOG_DBG("SDFS", "SD font family not found on card: %s", SETTINGS.sdFontFamilyName);
      SETTINGS.resetReaderFont();
    }
  }

  LOG_DBG("SDFS", "SD font system ready (%d families discovered)", registry_.getFamilyCount());
}

void SdCardFontSystem::ensureLoaded(GfxRenderer& renderer) {
  // If the web server (or another task) installed/deleted fonts, re-discover.
  // Track whether we just re-discovered so we can force a reload below even
  // when the wanted family/size still maps to the same point size — the file
  // contents on disk may have changed (e.g. user re-uploaded a new build).
  const bool registryWasDirty = registryDirty_.exchange(false, std::memory_order_acquire);
  if (registryWasDirty) {
    LOG_DBG("SDFS", "Registry dirty — re-discovering fonts");
    registry_.discover();
#if CROSSPOINT_VECTOR_FONTS
    applyDefaultFamily();
    attachSystemFallback();  // a newly installed system font; the reload below chains it
#endif
  }

  const char* wantedFamily = SETTINGS.sdFontFamilyName;
  refreshBookFont();  // 使用出版方字体: the open book's font, when the setting asks for it

#if CROSSPOINT_VECTOR_FONTS
  // Vector (.ttf/.otf) family selected: route through the FreeInkFont path and
  // drop any pre-rasterized (.cpfont) font that was loaded.
  if (wantedFamily[0] != '\0') {
    const auto* wantedFam = registry_.findFamily(wantedFamily);
    if (wantedFam && wantedFam->vector) {
      if (!manager_.currentFamilyName().empty()) manager_.unloadAll(renderer);
      loadTtfFamily(*wantedFam, renderer, registryWasDirty);
      return;
    }
  }
  // Not on a vector family — ensure any previously-loaded TTF font is released
  // before the pre-rasterized/built-in path below takes over.
  if (!ttfFamily_.empty()) unloadTtf(renderer);
#endif

  const std::string& currentFamily = manager_.currentFamilyName();

  if (wantedFamily[0] == '\0') {
    // No family named: back to the built-in one.
    if (!currentFamily.empty()) manager_.unloadAll(renderer);
    if (SETTINGS.resetReaderFont()) ensureLoaded(renderer);
    return;
  }

  // Reload if family changed OR if the user-selected size maps to a
  // different file than what's currently loaded OR if the registry was
  // just rediscovered (file may have been replaced on disk). The saved size
  // stays as chosen: a .cpfont family renders its nearest shipped size.
  bool familyMatches = (currentFamily == wantedFamily);
  if (familyMatches) {
    const auto* family = registry_.findFamily(wantedFamily);
    if (!family) {
      LOG_DBG("SDFS", "SD font family disappeared: %s (back to the built-in)", wantedFamily);
      manager_.unloadAll(renderer);
      if (SETTINGS.resetReaderFont()) ensureLoaded(renderer);
      return;
    }
    const auto* selected = family->findNearestSize(SETTINGS.fontPointSize);
    const uint8_t wantedPt = selected ? selected->pointSize : 0;
    if (!registryWasDirty && wantedPt == manager_.currentPointSize()) return;
    LOG_DBG("SDFS", "Reloading %s: size %u -> %u%s", wantedFamily, manager_.currentPointSize(), wantedPt,
            registryWasDirty ? " [registry dirty]" : "");
  }

  if (!currentFamily.empty()) {
    manager_.unloadAll(renderer);
  }

  const auto* family = registry_.findFamily(wantedFamily);
  if (family) {
    if (manager_.loadFamily(*family, renderer, SETTINGS.fontPointSize)) {
      setupUiFallbacks(renderer);
      LOG_DBG("SDFS", "Loaded SD font family: %s", wantedFamily);
    } else {
      LOG_ERR("SDFS", "Failed to load SD font family: %s (back to the built-in)", wantedFamily);
      if (SETTINGS.resetReaderFont()) ensureLoaded(renderer);
    }
  } else {
    LOG_DBG("SDFS", "SD font family not found: %s (back to the built-in)", wantedFamily);
    if (SETTINGS.resetReaderFont()) ensureLoaded(renderer);
  }
}

void SdCardFontSystem::releaseFamily(const char* familyName, GfxRenderer& renderer) {
  if (familyName == nullptr || familyName[0] == '\0') return;
#if CROSSPOINT_VECTOR_FONTS
  if (ttfFamily_ == familyName || ttfLatinFamily_ == familyName) unloadTtf(renderer);
  if (previewFamily_ == familyName) unloadPreview(renderer);
  if (sys_.open && sys_.family == familyName) detachSystemFallback(renderer);
#endif
  if (manager_.currentFamilyName() == familyName) manager_.unloadAll(renderer);
  markRegistryDirty();
}

bool SdCardFontSystem::releaseReaderFont(GfxRenderer& renderer) {
#if CROSSPOINT_VECTOR_FONTS
  const bool loaded = !ttfFamily_.empty() || ttfFontId_ != 0 || preview_ != nullptr;
  unloadPreview(renderer);
  unloadTtf(renderer);
  return loaded;
#else
  (void)renderer;
  return false;
#endif
}

void SdCardFontSystem::setupUiFallbacks(GfxRenderer& renderer) {
#if defined(ENABLE_CHINESE_VERSION)
  // BoBo UI uses its own resident glyphs; reader-font changes must not replace it.
  return;
#endif
  const std::string& familyName = manager_.currentFamilyName();
  if (familyName.empty()) return;  // no SD family loaded — nothing to fall back to

  const auto* family = registry_.findFamily(familyName);
  if (!family) return;

  // Probe the already-loaded reader-size font before paying for the UI sizes:
  // resolveTextFontId only redirects on codepoints the built-in UI fonts lack,
  // so a family with no coverage beyond theirs can never act as a fallback and
  // its UI sizes would be dead weight in RAM.
  const auto readerIt = renderer.getFontMap().find(manager_.getFontId(familyName));
  if (readerIt == renderer.getFontMap().end()) return;
  // One representative codepoint per script the built-in fonts may lack:
  // Han, Hiragana, Katakana, Hangul, Greek, Cyrillic, Hebrew, Arabic, Thai,
  // Devanagari.
  static constexpr uint32_t kFallbackProbes[] = {0x4E00, 0x3042, 0x30A2, 0xAC00, 0x03B1,
                                                 0x0430, 0x05D0, 0x0627, 0x0E01, 0x0905};
  bool hasFallbackScript = false;
  for (const uint32_t cp : kFallbackProbes) {
    if (readerIt->second.hasCodepoint(cp)) {
      hasFallbackScript = true;
      break;
    }
  }
  if (!hasFallbackScript) {
    LOG_DBG("SDFS", "%s has no fallback-script coverage - skipping UI fallback sizes", familyName.c_str());
    return;
  }

  for (const auto& ui : kUiFontSizes) {
    const int sdFontId = manager_.loadFamilyExtraSize(*family, renderer, ui.pointSize);
    if (sdFontId != 0) {
      renderer.setFallbackFont(ui.fontId, sdFontId);
    } else {
      LOG_DBG("SDFS", "No %u pt SD glyphs for UI fallback in %s", ui.pointSize, familyName.c_str());
    }
  }
}

int SdCardFontSystem::resolveFontId(const char* familyName, uint8_t /*pointSize*/) const {
#if CROSSPOINT_VECTOR_FONTS
  // A loaded vector (.ttf) family answers first — it isn't in the .cpfont manager.
  if (ttfFontId_ != 0 && familyName && ttfFamily_ == familyName) return ttfFontId_;
#endif
  // The manager holds exactly one reader-size font, already selected for
  // SETTINGS.fontPointSize, so the size argument is implicit — always return
  // that font's ID. ensureLoaded() must have run for the current settings first.
  return manager_.getFontId(familyName);
}

#if CROSSPOINT_VECTOR_FONTS

void SdCardFontSystem::freeSources(TtfSourceSet& sources) {
  for (auto& s : sources) {
    s.bytes.clear();
    freeink::font::PsramVector<uint8_t>().swap(s.bytes);  // actually release
    if (s.file) s.file.close();
    s.flashData = nullptr;
    s.streamed = false;
    s.size = 0;
    s.present = false;
  }
}

void SdCardFontSystem::unloadTtf(GfxRenderer& renderer) {
  if (ttfFamily_.empty() && ttfFontId_ == 0 && ttfUiIds_.empty()) return;
  // UI-size fallbacks first (they borrow ttfSources_).
  for (const int id : ttfUiIds_) {
    renderer.unregisterTtfFont(id);
    renderer.removeFont(id);
  }
  ttfUiIds_.clear();
  ttfUi_.clear();
#if !defined(ENABLE_CHINESE_VERSION)
  renderer.clearFallbackFonts();
#endif
  if (ttfFontId_ != 0) {
    renderer.unregisterTtfFont(ttfFontId_);
    renderer.removeFont(ttfFontId_);  // drop from the renderer's fontMap
  }
  ttf_.reset();  // frees the FT faces first (they read the sources)
  ttfChainsSystem_ = false;
  freeSources(ttfSources_);
  freeSources(latinSources_);
  freeSources(bookSources_);
  ttfBookKey_.clear();
  ttfFamily_.clear();
  ttfLatinFamily_.clear();
  ttfFontId_ = 0;
  ttfPointSize_ = 0;
  ttfScalePermille_ = 1000;
}

void SdCardFontSystem::setReaderInkStyle(const TtfEpdFont::InkStyle& style) {
  readerInkStyle_ = style;
  if (ttf_) ttf_->setInkStyle(style);
}

bool SdCardFontSystem::openSource(TtfSource& s, const std::string& path, const bool prefixCache,
                                  const size_t residentCap) {
  if (path == HalBuiltinFont::PATH) {
    s.flashData = HalBuiltinFont::data();
    s.size = HalBuiltinFont::size();
    s.present = s.flashData != nullptr;
    s.streamed = false;
    return s.present;
  }
  // Small fonts are read fully into RAM (fastest, fewest SD reads; PSRAM when
  // present). Large fonts (e.g. multi-MB variable/CJK) STREAM from SD so the
  // whole file never sits in RAM — the handle is kept open for the font's life.
  // PSRAM boards only (this whole path is vector-font gated), so size the
  // resident cap for the 8MB parts: a 4.5MB variable font held resident gets
  // GPOS kerning (streamed faces skip it, and GPOS-only fonts like
  // Merriweather VF lose ALL kerning when streamed) and skips per-glyph SD
  // reads. The heap gate below still falls back to streaming when PSRAM
  // can't fund the buffer.
  // Working headroom that must remain in internal DRAM after a resident load
  // (FreeType face setup, glyph caches, and the rest of the system).
  static constexpr size_t kInternalHeadroom = 96 * 1024;
  bobo::storage::File f = bobo::storage::open(path.c_str());
  if (!f) {
    LOG_ERR("SDFS", "Failed to open TTF: %s", path.c_str());
    return false;
  }
  const size_t len = f.size();
  if (len == 0) {
    LOG_ERR("SDFS", "Empty TTF: %s", path.c_str());
    f.close();
    return false;
  }
  // A resident buffer lands in PSRAM when fiFontMalloc can place it there;
  // otherwise it competes with everything else in internal DRAM. PsramAlloc
  // aborts on OOM, so this gate is load-bearing on no-PSRAM boards (X4/C3):
  // fall back to streaming instead of attempting an allocation that can fail.
  bool resident = prefixCache && len <= residentCap;
  if (resident && bobo::mem::largest_free_block(bobo::mem::Psram) < len) {
    const size_t internalFree = bobo::mem::largest_free_block(bobo::mem::Internal | bobo::mem::Byte);
    if (internalFree < len + kInternalHeadroom) {
      LOG_DBG("SDFS", "TTF %s (%u KB) too large for DRAM (largest block %u KB), streaming", path.c_str(),
              static_cast<unsigned>(len / 1024), static_cast<unsigned>(internalFree / 1024));
      resident = false;
    }
  }
  if (resident) {
    s.bytes.resize(len);
    const int got = f.read(s.bytes.data(), len);
    f.close();
    if (static_cast<size_t>(got) != len) {
      LOG_ERR("SDFS", "Short read on TTF %s (%d/%u)", path.c_str(), got, static_cast<unsigned>(len));
      s.bytes.clear();
      return false;
    }
    s.streamed = false;
  } else {
    s.file = std::move(f);  // kept open; prefixRead() reads it on demand
    s.streamed = true;
    // Cache the file's head in PSRAM: an sfnt's per-glyph-fault tables (cmap,
    // loca, hmtx) sit before the multi-MB glyf table, so serving the first
    // 1 MB from RAM turns each glyph fault's 4-6 scattered SD seeks into one
    // glyf read. Gated per source so a small-PSRAM board takes what fits.
    static constexpr size_t kStreamPrefix = 1024 * 1024;
    const size_t prefix = len < kStreamPrefix ? len : kStreamPrefix;
    if (prefixCache && bobo::mem::largest_free_block(bobo::mem::Psram) > prefix + 256 * 1024) {
      s.bytes.resize(prefix);
      if (s.file.seek(0) && static_cast<size_t>(s.file.read(s.bytes.data(), prefix)) == prefix) {
        LOG_DBG("SDFS", "Cached %u KB TTF prefix in PSRAM", static_cast<unsigned>(prefix / 1024));
      } else {
        s.bytes.clear();  // fall back to pure streaming
      }
    }
    LOG_DBG("SDFS", "Streaming TTF %s (%u KB) from SD", path.c_str(), static_cast<unsigned>(len / 1024));
  }
  s.size = static_cast<unsigned long>(len);
  s.present = true;
  return true;
}

void SdCardFontSystem::openFamilySources(const SdCardFontFamilyInfo& family, TtfSourceSet& sources,
                                         const bool prefixCache) {
  // Each style source the family ships (0=regular, 1=bold, 2=italic,
  // 3=bold-italic). A single-file family supplies only regular; TtfEpdFont then
  // derives bold/italic from the wght axis or an oblique shear.
  // Regular first: it sets nearly all body text, so it may be resident up to
  // kResidentMax. Bold/italic (headings, emphasis) stay resident only while
  // the family fits kFamilyResidentBudget and stream otherwise: two multi-MB
  // CJK files held resident (GlowSansSC, 2 x 3.3 MB) left ~250 KB of PSRAM in
  // one piece, too little for apps (米家 allocates a 256 KB HTTP buffer).
  size_t residentBytes = 0;
  for (const bool regularPass : {true, false}) {
    for (const auto& file : family.files) {
      const uint8_t role = file.style < 4 ? file.style : 0;
      if ((role == 0) != regularPass) continue;
      if (sources[role].present) continue;  // registry already deduped by role
      const size_t cap = role == 0                                ? kResidentMax
                         : residentBytes < kFamilyResidentBudget ? kFamilyResidentBudget - residentBytes
                                                                 : 0;
#if defined(BOBO_PLATFORM_SIFLI) && BOBO_PLATFORM_SIFLI
      // 2.5.5 (SiFli, MEM4): only the regular face gets the 1 MB PSRAM head cache. It sets nearly all body text;
      // bold / italic (headings, emphasis) fault far fewer glyphs and stream from SD. A head cache per style held
      // 2 MB of PSRAM for a CJK family (the 完整版 system font: 1.9 MB free at boot, ~25 KB while reading).
      const bool headCache = prefixCache && role == 0;
#else
      const bool headCache = prefixCache;
#endif
      openSource(sources[role], file.path, headCache, cap);
      const TtfSource& s = sources[role];
      if (s.present && !s.streamed && s.flashData == nullptr) residentBytes += s.size;
    }
  }
}

// Streamed-source read: serve from the PSRAM prefix cache when the range is
// there, hit SD only for the tail (glyf outlines). A read straddling the
// boundary splits across both.
unsigned long SdCardFontSystem::prefixRead(void* ctx, const unsigned long offset, unsigned char* buffer,
                                           const unsigned long count) {
  auto* s = static_cast<TtfSource*>(ctx);
  const unsigned long cached = s->bytes.size();
  if (offset < cached) {
    const unsigned long fromCache = (offset + count <= cached) ? count : cached - offset;
    if (count == 0) return 0;  // seek probe
    memcpy(buffer, s->bytes.data() + offset, fromCache);
    if (fromCache == count) return count;
    return fromCache +
           SdCardFontRegistry::halFileRead(&s->file, offset + fromCache, buffer + fromCache, count - fromCache);
  }
  return SdCardFontRegistry::halFileRead(&s->file, offset, buffer, count);
}

void SdCardFontSystem::addSources(TtfEpdFont& font, TtfSourceSet& sources, const int chainSlot) {
  for (uint8_t st = 0; st < 4; ++st) {
    TtfSource& s = sources[st];
    if (!s.present) continue;
    const uint8_t* data = s.flashData ? s.flashData : s.bytes.data();
    const uint32_t len = s.flashData ? static_cast<uint32_t>(s.size) : static_cast<uint32_t>(s.bytes.size());
    if (chainSlot < 0) {
      if (s.streamed) {
        font.addStreamSource(st, &SdCardFontSystem::prefixRead, &s, s.size);
      } else {
        font.addResidentSource(st, data, len);
      }
    } else if (s.streamed) {
      font.addChainStreamSource(static_cast<uint8_t>(chainSlot), st, &SdCardFontSystem::prefixRead, &s, s.size);
    } else {
      font.addChainResidentSource(static_cast<uint8_t>(chainSlot), st, data, len);
    }
  }
}

uint16_t SdCardFontSystem::familyScale(const SdCardFontFamilyInfo& family, TtfSource& regular, const bool latinOnly) {
  if (family.builtin || !regular.present) return 1000;  // the built-in face is the reference
  // metrics.txt lives in the family folder; a loose root-level file has none
  // and is measured on every load (a few glyph loads).
  char cachePath[160] = "";
  const std::string& first = family.files.empty() ? std::string() : family.files.front().path;
  const size_t slash = first.rfind('/');
  if (slash != std::string::npos && slash > 0 && std::count(first.begin(), first.end(), '/') >= 3) {
    snprintf(cachePath, sizeof(cachePath), "%.*s/%s", static_cast<int>(slash), first.c_str(),
             FontInstaller::METRICS_FILE);
  }
  return scaleFromMetrics(cachePath, regular, latinOnly, family.name.c_str());
}

uint16_t SdCardFontSystem::scaleFromMetrics(const char* cachePath, TtfSource& regular, const bool latinOnly,
                                            const char* name) {
  if (!regular.present) return 1000;
  TtfEpdFont::FaceMetrics m;
  bool have = false;
  if (cachePath[0] != '\0') {
    char buf[48] = {};
    if (bobo::storage::readFileToBuffer(cachePath, buf, sizeof(buf)) > 0) {
      unsigned version = 0, cjk = 0, xh = 0;
      unsigned long size = 0;
      if (sscanf(buf, "%u %lu %u %u", &version, &size, &cjk, &xh) == 4 && version == 1 && size == regular.size) {
        m.cjkBodyPermille = static_cast<uint16_t>(cjk);
        m.xHeightPermille = static_cast<uint16_t>(xh);
        have = true;
      }
    }
  }
  if (!have) {
    have = regular.streamed ? TtfEpdFont::measureStream(&SdCardFontSystem::prefixRead, &regular, regular.size, m)
                            : TtfEpdFont::measureResident(regular.flashData ? regular.flashData : regular.bytes.data(),
                                                          static_cast<uint32_t>(regular.size), m);
    LOG_INF("SDFS", "Measured %s: CJK body %u, x-height %u (permille em)", name, m.cjkBodyPermille,
            m.xHeightPermille);
    if (have && cachePath[0] != '\0') {
      char line[48];
      snprintf(line, sizeof(line), "1 %lu %u %u\n", regular.size, m.cjkBodyPermille, m.xHeightPermille);
      bobo::storage::File out;
      if (bobo::storage::openFileForWrite("SDFS", cachePath, out)) out.write(line, strlen(line));
    }
  }
  if (!have) return 1000;
  uint32_t scale = 1000;
  if (!latinOnly && m.cjkBodyPermille != 0) {
    scale = (static_cast<uint32_t>(kRefCjkBodyPermille) * 1000 + m.cjkBodyPermille / 2) / m.cjkBodyPermille;
  } else if (m.xHeightPermille != 0) {
    scale = (static_cast<uint32_t>(kRefXHeightPermille) * 1000 + m.xHeightPermille / 2) / m.xHeightPermille;
  }
  return static_cast<uint16_t>(std::clamp<uint32_t>(scale, kMinScalePermille, kMaxScalePermille));
}

const SdCardFontFamilyInfo* SdCardFontSystem::latinFamilyFor(const SdCardFontFamilyInfo& mainFamily) const {
  const char* name = SETTINGS.latinFontFamilyName;
  if (name[0] == '\0' || mainFamily.name == name) return nullptr;
  const auto* latin = registry_.findFamily(name);
  return latin && latin->vector ? latin : nullptr;
}

void SdCardFontSystem::addBuiltinFallback(TtfEpdFont& font, const SdCardFontFamilyInfo& family) {
  if (family.builtin || !HalBuiltinFont::data()) return;
  // Flash-mapped and the size reference itself: no copy, scale 1000.
  font.addChainResidentSource(2, 0, HalBuiltinFont::data(), HalBuiltinFont::size());
  font.setChainSlot(2, 1000, /*latinFirst=*/false);
}

unsigned long SdCardFontSystem::systemRead(void* ctx, const unsigned long offset, unsigned char* buffer,
                                           const unsigned long count) {
  auto* s = static_cast<SysFallback*>(ctx);
  std::lock_guard<std::mutex> guard(s->lock);
  return SdCardFontRegistry::halFileRead(&s->file, offset, buffer, count);
}

void SdCardFontSystem::refreshSystemFallback(GfxRenderer& renderer) {
#if CROSSPOINT_VECTOR_FONTS
  registry_.discover();
  // Another file may back the fallback now (完整版 next to 标准版): the faces built on
  // the current one go first (UI chains rebuild on their next miss, the reader face
  // at its next load).
  if (sys_.open) detachSystemFallback(renderer);
  attachSystemFallback();
#else
  (void)renderer;
#endif
}

void SdCardFontSystem::attachSystemFallback() {
  // 完整版 first when it is on the card: a superset of 标准版, so fewer holes (it
  // costs more RAM per face: a larger cmap and loca, only once a face misses).
  std::string family;
  const SdCardFontFileInfo* regular = nullptr;
  for (const std::string& candidate : {sysfont::fullFamily(), sysfont::family()}) {
    const auto* info = candidate.empty() ? nullptr : registry_.findFamily(candidate);
    if (!info || !info->vector || info->builtin) continue;
    for (const auto& file : info->files) {
      if (file.style == 0 || file.style >= 4) {
        regular = &file;
        break;
      }
    }
    if (regular) {
      family = candidate;
      break;
    }
  }
  if (sys_.open && regular && sys_.family == family && sys_.path == regular->path) return;
  if (sys_.open) {
    // Replaced on the card (releaseFamily detaches before files change): never
    // expected here, but a stale handle must not stay chained.
    setUiSystemFallback(nullptr, nullptr, 0);
    std::lock_guard<std::mutex> guard(sys_.lock);
    sys_.file.close();
    sys_.open = false;
  }
  if (!regular) return;
  bobo::storage::File f = bobo::storage::open(regular->path.c_str());
  if (!f || f.size() == 0) {
    LOG_ERR("SDFS", "System font %s: cannot open %s", family.c_str(), regular->path.c_str());
    return;
  }
  {
    std::lock_guard<std::mutex> guard(sys_.lock);
    sys_.size = f.size();
    sys_.file = std::move(f);
    sys_.family = family;
    sys_.path = regular->path;
    sys_.open = true;
  }
  setUiSystemFallback(&systemRead, &sys_, sys_.size);
  LOG_INF("SDFS", "System font %s (%lu KB) is the UI and reader per-glyph fallback", family.c_str(),
          sys_.size / 1024);
}

void SdCardFontSystem::detachSystemFallback(GfxRenderer& renderer) {
  if (ttfChainsSystem_) unloadTtf(renderer);
  setUiSystemFallback(nullptr, nullptr, 0);
  std::lock_guard<std::mutex> guard(sys_.lock);
  sys_.file.close();
  sys_.open = false;
  sys_.family.clear();
  sys_.path.clear();
  sys_.size = 0;
}

int SdCardFontSystem::loadPreview(const char* familyName, const uint8_t pointSize, GfxRenderer& renderer) {
  const auto* family = familyName ? registry_.findFamily(familyName) : nullptr;
  // Another size of the same family keeps the open file (and its head cache): only the face is built anew.
  const bool sameFamily = family && previewSources_[0].present && previewFamily_ == family->name;
  if (sameFamily) {
    dropPreviewFace(renderer);
  } else {
    unloadPreview(renderer);
  }
  if (!family || !family->vector || family->files.empty()) return 0;
  if (!sameFamily) {
    // Regular face only, streamed (never read whole: a preview is short-lived), with the PSRAM head cache
    // when there is room for it: a page of preview text then costs one SD read per glyph, not four to six.
    for (const auto& file : family->files) {
      if (file.style == 0) openSource(previewSources_[0], file.path, /*prefixCache=*/true, /*residentCap=*/0);
    }
    if (!previewSources_[0].present) {
      freeSources(previewSources_);
      return 0;
    }
    previewFamily_ = family->name;
  }
  preview_ = makeUniqueNoThrow<TtfEpdFont>();
  if (!preview_) {
    LOG_ERR("SDFS", "OOM: preview face");
    unloadPreview(renderer);
    return 0;
  }
  addSources(*preview_, previewSources_);
  addBuiltinFallback(*preview_, *family);
  preview_->setLayout(familyScale(*family, previewSources_[0], false), kReaderLinePermille);
  if (!preview_->load(pointSize, /*twoBit=*/true, 64 * 1024, 256)) {
    LOG_ERR("SDFS", "Preview face for %s failed to load", familyName);
    unloadPreview(renderer);
    return 0;
  }
  previewFontId_ = computeTtfFontId((previewFamily_ + "\x02pv").c_str(), pointSize);
  renderer.insertFont(previewFontId_, preview_->family());
  renderer.registerTtfFont(previewFontId_, preview_.get());
  return previewFontId_;
}

void SdCardFontSystem::dropPreviewFace(GfxRenderer& renderer) {
  if (previewFontId_ != 0) {
    renderer.unregisterTtfFont(previewFontId_);
    renderer.removeFont(previewFontId_);
  }
  preview_.reset();
  previewFontId_ = 0;
}

void SdCardFontSystem::unloadPreview(GfxRenderer& renderer) {
  dropPreviewFace(renderer);
  freeSources(previewSources_);
  previewFamily_.clear();
}

void SdCardFontSystem::applyDefaultFamily() {
  if (!SETTINGS.boboDefaultFontApplied && registry_.findFamily(CrossPointSettings::DEFAULT_SD_FONT_FAMILY)) {
    snprintf(SETTINGS.sdFontFamilyName, sizeof(SETTINGS.sdFontFamilyName), "%s",
             CrossPointSettings::DEFAULT_SD_FONT_FAMILY);
    SETTINGS.boboDefaultFontApplied = true;
    SETTINGS.saveToFile();
  }
}

void SdCardFontSystem::setupTtfUiFallbacks(GfxRenderer& renderer) {
#if defined(ENABLE_CHINESE_VERSION)
  return;
#endif
  if (ttfFamily_.empty()) return;
  // Small caches: UI strings (titles/rows) are short. Each UI family is 4-style
  // but LAZY, so only the regular face is ever built for UI text — the bold/
  // italic faces cost nothing. All faces share the reader's sources (streamed
  // handles or resident bytes), so no extra copy of any font file.
  // Each fallback instance carries its own FreeType face and lazy glyph
  // arena. Without PSRAM those compete with the reader's section build for
  // internal DRAM, and the build must win: below this floor, skip the
  // fallback (built-in bitmap UI fonts keep covering Latin UI text).
  static constexpr size_t kUiFallbackMinInternalHeap = 160 * 1024;
  for (const auto& ui : kUiFontSizes) {
    if (bobo::mem::largest_free_block(bobo::mem::Psram) == 0) {
      const size_t internalFree = bobo::mem::free_size(bobo::mem::Internal | bobo::mem::Byte);
      if (internalFree < kUiFallbackMinInternalHeap) {
        LOG_DBG("SDFS", "Skipping TTF UI fallback @%upt (%u KB internal free)", ui.pointSize,
                static_cast<unsigned>(internalFree / 1024));
        continue;
      }
    }
    auto f = makeUniqueNoThrow<TtfEpdFont>();
    if (!f) {
      LOG_ERR("SDFS", "OOM: TtfEpdFont for UI fallback @%upt", ui.pointSize);
      continue;  // built-in bitmap UI fonts keep covering this size
    }
    addSources(*f, ttfSources_);
    if constexpr (ui::kLargeScreen) f->setLayout(ui::kPlusScalePermille, 0);
    const bool ok = f->load(ui.pointSize, /*twoBit=*/true, /*glyphCacheBytes=*/16 * 1024, /*maxGlyphs=*/384);
    if (!ok) continue;
    LOG_DBG("SDFS", "TTF UI fallback @%upt loaded (heap free %u)", ui.pointSize, (unsigned)bobo::sys::free_heap());
    // Distinct id from the reader-size font: a UI size can equal the reader size
    // (e.g. both 12pt), which would collide on computeTtfFontId and be dropped
    // as a duplicate. Salt the UI family name to separate the id spaces.
    const int id = computeTtfFontId((ttfFamily_ + "\x01ui").c_str(), ui.pointSize);
    renderer.insertFont(id, f->family());
    renderer.registerTtfFont(id, f.get());
    renderer.setFallbackFont(ui.fontId, id);
    ttfUiIds_.push_back(id);
    ttfUi_.push_back(std::move(f));
  }
}

void SdCardFontSystem::loadTtfFamily(const SdCardFontFamilyInfo& family, GfxRenderer& renderer,
                                     const bool registryWasDirty) {
  // Render inherited sizes inside the selectable vector range, without
  // rewriting the user's saved size.
  const uint8_t size =
      snapToNearestPointSize(VECTOR_READER_POINT_SIZES, std::size(VECTOR_READER_POINT_SIZES), SETTINGS.fontPointSize);
  const SdCardFontFamilyInfo* latin = latinFamilyFor(family);
  const std::string wantedLatin = latin ? latin->name : std::string();

  // Already loaded, same family + Latin chain + book font + size, and disk unchanged → nothing to do.
  // sameFamily: the family's files are open (the reader face may not be: closeBookFont dropped it).
  const bool sameFamily = ttfSources_[0].present && ttfFamily_ == family.name && ttfLatinFamily_ == wantedLatin;
  const bool sameFaces = ttf_ && sameFamily && ttfBookKey_ == bookFont_.key;
  if (!registryWasDirty && sameFaces && ttfPointSize_ == size) return;

  // Reader-face glyph-cache budget (used by both the resize fast path and the
  // full load below): the default 32 KB holds ~90 CJK glyphs, but a CJK page
  // uses 300+, so the cache flush-cycles mid-page and every page turn
  // re-rasterizes the whole page through streamed SD reads (multi-second
  // turns). The arenas are PSRAM-backed (FontPsram); 1 MB / 4096 glyphs holds
  // a whole Japanese novel's working set (~3000 unique kanji+kana at ~350 B
  // each), so the flush-everything ceiling is never hit and warm page turns
  // are pure cache hits. Without PSRAM keep the internal-DRAM-safe default.
  // Every panel takes upstream's 2-bit reader faces (FreeType auto-hinting with
  // stem darkening, 25/50/75% levels): black base plus two grey overlay levels.
  const bool havePsram = bobo::mem::largest_free_block(bobo::mem::Psram) > 0;
#if BOBO_DISPLAY_INK4
  // A panel that shows the reader's text pages in one 16-level pass (EpubReaderActivityPageRender's ink4 page,
  // HalDisplay::displayInk4) takes 16-level faces: 4 bpp glyphs through inkStyle_'s ramp, a 2 MB arena. The
  // other pages reduce them to the 2-bit levels (GfxRendererText's nibbleTo2Bit), as before.
  const bool fourBit = havePsram && display.supportsInk4();
#else
  const bool fourBit = false;
#endif
  const size_t cacheBytes = havePsram ? (fourBit ? 2 : 1) * 1024 * 1024 : 32 * 1024;
  const uint16_t maxGlyphs = havePsram ? 4096 : 768;

  // Same faces, only the reader size changed (size preview): the open style
  // sources, the chain and the size-independent UI fallbacks don't need
  // rebuilding — just re-drive the reader face at the new size.
  if (!registryWasDirty && sameFaces) {
    renderer.unregisterTtfFont(ttfFontId_);
    renderer.removeFont(ttfFontId_);
    if (ttf_->load(size, /*twoBit=*/true, cacheBytes, maxGlyphs, fourBit)) {
      ttf_->build(" ");
      ttfFontId_ = readerFontId(ttfFamily_, ttfLatinFamily_, ttfScalePermille_, size, ttfBookKey_);
      renderer.insertFont(ttfFontId_, ttf_->family());
      renderer.registerTtfFont(ttfFontId_, ttf_.get());
      ttfPointSize_ = size;
      return;
    }
    // Resize failed: fall through to a clean full reload.
  }

  bool openedFamily = false;
  if (!registryWasDirty && sameFamily) {
    // Only the book font changed (使用出版方字体 switched, another book, the book closed): the
    // family's open files, its Latin chain and its UI faces stay; the reader face is built again.
    dropReaderFace(renderer);
  } else {
    unloadTtf(renderer);

    if (family.files.empty()) {
      LOG_ERR("SDFS", "Vector family %s has no file", family.name.c_str());
      SETTINGS.resetReaderFont();
      return;
    }

    openFamilySources(family, ttfSources_, /*prefixCache=*/true);
    if (!ttfSources_[0].present) {
      // Possibly a transient SD read failure: keep the user's selection so the
      // next ensureLoaded() retries; this session falls back to the built-in.
      LOG_ERR("SDFS", "Vector family %s: regular file failed to open (keeping selection)", family.name.c_str());
      freeSources(ttfSources_);
      return;
    }
    ttfFamilyScale_ = familyScale(family, ttfSources_[0], /*latinOnly=*/false);
    if (latin) {
      // Chain slot 0, ahead of the main family for Latin text. Resident when it
      // fits (Latin fonts are small), sized to match the reference x-height.
      openFamilySources(*latin, latinSources_, /*prefixCache=*/true);
      if (latinSources_[0].present) {
        ttfLatinScale_ = familyScale(*latin, latinSources_[0], /*latinOnly=*/true);
      } else {
        LOG_ERR("SDFS", "Latin family %s failed to open", latin->name.c_str());
        freeSources(latinSources_);
      }
    }
    ttfFamily_ = family.name;
    ttfLatinFamily_ = latinSources_[0].present ? wantedLatin : std::string();
    openedFamily = true;
  }

  const bool withBook = !bookFont_.key.empty();
  bool ok = buildReaderFace(family, size, cacheBytes, maxGlyphs, fourBit, withBook);
  if (!ok && withBook) {
    // The book's font did not load: the family sets the book, and stays (no retry per ensureLoaded).
    LOG_ERR("SDFS", "Book font %s did not load; reading in %s", bookFont_.key.c_str(), family.name.c_str());
    bookFont_ = BookFontSpec{};
    bookFontState_ = BookFontState::Failed;
    ok = buildReaderFace(family, size, cacheBytes, maxGlyphs, fourBit, /*withBook=*/false);
  }
  if (!ok) {
    // init failure is ambiguous (corrupt font vs. transient OOM inside
    // FreeType): keep the selection and retry next ensureLoaded() rather than
    // silently reverting the user to the built-in font. A genuinely broken
    // font costs one failed load per reader entry, visible in the log.
    LOG_ERR("SDFS", "FreeInkFont could not parse %s (keeping selection)", family.name.c_str());
    unloadTtf(renderer);
    return;
  }

  ttfFontId_ = readerFontId(ttfFamily_, ttfLatinFamily_, ttfScalePermille_, size, ttfBookKey_);
  renderer.insertFont(ttfFontId_, ttf_->family());
  renderer.registerTtfFont(ttfFontId_, ttf_.get());
  ttfPointSize_ = size;
  LOG_DBG("SDFS", "Reader TTF face loaded (heap free %u, max block %u)", (unsigned)bobo::sys::free_heap(),
          (unsigned)bobo::sys::max_alloc_heap());
  if (openedFamily) setupTtfUiFallbacks(renderer);  // CJK/script UI fallback at the built-in UI sizes
  LOG_INF("SDFS", "Loaded TTF font: %s @ %upt x%u/1000%s%s%s (id %d)", family.name.c_str(), size, ttfScalePermille_,
          ttfLatinFamily_.empty() ? "" : " + Latin ", ttfLatinFamily_.c_str(),
          ttfBookKey_.empty() ? "" : " under the book's font", ttfFontId_);
}

bool SdCardFontSystem::buildReaderFace(const SdCardFontFamilyInfo& family, const uint8_t size, const size_t cacheBytes,
                                       const uint16_t maxGlyphs, const bool fourBit, const bool withBook) {
  ttf_ = makeUniqueNoThrow<TtfEpdFont>();
  if (!ttf_) {
    // Transient OOM: keep the user's selection (unlike a parse failure) so the
    // next ensureLoaded() can retry once heap pressure passes.
    LOG_ERR("SDFS", "OOM: TtfEpdFont for %s", family.name.c_str());
    return false;
  }
  uint16_t scale = ttfFamilyScale_;
  if (withBook) {
    // The book's files stream from its cache, never resident: the regular one with the PSRAM head
    // cache when that fits (openSource's gate), the other styles without. One TtfEpdFont as before,
    // so one glyph arena (the 4 bpp faces' 2 MB on SiFli) - the family's glyphs land in it too.
    for (uint8_t role = 0; role < 4; ++role) {
      if (!bookFont_.files[role].empty()) {
        openSource(bookSources_[role], bookFont_.files[role], /*prefixCache=*/role == 0, /*residentCap=*/0);
      }
    }
    if (!bookSources_[0].present) {
      freeSources(bookSources_);
      ttf_.reset();
      return false;
    }
    addSources(*ttf_, bookSources_);
    scale = scaleFromMetrics(bookFont_.metrics.c_str(), bookSources_[0], /*latinOnly=*/false, "the book's font");
    // Chain slot 0: the selected family, for every character the book's font lacks (an embedded
    // CJK font is usually a subset of the book's own text). The 西文 family is not chained: the
    // publisher chose the Latin face too. The built-in family is slot 2 below anyway.
    if (!family.builtin) {
      addSources(*ttf_, ttfSources_, 0);
      ttf_->setChainSlot(0, ttfFamilyScale_, /*latinFirst=*/false);
    }
  } else {
    addSources(*ttf_, ttfSources_);
    if (latinSources_[0].present) {
      addSources(*ttf_, latinSources_, 0);
      ttf_->setChainSlot(0, ttfLatinScale_, /*latinFirst=*/true);
    }
  }
  ttf_->setLayout(scale, kReaderLinePermille);
  // Reading font -> SD system font (slot 1) -> built-in base (slot 2).
  ttfChainsSystem_ = sys_.open && sys_.family != family.name;
  if (ttfChainsSystem_) {
    ttf_->addChainStreamSource(1, TtfEpdFont::Regular, &systemRead, &sys_, sys_.size);
    // Same design as the built-in reference (scale 1000); one face for every style.
    ttf_->setChainSlot(1, 1000, /*latinFirst=*/false, /*regularOnly=*/true);
  }
  if (withBook) {
    if (HalBuiltinFont::data()) {
      ttf_->addChainResidentSource(2, 0, HalBuiltinFont::data(), HalBuiltinFont::size());
      ttf_->setChainSlot(2, 1000, /*latinFirst=*/false);
    }
  } else {
    addBuiltinFallback(*ttf_, family);
  }
  ttf_->setInkStyle(readerInkStyle_);
  if (!ttf_->load(size, /*twoBit=*/true, cacheBytes, maxGlyphs, fourBit)) {
    ttf_.reset();
    ttfChainsSystem_ = false;
    freeSources(bookSources_);
    return false;
  }
  // Seed the regular face's glyph cache; other styles + glyphs fault on demand.
  ttf_->build(" ");
  ttfBookKey_ = withBook ? bookFont_.key : std::string();
  ttfScalePermille_ = scale;
  return true;
}

void SdCardFontSystem::dropReaderFace(GfxRenderer& renderer) {
  if (ttfFontId_ != 0) {
    renderer.unregisterTtfFont(ttfFontId_);
    renderer.removeFont(ttfFontId_);
  }
  ttf_.reset();  // frees the FT faces first (they read the sources)
  ttfChainsSystem_ = false;
  freeSources(bookSources_);
  ttfBookKey_.clear();
  ttfFontId_ = 0;
  ttfPointSize_ = 0;
}

#endif  // CROSSPOINT_VECTOR_FONTS

void SdCardFontSystem::openBook(const void* owner, const std::string& bookPath, std::function<void()> beforeExtract) {
  bookOwner_ = owner;
  bookPath_ = FsHelpers::hasEpubExtension(std::string_view(bookPath)) ? bookPath : std::string();
  beforeExtract_ = std::move(beforeExtract);
  bookFontFor_ = -1;
  bookFont_ = BookFontSpec{};
  bookFontState_ = BookFontState::Off;
}

void SdCardFontSystem::closeBook(const void* owner, GfxRenderer& renderer) {
  if (owner != bookOwner_) return;
  bookOwner_ = nullptr;
  bookPath_.clear();
  beforeExtract_ = nullptr;
  bookFontFor_ = -1;
  bookFont_ = BookFontSpec{};
  bookFontState_ = BookFontState::Off;
#if CROSSPOINT_VECTOR_FONTS
  if (!ttfBookKey_.empty()) dropReaderFace(renderer);
#else
  (void)renderer;
#endif
}

void SdCardFontSystem::refreshBookFont() {
  const int8_t enabled = !bookPath_.empty() && SETTINGS.publisherFonts != 0 ? 1 : 0;
  if (enabled == bookFontFor_) return;
  BookFontSpec wanted;
  BookFontState state = BookFontState::Off;
#if CROSSPOINT_VECTOR_FONTS
  if (enabled) {
    // A second, light Epub of the same book (its cache path, the archive): the cached answer needs
    // nothing loaded; the first look needs the spine (a sample chapter), so the book's metadata cache.
    auto epub = makeUniqueNoThrow<Epub>(bookPath_, sdpaths::kDataDir);
    if (!epub) return;  // OOM: look again at the next ensureLoaded()
    pubfont::Result found = epub->publisherFont(/*allowWork=*/false);
    if (found.status == pubfont::Status::Unknown) {
      // Opened for the first time: its metadata cache is built by the reader's load; look then.
      if (!epub->load(/*buildIfMissing=*/false, /*skipLoadingCss=*/true)) return;
      found = epub->publisherFont(/*allowWork=*/true, beforeExtract_);
    }
    switch (found.status) {
      case pubfont::Status::Ready: {
        // FontInstaller's sniff on what the card holds: TrueType only (no CFF driver here).
        for (uint8_t role = 0; role < 4; ++role) {
          const std::string& path = found.files[role];
          if (path.empty()) continue;
          uint8_t head[8] = {};
          int got = 0;
          if (bobo::storage::File f = bobo::storage::open(path.c_str())) got = f.read(head, sizeof(head));
          if (got >= 4 && FontInstaller::sniffFormat(head, static_cast<size_t>(got)) ==
                              FontInstaller::FontFormat::TrueType) {
            wanted.files[role] = path;
          } else {
            LOG_ERR("SDFS", "Book font file %s is not TrueType", path.c_str());
          }
        }
        if (wanted.files[0].empty()) {
          wanted = BookFontSpec{};
          state = BookFontState::Failed;
          break;
        }
        wanted.key = epub->getCachePath() + "|" + found.family;
        wanted.metrics = epub->getCachePath() + "/pubfont/" + FontInstaller::METRICS_FILE;
        state = BookFontState::Active;
        LOG_INF("SDFS", "Book font for %s: %s", epub->getPath().c_str(), found.family.c_str());
        break;
      }
      case pubfont::Status::NoEmbeddedFont:
        state = BookFontState::NoEmbeddedFont;
        LOG_INF("SDFS", "%s: the body text is not set in an embedded font", epub->getPath().c_str());
        break;
      case pubfont::Status::Unsupported:
        state = BookFontState::Unsupported;
        LOG_INF("SDFS", "%s: its font %s is %s; only TrueType fonts load (no CFF driver)", epub->getPath().c_str(),
                found.family.c_str(), pubfont::kindName(found.kind));
        break;
      default:
        state = BookFontState::Failed;
        LOG_ERR("SDFS", "%s: its font could not be taken out", epub->getPath().c_str());
        break;
    }
  }
#endif
  bookFontFor_ = enabled;
  bookFont_ = std::move(wanted);
  bookFontState_ = state;
}
