#include "FontInstaller.h"

#include <CryptoPsa.h>
#include <bobo/storage.h>
#include <Logging.h>
#include <Memory.h>

#include <cctype>
#include <cstdio>
#include <cstring>
#include <strings.h>  // strcasecmp

#include <SdPaths.h>
#include <vector>

#include "CrossPointSettings.h"

FontInstaller::FontInstaller(SdCardFontRegistry& registry) : registry_(registry) {}

void FontInstaller::settleInterruptedInstalls() {
  namespace st = bobo::storage;
  for (const char* root : {BOBO_SD_FONTS_HIDDEN, BOBO_SD_FONTS_VISIBLE}) {
    std::vector<std::string> names;
    {
      st::File d = st::open(root);
      if (!d || !d.isDirectory()) continue;
      for (st::File f = d.openNextFile(); f && names.size() < 64; f = d.openNextFile()) {
        if (!f.isDirectory()) continue;
        char name[64];
        f.getName(name, sizeof(name));
        if (!strncmp(name, "_old_", 5) || !strncmp(name, "_dl_", 4) || !strncmp(name, "_up_", 4)) names.emplace_back(name);
      }
    }
    for (const bool retiredPass : {true, false}) {  // _old_ first: it may still be the only copy of a family
      for (const auto& n : names) {
        const bool retired = n.compare(0, 5, "_old_") == 0;
        if (retired != retiredPass) continue;
        const std::string path = std::string(root) + "/" + n;
        if (retired) {
          const std::string live = std::string(root) + "/" + n.substr(5);
          if (!st::exists(live.c_str())) {
            const bool ok = st::rename(path.c_str(), live.c_str());
            LOG_INF("FONT", "boot: %s restored as %s (interrupted install): %s", path.c_str(), live.c_str(),
                    ok ? "ok" : "FAILED");
            continue;
          }
        }
        const bool ok = st::removeDir(path.c_str());
        LOG_INF("FONT", "boot: removed leftover %s: %s", path.c_str(), ok ? "ok" : "FAILED");
      }
    }
  }
}

bool FontInstaller::isValidFamilyName(const char* name) {
  if (name == nullptr || name[0] == '\0') return false;
  if (name[0] == '.' || name[0] == '_') return false;  // hidden, or a staging/retired dir
  const size_t len = strlen(name);
  if (len >= sizeof(CrossPointSettings::sdFontFamilyName)) return false;
  if (strstr(name, "..") != nullptr) return false;
  for (const char* p = name; *p != '\0'; ++p) {
    const auto c = static_cast<unsigned char>(*p);
    if (c >= 0x80) continue;  // UTF-8 lead/continuation bytes (SdFat stores UTF-8 long names)
    if (c < 0x20 || c == 0x7F) return false;
    if (strchr("/\\:*?\"<>|", c) != nullptr) return false;
  }
  // FAT drops trailing dots/spaces, which would make the dir unfindable by name.
  const char last = name[len - 1];
  return last != ' ' && last != '.';
}

bool FontInstaller::isValidCpfontFilename(const char* name) {
  if (name == nullptr || name[0] == '\0') return false;

  // Reject path separators / traversal up front. Anything that could escape
  // the family directory or refer to a different one is a hard reject.
  if (strstr(name, "..") != nullptr) return false;
  if (strchr(name, '/') != nullptr) return false;
  if (strchr(name, '\\') != nullptr) return false;

  // Must end with ".cpfont" exactly.
  static constexpr char kExt[] = ".cpfont";
  static constexpr size_t kExtLen = sizeof(kExt) - 1;
  size_t nameLen = strlen(name);
  if (nameLen <= kExtLen) return false;
  if (strcmp(name + nameLen - kExtLen, kExt) != 0) return false;

  // Basename (before .cpfont) must be alphanumeric + hyphen + underscore only.
  // No additional dots — keeps stray "Foo.cpfont.tmp"-style names out.
  size_t baseLen = nameLen - kExtLen;
  for (size_t i = 0; i < baseLen; ++i) {
    char c = name[i];
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-' && c != '_') {
      return false;
    }
  }
  return true;
}

