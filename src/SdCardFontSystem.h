#pragma once

#include <HalBuiltinFont.h>
#include <bobo/storage.h>  // HalFile (kept open for streamed TTFs)
#include <SdCardFontManager.h>
#include <SdCardFontRegistry.h>
#include <VectorFontSupport.h>

#if CROSSPOINT_VECTOR_FONTS
#include <FontPsram.h>  // PsramVector for resident TTF bytes
#include <TtfEpdFont.h>  // TtfEpdFont::InkStyle
#endif

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

class GfxRenderer;
class TtfEpdFont;

/// Facade that owns the SD card font registry, manager, and resolver logic.
/// Hides implementation details behind a single begin() + ensureLoaded() API.
///
/// Vector reader faces are size-normalized: each family's ppem is scaled so
/// its CJK body (or, Latin-only, its x-height) matches the built-in BoBo 宋体
/// at the same size number, and the line pitch is a fixed share of the em
/// (see kReaderLinePermille), so switching fonts no longer changes the visible
/// size or the lines per page. Glyphs the family lacks come from the built-in
/// face, and an optional 西文 family (SETTINGS.latinFontFamilyName) draws
/// Latin text ahead of the main family.
class SdCardFontSystem {
 public:
  static constexpr const char* SYSTEM_UI_FAMILY = HalBuiltinFont::FAMILY;
  // Visible size of the built-in BoBo 宋体 (assets/fonts/BoBoSerifSC-Base.ttf),
  // in permille of the em, measured like TtfEpdFont::measure*(): CJK body
  // (国永中) 910, x-height 517; its hhea line height is 1164, the former face's.
  static constexpr uint16_t kRefCjkBodyPermille = 910;
  static constexpr uint16_t kRefXHeightPermille = 517;
  static constexpr uint16_t kReaderLinePermille = 1164;

  // Constructor and destructor are out-of-line (defined in the .cpp where
  // TtfEpdFont is a complete type) so the std::unique_ptr<TtfEpdFont> member
  // can be constructed/destroyed with only a forward declaration visible here.
  SdCardFontSystem();
  ~SdCardFontSystem();
  SdCardFontSystem(const SdCardFontSystem&) = delete;
  SdCardFontSystem& operator=(const SdCardFontSystem&) = delete;
  /// Discover SD card fonts and load user's saved selection. Call once during setup.
  void begin(GfxRenderer& renderer);

  /// Ensure the correct SD font family is loaded for the current settings.
  /// Call before entering the reader or after settings change.
  /// Also re-discovers if the registry has been marked dirty (e.g. by web upload).
  void ensureLoaded(GfxRenderer& renderer);

  /// Resolve an SD card font ID from family name + reader point size.
  /// Returns 0 if not found. Used by CrossPointSettings::getReaderFontId().
  int resolveFontId(const char* familyName, uint8_t pointSize) const;

  /// Access the registry (e.g. for settings UI to enumerate available fonts).
  const SdCardFontRegistry& registry() const { return registry_; }

  /// Non-const access to the registry (for FontInstaller).
  SdCardFontRegistry& registry() { return registry_; }

  /// Close every open handle on `familyName`'s files (reader face, Latin
  /// chain, preview, .cpfont) so they can be replaced or deleted. The next
  /// ensureLoaded() reloads whatever the settings name. Main task, RenderLock held.
  void releaseFamily(const char* familyName, GfxRenderer& renderer);

  /// Free the reader's vector face (resident font bytes, PSRAM prefix caches,
  /// FreeType faces, glyph caches) and any preview face so an app can have
  /// that PSRAM. The next ensureLoaded() (reader entry) loads it again.
  /// Returns whether anything was freed. Main task, RenderLock held.
  bool releaseReaderFont(GfxRenderer& renderer);

#if CROSSPOINT_VECTOR_FONTS
  /// Ink style of the reader's 16-level vector face; kept for later loads.
  /// Callers hold the RenderLock: live glyph caches are dropped.
  void setReaderInkStyle(const TtfEpdFont::InkStyle& style);
  const TtfEpdFont::InkStyle& readerInkStyle() const { return readerInkStyle_; }
  /// Point size the reader vector face is loaded at (0 = none).
  uint8_t readerPointSize() const { return ttfPointSize_; }
  /// Size scale (permille) applied to the loaded reader family; 1000 = none.
  uint16_t readerScalePermille() const { return ttfScalePermille_; }

