#pragma once

#include <SdCardFontRegistry.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

/// Shared utility for font installation (device download + browser upload).
/// Handles directory creation, file validation, staged installs, deletion,
/// and registry refresh.
class FontInstaller {
 public:
  enum class Error {
    OK,
    INVALID_FAMILY_NAME,
    INVALID_FILE,
    SD_WRITE_ERROR,
    MAX_FAMILIES_REACHED,
  };

  /// What a file's first bytes say it is. The firmware's FreeType build only
  /// has the TrueType (glyf) driver: CFF-flavoured OpenType ('OTTO') and
  /// collections ('ttcf') parse as fonts on a desktop but never load here.
  enum class FontFormat : uint8_t { Unknown, CpFont, TrueType, Cff, Collection };
  static FontFormat sniffFormat(const uint8_t* head, size_t len);

  explicit FontInstaller(SdCardFontRegistry& registry);

  /// Boot only (no font job runs yet): settle what a cut-short download/upload/swap left on the card. Staging folders
  /// (_dl_<family>, _up_<family>) go; an interrupted swap (commitStaging: live -> _old_, _dl_ -> live, _old_ removed)
  /// brings the previous, verified family back from _old_ when the live folder is missing, else drops _old_. Live
  /// family folders are never touched. (Port of bobo-sifli 48da4e1 cleanFontStaging, MERGE-GAP E2.)
  static void settleInterruptedInstalls();

  /// A family name is one directory level on the card: UTF-8 (e.g. Chinese)
  /// is fine; separators, "..", a leading '.'/'_' (hidden / staging dirs),
  /// control bytes and FAT-reserved characters are not. Short enough to fit
  /// CrossPointSettings::sdFontFamilyName (63 bytes).
  static bool isValidFamilyName(const char* name);

  /// Validate a .cpfont filename: ends with ".cpfont", no path separators or
  /// traversal sequences, basename uses only alphanumeric + hyphen + underscore
  /// + dot (only as the extension separator). Rejects "../foo.cpfont" and
  /// "evil/foo.cpfont".
  static bool isValidCpfontFilename(const char* name);

  /// Validate a font filename the library may ship: a .cpfont as above, or a
  /// TrueType/OpenType file (.ttf/.otf, case-insensitive extension) with the
  /// same basename rules. The registry renders vector families through
  /// FreeInkFont at any size.
  static bool isValidFontFilename(const char* name);

  /// True when the first 8 bytes are a .cpfont header or a TrueType sfnt
  /// (0x00010000 / 'true'). CFF ('OTTO') and collections are rejected.
  static bool hasFontMagic(const uint8_t* head, size_t len);

  /// Ensure /<root>/<family>/ exists, where <root> is /.fonts (preferred) or /fonts.
  /// Re-uses the existing root if the family is already installed; otherwise
  /// creates it under SdCardFontRegistry::defaultWriteRoot().
  bool ensureFamilyDir(const char* familyName);

  /// Validate a .cpfont file on disk (check magic bytes).
  bool validateCpfontFile(const char* path);

  /// Validate a downloaded font file on disk: .cpfont or TrueType magic.
  bool validateFontFile(const char* path);

  /// Write the family's display name (UTF-8, e.g. the Chinese name the
  /// cloud library lists it under) to /<root>/<family>/name.txt. The registry
  /// reads it back into SdCardFontFamilyInfo::displayName. Empty = remove.
  bool writeDisplayName(const char* familyName, const char* displayName);
  static constexpr const char* DISPLAY_NAME_FILE = "name.txt";
  /// Cached visible-size metrics (SdCardFontSystem); dropped on reinstall.
  static constexpr const char* METRICS_FILE = "metrics.txt";

  /// "<root>/<family>": the installed family's folder (or where a new one goes).
  static void buildFamilyDir(const char* family, char* outBuf, size_t outBufSize);