bool FontInstaller::isValidFontFilename(const char* name) {
  if (isValidCpfontFilename(name)) return true;
  if (name == nullptr || name[0] == '\0') return false;
  if (strstr(name, "..") != nullptr) return false;
  if (strchr(name, '/') != nullptr) return false;
  if (strchr(name, '\\') != nullptr) return false;

  const size_t nameLen = strlen(name);
  if (nameLen <= 4) return false;
  const char* ext = name + nameLen - 4;
  if (strcasecmp(ext, ".ttf") != 0 && strcasecmp(ext, ".otf") != 0) return false;
  const size_t baseLen = nameLen - 4;
  for (size_t i = 0; i < baseLen; ++i) {
    const char c = name[i];
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-' && c != '_') return false;
  }
  return true;
}

FontInstaller::FontFormat FontInstaller::sniffFormat(const uint8_t* head, const size_t len) {
  if (!head || len < 4) return FontFormat::Unknown;
  if (len >= CPFONT_MAGIC_LEN && memcmp(head, "CPFONT\0\0", CPFONT_MAGIC_LEN) == 0) return FontFormat::CpFont;
  static const uint8_t kTrueType[4] = {0x00, 0x01, 0x00, 0x00};
  if (memcmp(head, kTrueType, 4) == 0 || memcmp(head, "true", 4) == 0) return FontFormat::TrueType;
  if (memcmp(head, "OTTO", 4) == 0) return FontFormat::Cff;
  if (memcmp(head, "ttcf", 4) == 0) return FontFormat::Collection;
  return FontFormat::Unknown;
}

bool FontInstaller::hasFontMagic(const uint8_t* head, size_t len) {
  if (len < 8) return false;
  const FontFormat format = sniffFormat(head, len);
  return format == FontFormat::CpFont || format == FontFormat::TrueType;
}

const char* FontInstaller::installRoot(const char* familyName) {
  const char* root = SdCardFontRegistry::findFamilyRoot(familyName);
  return root ? root : SdCardFontRegistry::defaultWriteRoot();
}

bool FontInstaller::ensureFamilyDir(const char* familyName) {
  // Reuse the family's existing root if installed; otherwise pick the
  // default-write root (hidden if no roots exist yet).
  const char* root = installRoot(familyName);

  if (!bobo::storage::exists(root)) {
    if (!bobo::storage::mkdir(root)) {
      LOG_ERR("FONT", "Failed to create fonts dir: %s", root);
      return false;
    }
  }

  char dirPath[160];
  snprintf(dirPath, sizeof(dirPath), "%s/%s", root, familyName);

  if (!bobo::storage::exists(dirPath)) {
    if (!bobo::storage::mkdir(dirPath)) {
      LOG_ERR("FONT", "Failed to create family dir: %s", dirPath);
      return false;
    }
  }
  return true;
}

bool FontInstaller::validateCpfontFile(const char* path) {
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("FONT", path, file)) {
    LOG_ERR("FONT", "Cannot open for validation: %s", path);
    return false;
  }

  uint8_t magic[CPFONT_MAGIC_LEN];
  size_t bytesRead = file.read(magic, CPFONT_MAGIC_LEN);
  file.close();

  if (bytesRead < CPFONT_MAGIC_LEN) {
    LOG_ERR("FONT", "File too small: %s (%zu bytes)", path, bytesRead);
    return false;
  }

  if (memcmp(magic, "CPFONT\0\0", CPFONT_MAGIC_LEN) != 0) {
    LOG_ERR("FONT", "Bad magic in: %s", path);
    return false;
  }

  return true;
}

bool FontInstaller::validateFontFile(const char* path) {
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("FONT", path, file)) {
    LOG_ERR("FONT", "Cannot open for validation: %s", path);
    return false;
  }
  uint8_t head[8];
  const size_t bytesRead = file.read(head, sizeof(head));
  file.close();
  if (!hasFontMagic(head, bytesRead)) {
    LOG_ERR("FONT", "Not a .cpfont or TrueType file: %s", path);
    return false;
  }
  return true;
}