  /// A sample face of an installed vector family (normalized like the reader,
  /// with the built-in fallback) for previews; replaces any previous one.
  /// Returns its renderer font id, 0 when the family cannot be loaded.
  int loadPreview(const char* familyName, uint8_t pointSize, GfxRenderer& renderer);
  void unloadPreview(GfxRenderer& renderer);
#endif

  /// Mark the registry as needing re-discovery.
  /// Thread-safe: can be called from the web server task.
  void markRegistryDirty() { registryDirty_.store(true, std::memory_order_release); }

  /// If the registry is dirty, re-scan the SD card now and clear the flag.
  /// Used by the web UI so uploaded/deleted fonts appear in the list
  /// without waiting for the reader activity to run ensureLoaded().
  void refreshIfDirty() {
    if (registryDirty_.exchange(false, std::memory_order_acquire)) {
      registry_.discover();
    }
  }

  /// After an install outside the reader (the system font's download, a style added in
  /// the background): re-scan and re-attach the system font as the UI's per-glyph
  /// fallback now, instead of at the next book. The dirty flag stays for ensureLoaded().
  /// Main task, RenderLock held.
  void refreshSystemFallback(GfxRenderer& renderer);

  /// 使用出版方字体 (SETTINGS.publisherFonts): the reader's open book (an .epub; other books have
  /// no fonts of their own). From here on ensureLoaded() follows the setting: when it is on, the
  /// book's body font (found, and on first use extracted, by Epub::publisherFont) is the reader
  /// face, the selected family behind it for what it lacks, then the system font and the built-in
  /// base. Its files stream from the book cache; the reader font id names it, so the book's
  /// sections lay out again. Vector families only. `beforeExtract` runs before font files are
  /// first written (the reader's popup); closeBook() drops it. `owner`: the reader activity.
  /// Main task.
  enum class BookFontState : uint8_t { Off, Active, NoEmbeddedFont, Unsupported, Failed };
  void openBook(const void* owner, const std::string& bookPath, std::function<void()> beforeExtract = {});
  /// Leaving the book (or deleting its cache): forget it and close its font files. The next
  /// ensureLoaded() builds the reader face over the selected family's open files again. Only
  /// the owner that opened the book closes it (a reader destroyed before it was entered does
  /// not close the open one). Main task, RenderLock held.
  void closeBook(const void* owner, GfxRenderer& renderer);
  /// What the open book's font came to (Off: the setting is off, no book, or not looked at yet).
  BookFontState bookFontState() const { return bookFontState_; }

 private:
  // The book font ensureLoaded() is to use ("" key = none).
  struct BookFontSpec {
    std::string key;                   // the book's cache dir + family: part of the reader font id
    std::array<std::string, 4> files;  // TrueType files by style role, "" = none
    std::string metrics;               // where its size measurement is cached
  };
  // ensureLoaded(): bookFont_ for the open book and the setting, looked at once per change.
  void refreshBookFont();
  const void* bookOwner_ = nullptr;
  std::string bookPath_;
  std::function<void()> beforeExtract_;
  int8_t bookFontFor_ = -1;  // the setting bookFont_ answers (0 / 1); -1 = look again
  BookFontSpec bookFont_;
  BookFontState bookFontState_ = BookFontState::Off;