  // --- files.sha256 / LICENSE.txt / coverage.txt -----------------------------
  /// files.sha256 in a family folder: "<sha256 hex>  <file>" per line (the
  /// sha256sum format, checkable on a PC). Written by downloads and uploads; the
  /// library compares it with the manifest, the system-font check trusts it
  /// instead of re-hashing megabytes at every boot.
  static constexpr const char* RECEIPT_FILE = "files.sha256";
  static bool readReceipt(const char* dir, const char* fileName, uint8_t sha[32]);
  static bool setReceipt(const char* dir, const char* fileName, const uint8_t sha[32]);
  /// The font's licence text (from the manifest's licenseUrl).
  static constexpr const char* LICENSE_FILE = "LICENSE.txt";
  /// SHA-256 of a file on the card. progress(bytes done, file size) per block.
  static bool hashFile(const char* path, uint8_t sha[32],
                       const std::function<void(uint32_t, uint32_t)>& progress = nullptr);

  // --- browser upload ---------------------------------------------------------
  /// An ASCII name for the card from a user's file or family name: keeps
  /// [A-Za-z0-9_-] (spaces become '_'); a name with other characters (Chinese)
  /// gets an 8-digit hash of the whole name appended ("font-1a2b3c4d" when no
  /// ASCII is left), so two Chinese names never share a folder. The original
  /// name is kept in name.txt.
  static std::string safeName(const std::string& utf8, size_t maxLen = 40);
  /// The family part of a font file name: the stem without a trailing style
  /// word ("LXGWWenKai-Bold.ttf" -> "LXGWWenKai", "霞鹜文楷 粗体.ttf" -> "霞鹜文楷").
  static std::string familyStem(const std::string& fileName);
  /// Uploads land in "<root>/_up_<family>/" (the registry skips '_' folders)
  /// and move into the family one file at a time once checked.
  bool beginUpload(const char* familyName);
  static void buildUploadPath(const char* family, const char* filename, char* outBuf, size_t outBufSize);
  /// Moves a checked upload into the family folder (replacing a file of that
  /// name), records its hash and writes name.txt for a new family. The caller
  /// has released open handles on the family (SdCardFontSystem::releaseFamily).
  bool commitUpload(const char* familyName, const char* filename, const uint8_t sha[32], const char* displayName);
  void abortUpload(const char* familyName);

  /// Build the full SD path for a font file.
  /// Writes "/<root>/<family>/<filename>" to outBuf, choosing <root> the same
  /// way ensureFamilyDir does (existing install dir, else default-write root).
  static void buildFontPath(const char* family, const char* filename, char* outBuf, size_t outBufSize);

  // --- Staged install -------------------------------------------------------
  // A download lands in <root>/_dl_<family>/ (the registry skips '_' dirs),
  // and only a complete, verified set replaces <root>/<family>/. A failed or
  // cancelled update therefore leaves the installed version untouched.

  /// Create an empty staging dir (removing leftovers of an earlier attempt).
  bool beginStaging(const char* familyName);
  /// "<root>/_dl_<family>/<filename>".
  static void buildStagingPath(const char* family, const char* filename, char* outBuf, size_t outBufSize);
  /// Write name.txt into the staging dir, then swap it in for the installed
  /// family (old dir -> _old_<family> -> removed). On a failed swap the old
  /// version is put back. The caller must have released any open handle on
  /// the installed files first (SdCardFontSystem::releaseFamily).
  bool commitStaging(const char* familyName, const char* displayName);
  /// Remove the staging dir.
  void abortStaging(const char* familyName);

  /// Delete a family directory and all font files in it. If it was the active
  /// reader or Latin font, that setting falls back. The caller must have
  /// released any open handle on its files first.
  Error deleteFamily(const char* familyName);

  /// Re-run registry discovery to pick up new/removed fonts.
  void refreshRegistry();

  /// Check whether a family name already exists in the registry.
  bool isFamilyInstalled(const char* familyName) const;

 private:
  SdCardFontRegistry& registry_;

  static constexpr const char* CPFONT_MAGIC = "CPFONT\0";
  static constexpr size_t CPFONT_MAGIC_LEN = 8;
  static constexpr const char* STAGING_PREFIX = "_dl_";
  static constexpr const char* UPLOAD_PREFIX = "_up_";
  static constexpr const char* RETIRED_PREFIX = "_old_";
  // Root a new or updated install is written to: the family's current root,
  // else the default-write root.
  static const char* installRoot(const char* familyName);
};