namespace {
bool writeSmallFile(const char* path, const char* text) {
  if (text == nullptr || text[0] == '\0') {
    if (bobo::storage::exists(path)) bobo::storage::remove(path);
    return true;
  }
  bobo::storage::File file;
  if (!bobo::storage::openFileForWrite("FONT", path, file)) {
    LOG_ERR("FONT", "Cannot write %s", path);
    return false;
  }
  // name.txt is read back up to 63 bytes: cut there, at a UTF-8 character boundary.
  size_t len = strnlen(text, 63);
  while (len > 0 && text[len] != '\0' && (static_cast<uint8_t>(text[len]) & 0xC0) == 0x80) --len;
  const bool ok = file.write(reinterpret_cast<const uint8_t*>(text), len) == len;
  file.close();
  return ok;
}
}  // namespace

bool FontInstaller::writeDisplayName(const char* familyName, const char* displayName) {
  if (!isValidFamilyName(familyName)) return false;
  char path[160];
  buildFontPath(familyName, DISPLAY_NAME_FILE, path, sizeof(path));
  return writeSmallFile(path, displayName);
}

void FontInstaller::buildFamilyDir(const char* family, char* outBuf, size_t outBufSize) {
  snprintf(outBuf, outBufSize, "%s/%s", installRoot(family), family);
}

namespace {
void toHex(const uint8_t sha[32], char out[65]) {
  static const char kHex[] = "0123456789abcdef";
  for (int i = 0; i < 32; ++i) {
    out[2 * i] = kHex[sha[i] >> 4];
    out[2 * i + 1] = kHex[sha[i] & 0xF];
  }
  out[64] = '\0';
}

bool fromHex(const char* hex, uint8_t sha[32]) {
  for (int i = 0; i < 64; ++i) {
    const char c = hex[i];
    if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
  }
  for (int i = 0; i < 32; ++i) {
    char byte[3] = {hex[2 * i], hex[2 * i + 1], '\0'};
    sha[i] = static_cast<uint8_t>(strtoul(byte, nullptr, 16));
  }
  return true;
}

constexpr size_t kReceiptMax = 4096;
}  // namespace

bool FontInstaller::readReceipt(const char* dir, const char* fileName, uint8_t sha[32]) {
  char path[192];
  snprintf(path, sizeof(path), "%s/%s", dir, RECEIPT_FILE);
  std::string text;
  if (!bobo::storage::exists(path) || !bobo::storage::readFileToString("FONT", path, kReceiptMax, text)) return false;
  size_t at = 0;
  while (at < text.size()) {
    size_t end = text.find('\n', at);
    if (end == std::string::npos) end = text.size();
    std::string line = text.substr(at, end - at);
    at = end + 1;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    // "<64 hex>  <name>" (a '*' before the name marks binary mode in sha256sum).
    if (line.size() < 67 || line[64] != ' ') continue;
    size_t name = 65;
    while (name < line.size() && (line[name] == ' ' || line[name] == '*')) ++name;
    if (line.compare(name, std::string::npos, fileName) == 0) return fromHex(line.c_str(), sha);
  }
  return false;
}

bool FontInstaller::setReceipt(const char* dir, const char* fileName, const uint8_t sha[32]) {
  char path[192];
  snprintf(path, sizeof(path), "%s/%s", dir, RECEIPT_FILE);
  std::string text;
  if (bobo::storage::exists(path)) bobo::storage::readFileToString("FONT", path, kReceiptMax, text);
  std::string out;
  size_t at = 0;
  while (at < text.size()) {
    size_t end = text.find('\n', at);
    if (end == std::string::npos) end = text.size();
    std::string line = text.substr(at, end - at);
    at = end + 1;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.size() < 67) continue;
    size_t name = 65;
    while (name < line.size() && (line[name] == ' ' || line[name] == '*')) ++name;
    if (line.compare(name, std::string::npos, fileName) == 0) continue;  // replaced below
    out.append(line).append("\n");
  }
  char hex[65];
  toHex(sha, hex);
  out.append(hex).append("  ").append(fileName).append("\n");
  bobo::storage::File file;
  if (!bobo::storage::openFileForWrite("FONT", path, file)) return false;
  const bool ok = file.write(reinterpret_cast<const uint8_t*>(out.data()), out.size()) == out.size();
  file.close();
  return ok;
}