  // Load the active SD family at the built-in UI point sizes and register each
  // as a size-matched script fallback for the corresponding UI font, so book
  // titles/list rows in scripts the built-ins lack (CJK, Greek, Cyrillic, ...)
  // render at the same size as the surrounding Latin UI text. No-op when no SD
  // family is loaded. Safe to call repeatedly (sizes already loaded are
  // reused).
  void setupUiFallbacks(GfxRenderer& renderer);

#if CROSSPOINT_VECTOR_FONTS
  // One style source file. SMALL files are read fully into `bytes` (resident,
  // PSRAM when present); LARGE files stream from `file` (kept open) so a multi-MB
  // file never sits in RAM. All faces (reader + UI sizes) share these sources.
  struct TtfSource {
    // Resident form: the whole file. Streamed form: a PSRAM prefix cache of the
    // file head (cmap/loca/hmtx) — empty when PSRAM couldn't fund it.
    freeink::font::PsramVector<uint8_t> bytes;
    bobo::storage::File file;  // open handle (streamed form)
    const uint8_t* flashData = nullptr;
    bool streamed = false;
    unsigned long size = 0;
    bool present = false;
  };
  using TtfSourceSet = std::array<TtfSource, 4>;

  // --- Vector (.ttf/.otf) font path (FreeInkFont via TtfEpdFont) -------------
  // Load/refresh the selected TTF family at the current reader size, register
  // it with the renderer, and track it so ensureSdCardFontReady() rebuilds its
  // glyph set per page. registryWasDirty forces a reload even if unchanged.
  void loadTtfFamily(const SdCardFontFamilyInfo& family, GfxRenderer& renderer, bool registryWasDirty);
  // Unregister + free the active TTF font (and its UI-size fallbacks), if any.
  void unloadTtf(GfxRenderer& renderer);
  // Register the loaded TTF at each built-in UI size as a script fallback, so UI
  // text (book titles, list rows, menus, status bar) in scripts the built-in
  // fonts lack renders in the chosen TTF. Mirrors setupUiFallbacks for .cpfont.
  void setupTtfUiFallbacks(GfxRenderer& renderer);
  // Once per settings file: make the built-in family the reader font.
  void applyDefaultFamily();
  // Largest single font file held resident (see openSource).
  static constexpr size_t kResidentMax = 6 * 1024 * 1024;
  // Resident bytes one family may hold across its style files. The regular
  // face may always go up to kResidentMax; bold/italic files stream once they
  // would push the family past this budget.
  static constexpr size_t kFamilyResidentBudget = 4 * 1024 * 1024;
  // Open one style source file (resident if it fits residentCap, else streamed).
  // prefixCache: give a streamed file the PSRAM head cache (reader faces).
  static bool openSource(TtfSource& source, const std::string& path, bool prefixCache,
                         size_t residentCap = kResidentMax);
  // Open every file of a vector family into `sources` by style role.
  static void openFamilySources(const SdCardFontFamilyInfo& family, TtfSourceSet& sources, bool prefixCache);
  // Register every present source with `font` (shared bytes / file handles),
  // as its main sources or as chain slot `chainSlot` (>= 0).
  static void addSources(TtfEpdFont& font, TtfSourceSet& sources, int chainSlot = -1);
  static void freeSources(TtfSourceSet& sources);
  // Visible-size scale for a family whose regular source is open: from the
  // family dir's metrics.txt when it matches the file, else measured and
  // cached there. latinOnly scales by x-height even for CJK-capable faces.
  static uint16_t familyScale(const SdCardFontFamilyInfo& family, TtfSource& regular, bool latinOnly);
  // familyScale's measurement, cached in `cachePath` ("" = not cached).
  static uint16_t scaleFromMetrics(const char* cachePath, TtfSource& regular, bool latinOnly, const char* name);
  // Build ttf_ over the open family sources (ttfSources_, latinSources_), or with the book font
  // (bookFont_) as its main sources and the family as chain slot 0. False: nothing built.
  bool buildReaderFace(const SdCardFontFamilyInfo& family, uint8_t size, size_t cacheBytes, uint16_t maxGlyphs,
                       bool fourBit, bool withBook);
  // Unregister and free ttf_ and the book font's files; the family's sources and UI faces stay.
  void dropReaderFace(GfxRenderer& renderer);
  // Unregister and free the preview face; its open file stays for another size of the same family.
  void dropPreviewFace(GfxRenderer& renderer);
  // The configured 西文 family when it is usable next to `mainFamily`, else nullptr.
  const SdCardFontFamilyInfo* latinFamilyFor(const SdCardFontFamilyInfo& mainFamily) const;
  // Built-in face as the last per-glyph fallback of `font` (chain slot 2).
  static void addBuiltinFallback(TtfEpdFont& font, const SdCardFontFamilyInfo& family);