bool FontInstaller::hashFile(const char* path, uint8_t sha[32], const std::function<void(uint32_t, uint32_t)>& progress) {
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("FONT", path, file)) return false;
  constexpr size_t kBlock = 16 * 1024;
  auto buffer = makeUniqueNoThrow<uint8_t[]>(kBlock);
  if (!buffer) {
    file.close();
    return false;
  }
  const uint32_t total = static_cast<uint32_t>(file.fileSize());
  crypto::Sha256 hash;
  uint32_t done = 0;
  bool ok = true;
  while (ok) {
    const int n = file.read(buffer.get(), kBlock);
    if (n < 0) ok = false;
    if (n <= 0) break;
    ok = hash.update(buffer.get(), static_cast<size_t>(n));
    done += static_cast<uint32_t>(n);
    if (progress) progress(done, total);
  }
  file.close();
  return ok && done == total && hash.finish(sha);
}

std::string FontInstaller::safeName(const std::string& utf8, const size_t maxLen) {
  std::string ascii;
  bool other = false;
  for (const char ch : utf8) {
    const auto c = static_cast<unsigned char>(ch);
    if (std::isalnum(c) || c == '-' || c == '_') {
      ascii += static_cast<char>(c);
    } else if (c == ' ' || c == '.') {
      if (!ascii.empty() && ascii.back() != '_') ascii += '_';
    } else {
      other = true;
    }
  }
  while (!ascii.empty() && (ascii.back() == '_' || ascii.back() == '-')) ascii.pop_back();
  while (!ascii.empty() && (ascii.front() == '_' || ascii.front() == '-')) ascii.erase(ascii.begin());
  if (!other && !ascii.empty()) return ascii.substr(0, maxLen);
  // FNV-1a of the whole name: stable, and different for different Chinese names.
  uint32_t hash = 2166136261u;
  for (const char ch : utf8) {
    hash ^= static_cast<uint8_t>(ch);
    hash *= 16777619u;
  }
  char suffix[10];
  snprintf(suffix, sizeof(suffix), "-%08x", static_cast<unsigned>(hash));
  if (ascii.empty()) ascii = "font";
  if (ascii.size() > maxLen - 9) ascii.resize(maxLen - 9);
  return ascii + suffix;
}

std::string FontInstaller::familyStem(const std::string& fileName) {
  std::string stem = fileName;
  const size_t slash = stem.find_last_of("/\\");
  if (slash != std::string::npos) stem.erase(0, slash + 1);
  const size_t dot = stem.rfind('.');
  if (dot != std::string::npos && dot > 0) stem.resize(dot);
  static const char* const kStyles[] = {"BoldItalic", "BoldOblique", "SemiBold", "Semibold", "DemiBold", "ExtraBold",
                                        "ExtraLight", "UltraLight", "Regular",  "Italic",   "Oblique",  "Medium",
                                        "Light",      "Black",      "Heavy",    "Bold",     "Thin",     "Book",
                                        "Normal",     "常规",       "粗体",     "斜体",     "细体",     "中等"};
  // Strip trailing "<sep><style>" words: "Foo-Bold-Italic" -> "Foo".
  for (bool stripped = true; stripped;) {
    stripped = false;
    for (const char* style : kStyles) {
      const size_t len = strlen(style);
      if (stem.size() <= len + 1) continue;
      const size_t at = stem.size() - len;
      if (strcasecmp(stem.c_str() + at, style) != 0) continue;
      const char sep = stem[at - 1];
      if (sep != '-' && sep != '_' && sep != ' ') continue;
      stem.resize(at - 1);
      while (!stem.empty() && (stem.back() == ' ' || stem.back() == '-' || stem.back() == '_')) stem.pop_back();
      stripped = true;
      break;
    }
  }
  return stem;
}

bool FontInstaller::beginUpload(const char* familyName) {
  if (!isValidFamilyName(familyName)) return false;
  const char* root = installRoot(familyName);
  if (!bobo::storage::exists(root) && !bobo::storage::mkdir(root)) return false;
  char dir[160];
  snprintf(dir, sizeof(dir), "%s/%s%s", root, UPLOAD_PREFIX, familyName);
  return bobo::storage::exists(dir) || bobo::storage::mkdir(dir);
}

void FontInstaller::buildUploadPath(const char* family, const char* filename, char* outBuf, size_t outBufSize) {
  snprintf(outBuf, outBufSize, "%s/%s%s/%s", installRoot(family), UPLOAD_PREFIX, family, filename);
}

bool FontInstaller::commitUpload(const char* familyName, const char* filename, const uint8_t sha[32],
                                 const char* displayName) {
  if (!isValidFamilyName(familyName) || !isValidFontFilename(filename)) return false;
  const bool isNew = !bobo::storage::exists((std::string(installRoot(familyName)) + "/" + familyName).c_str());
  if (!ensureFamilyDir(familyName)) return false;
  char staged[192];
  char live[192];
  char dir[160];
  buildUploadPath(familyName, filename, staged, sizeof(staged));
  buildFontPath(familyName, filename, live, sizeof(live));
  buildFamilyDir(familyName, dir, sizeof(dir));
  if (!bobo::storage::replaceFile(staged, live)) {
    LOG_ERR("FONT", "Failed to move %s into place", staged);
    return false;
  }
  setReceipt(dir, filename, sha);
  // A replaced face may measure differently: SdCardFontSystem re-measures.
  char cache[200];
  snprintf(cache, sizeof(cache), "%s/%s", dir, METRICS_FILE);
  if (bobo::storage::exists(cache)) bobo::storage::remove(cache);
  snprintf(cache, sizeof(cache), "%s/coverage.txt", dir);
  if (bobo::storage::exists(cache)) bobo::storage::remove(cache);
  char namePath[192];
  snprintf(namePath, sizeof(namePath), "%s/%s", dir, DISPLAY_NAME_FILE);
  if ((isNew || !bobo::storage::exists(namePath)) && displayName && *displayName && strcmp(displayName, familyName) != 0) {
    writeDisplayName(familyName, displayName);
  }
  abortUpload(familyName);  // drop the staging folder once empty
  return true;
}

void FontInstaller::abortUpload(const char* familyName) {
  if (!isValidFamilyName(familyName)) return;
  char dir[160];
  snprintf(dir, sizeof(dir), "%s/%s%s", installRoot(familyName), UPLOAD_PREFIX, familyName);
  if (bobo::storage::exists(dir) && !bobo::storage::removeDir(dir)) LOG_ERR("FONT", "Failed to remove upload dir: %s", dir);
}

void FontInstaller::buildFontPath(const char* family, const char* filename, char* outBuf, size_t outBufSize) {
  // Use the same root selection as ensureFamilyDir: existing install dir wins,
  // otherwise the default-write root.
  snprintf(outBuf, outBufSize, "%s/%s/%s", installRoot(family), family, filename);
}

void FontInstaller::buildStagingPath(const char* family, const char* filename, char* outBuf, size_t outBufSize) {
  snprintf(outBuf, outBufSize, "%s/%s%s/%s", installRoot(family), STAGING_PREFIX, family, filename);
}

bool FontInstaller::beginStaging(const char* familyName) {
  if (!isValidFamilyName(familyName)) return false;
  const char* root = installRoot(familyName);
  if (!bobo::storage::exists(root) && !bobo::storage::mkdir(root)) {
    LOG_ERR("FONT", "Failed to create fonts dir: %s", root);
    return false;
  }
  char dir[160];
  snprintf(dir, sizeof(dir), "%s/%s%s", root, STAGING_PREFIX, familyName);
  if (bobo::storage::exists(dir) && !bobo::storage::removeDir(dir)) {
    LOG_ERR("FONT", "Failed to clear staging dir: %s", dir);
    return false;
  }
  if (!bobo::storage::mkdir(dir)) {
    LOG_ERR("FONT", "Failed to create staging dir: %s", dir);
    return false;
  }
  return true;
}