  // The SD system font (BoBo 宋体, sysfont::family()) as a per-glyph fallback of the
  // UI faces and of the reader face (chain slot 1, ahead of the built-in base): the
  // characters the reading font and the embedded base lack (GB2312 level 2, Roman
  // numerals, ...) draw from it instead of a hole. One open handle on its regular
  // file, no PSRAM prefix cache; reads are serialized (the UI and reader faces may
  // read from different tasks). Each face builds its FreeType face for it only on
  // its first miss.
  struct SysFallback {
    std::mutex lock;  // around seek + read on `file`
    bobo::storage::File file;
    unsigned long size = 0;
    std::string family;
    std::string path;
    bool open = false;
  };
  // (Re)attach when the system font is on the card; idempotent. The reader face
  // picks it up at its next load.
  void attachSystemFallback();
  // Detach (the family is being replaced or deleted): UI chains cleared, the reader
  // face unloaded if it chains it, the handle closed. Main task, RenderLock held.
  void detachSystemFallback(GfxRenderer& renderer);
  static unsigned long systemRead(void* ctx, unsigned long offset, unsigned char* buffer, unsigned long count);
  // ReadFn for streamed sources: serves the PSRAM prefix cache first, SD after.
  static unsigned long prefixRead(void* ctx, unsigned long offset, unsigned char* buffer, unsigned long count);
#endif  // CROSSPOINT_VECTOR_FONTS

  SdCardFontRegistry registry_;
  SdCardFontManager manager_;
  std::atomic<bool> registryDirty_{false};

#if CROSSPOINT_VECTOR_FONTS
  // Active TTF font (at most one reader-size vector family loaded at a time).
  std::unique_ptr<TtfEpdFont> ttf_;
  // Up to 4 style sources: 0=regular (required), 1=bold, 2=italic, 3=bold-italic.
  TtfSourceSet ttfSources_;
  // The 西文 family's sources (chain slot 0 of ttf_), empty when none.
  TtfSourceSet latinSources_;
  std::string ttfFamily_;       // loaded vector family name ("" = none)
  std::string ttfLatinFamily_;  // 西文 family chained into ttf_ ("" = none)
  bool ttfChainsSystem_ = false;  // ttf_ reads sys_ (chain slot 1)
  SysFallback sys_;
  int ttfFontId_ = 0;           // renderer font id for ttf_ (0 = none)
  uint8_t ttfPointSize_ = 0;    // size ttf_ was built at
  uint16_t ttfScalePermille_ = 1000;
  // Chosen on the Plus glass with CMD:TEXT_LAB: full hinting keeps stems even,
  // gamma 1.6 trims the soft edge halo without thinning strokes.
  TtfEpdFont::InkStyle readerInkStyle_{freeink::font::FtFont::HintingMode::Auto, false, 0.0f, 1.0f, 1.3f};
  // UI-size TTF fallbacks (share ttfSources_); parallel to their renderer font ids.
  std::vector<std::unique_ptr<TtfEpdFont>> ttfUi_;
  std::vector<int> ttfUiIds_;
  // Preview face (font library detail page / text settings), own sources.
  std::unique_ptr<TtfEpdFont> preview_;
  TtfSourceSet previewSources_;
  std::string previewFamily_;
  int previewFontId_ = 0;
  // 使用出版方字体: the book font's files (ttf_'s main sources while ttfBookKey_ is set), always
  // streamed; the family's own size scales, kept for its chain slot behind a book font.
  TtfSourceSet bookSources_;
  std::string ttfBookKey_;
  uint16_t ttfFamilyScale_ = 1000;
  uint16_t ttfLatinScale_ = 1000;
#endif  // CROSSPOINT_VECTOR_FONTS
};

// Global SD card font system instance (defined in main.cpp).
extern SdCardFontSystem sdFontSystem;