void FontInstaller::abortStaging(const char* familyName) {
  if (!isValidFamilyName(familyName)) return;
  char dir[160];
  snprintf(dir, sizeof(dir), "%s/%s%s", installRoot(familyName), STAGING_PREFIX, familyName);
  if (bobo::storage::exists(dir) && !bobo::storage::removeDir(dir)) LOG_ERR("FONT", "Failed to remove staging dir: %s", dir);
}

bool FontInstaller::commitStaging(const char* familyName, const char* displayName) {
  if (!isValidFamilyName(familyName)) return false;
  const char* root = installRoot(familyName);
  char staged[160];
  char live[160];
  char retired[160];
  snprintf(staged, sizeof(staged), "%s/%s%s", root, STAGING_PREFIX, familyName);
  snprintf(live, sizeof(live), "%s/%s", root, familyName);
  snprintf(retired, sizeof(retired), "%s/%s%s", root, RETIRED_PREFIX, familyName);

  char path[192];
  snprintf(path, sizeof(path), "%s/%s", staged, DISPLAY_NAME_FILE);
  if (!writeSmallFile(path, displayName)) return false;

  if (bobo::storage::exists(retired)) bobo::storage::removeDir(retired);  // leftover of an interrupted swap
  const bool hadLive = bobo::storage::exists(live);
  if (hadLive && !bobo::storage::rename(live, retired)) {
    LOG_ERR("FONT", "Failed to retire %s", live);
    return false;
  }
  if (!bobo::storage::rename(staged, live)) {
    LOG_ERR("FONT", "Failed to move %s into place", staged);
    if (hadLive && !bobo::storage::rename(retired, live)) LOG_ERR("FONT", "Failed to restore %s", live);
    return false;
  }
  if (hadLive && !bobo::storage::removeDir(retired)) LOG_ERR("FONT", "Failed to remove %s", retired);
  return true;
}

FontInstaller::Error FontInstaller::deleteFamily(const char* familyName) {
  if (!isValidFamilyName(familyName)) {
    return Error::INVALID_FAMILY_NAME;
  }

  // A family may exist in either root (or, edge case, both). Remove from both,
  // together with any staged download or upload of it.
  const char* roots[] = {SdCardFontRegistry::FONTS_DIR_HIDDEN, SdCardFontRegistry::FONTS_DIR_VISIBLE};
  bool sawAny = false;
  for (const char* root : roots) {
    char dirPath[160];
    snprintf(dirPath, sizeof(dirPath), "%s/%s%s", root, STAGING_PREFIX, familyName);
    if (bobo::storage::exists(dirPath)) bobo::storage::removeDir(dirPath);
    snprintf(dirPath, sizeof(dirPath), "%s/%s%s", root, UPLOAD_PREFIX, familyName);
    if (bobo::storage::exists(dirPath)) bobo::storage::removeDir(dirPath);
    snprintf(dirPath, sizeof(dirPath), "%s/%s", root, familyName);
    if (!bobo::storage::exists(dirPath)) continue;
    sawAny = true;
    if (!bobo::storage::removeDir(dirPath)) {
      LOG_ERR("FONT", "Failed to remove family dir: %s", dirPath);
      return Error::SD_WRITE_ERROR;
    }
  }

  if (!sawAny) {
    LOG_DBG("FONT", "Family not found in any fonts root: %s", familyName);
    return Error::OK;  // Already gone
  }

  // The active font is gone: back to the built-in family.
  if (strcmp(SETTINGS.sdFontFamilyName, familyName) == 0) {
    SETTINGS.resetReaderFont();
    LOG_DBG("FONT", "Active font deleted (%s): back to the built-in", familyName);
  }
  if (strcmp(SETTINGS.latinFontFamilyName, familyName) == 0) {
    SETTINGS.latinFontFamilyName[0] = '\0';
    SETTINGS.saveToFile();
  }

  return Error::OK;
}

void FontInstaller::refreshRegistry() { registry_.discover(); }

bool FontInstaller::isFamilyInstalled(const char* familyName) const {
  return registry_.findFamily(familyName) != nullptr;
}
