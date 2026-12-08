#include "WeReadStore.h"

#include <ArduinoJson.h>
#include <Logging.h>
#include <ObfuscationUtils.h>
#include <SdPaths.h>
#include <SupportEvents.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <bobo/time.h>
namespace WeReadStore {
namespace {

constexpr size_t kMaxSessionFileSize = 2048;
constexpr char kDisclaimerAcceptanceMarker[] = "WRD1\n";
constexpr char kSessionMagic[] = "WRA1\n";
constexpr char kShelfPartPath[] = BOBO_SD_WEREAD_DIR "/shelf.bin.part";
constexpr char kJsonSessionPath[] = BOBO_SD_DATA_DIR "/weread_session.json";  // builds before session.bin

template <size_t N>
bool setBounded(char (&dest)[N], const char* value, const size_t len) {
  if (!value || len >= N || memchr(value, '\n', len) || memchr(value, '\r', len)) return false;
  if (len == 0) {
    dest[0] = '\0';
    return true;
  }
  memcpy(dest, value, len);
  dest[len] = '\0';
  return true;
}

}  // namespace

void Session::clear() { memset(this, 0, sizeof(*this)); }

bool Session::setCookie(const char* name, const char* value, const size_t valueLen) {
  if (!name || !value) return false;
  if (strcmp(name, "wr_vid") == 0) return setBounded(vid, value, valueLen);
  if (strcmp(name, "wr_skey") == 0) return setBounded(skey, value, valueLen);
  if (strcmp(name, "wr_rt") == 0) return setBounded(rt, value, valueLen);
  return false;
}

bool Session::cookieHeader(char* out, const size_t outSize) const {
  if (!out || outSize == 0 || !valid()) return false;
  const int written =
      snprintf(out, outSize, "wr_vid=%s; wr_skey=%s%s%s", vid, skey, rt[0] ? "; wr_rt=" : "", rt[0] ? rt : "");
  return written > 0 && static_cast<size_t>(written) < outSize;
}

bool hasAcceptedDisclaimer() {
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("WR", kDisclaimerAcceptancePath, file)) return false;
  char marker[sizeof(kDisclaimerAcceptanceMarker)] = {};
  const int got = file.read(reinterpret_cast<uint8_t*>(marker), sizeof(marker) - 1);
  return got > 0 && memcmp(marker, kDisclaimerAcceptanceMarker, sizeof(kDisclaimerAcceptanceMarker) - 1) == 0;
}

bool acceptDisclaimer() {
  if (!ensureRoot()) return false;

  {
    bobo::storage::File file;
    if (!bobo::storage::openFileForWrite("WR", kDisclaimerAcceptancePath, file) ||
        file.write(kDisclaimerAcceptanceMarker, sizeof(kDisclaimerAcceptanceMarker) - 1) !=
            sizeof(kDisclaimerAcceptanceMarker) - 1) {
      return false;
    }
    file.flush();
  }
  return hasAcceptedDisclaimer();
}

namespace {
bool removeContentTree(const std::string& path) {
  if (!bobo::storage::exists(path.c_str())) return true;
  auto dir = bobo::storage::open(path.c_str());
  if (!dir || !dir.isDirectory()) return false;
  for (auto entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
    char name[128];
    entry.getName(name, sizeof(name));
    const bool folder = entry.isDirectory();
    entry.close();
    const auto child = path + "/" + name;
    if (!(folder ? removeContentTree(child) : bobo::storage::remove(child.c_str()))) return false;
    bobo::time::delay(1);  // Release storage ownership and feed the watchdog between files.
  }
  dir.close();
  return bobo::storage::removeDir(path.c_str());
}
}  // namespace
bool removeObsoleteContent() {
  const auto marker = std::string(kRoot) + "/content-format.v2";
  if (bobo::storage::exists(marker.c_str())) return true;
  if (!ensureRoot()) return false;
  auto root = bobo::storage::open(kRoot);
  if (!root) return false;
  for (auto entry = root.openNextFile(); entry; entry = root.openNextFile()) {
    char id[64];
    entry.getName(id, sizeof(id));
    const bool book = entry.isDirectory() && *id &&
                      strspn(id, "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-") == strlen(id);
    entry.close();
    if (!book) continue;
    const auto directory = bookDirectory(id);
    if (!bobo::storage::exists((directory + "/toc.bin").c_str()) && !bobo::storage::exists((directory + "/reader.bobo").c_str()))
      continue;
    LOG_INF("WR", "Removing obsolete development content: book=%s", id);
    if (!removeContentTree(directory + "/chapters")) return false;
    // These are derived chapter resources; cover sources live in the book root.
    if (!removeContentTree(directory + "/images")) return false;
    const auto complete = directory + "/complete.bin";
    if (bobo::storage::exists(complete.c_str()) && !bobo::storage::remove(complete.c_str())) return false;
    const auto cache = sdpaths::epubCacheDir(directory + "/reader.bobo");
    if (!removeContentTree(cache + "/html") || !removeContentTree(cache + "/sections")) return false;
    // Keep progress.bin, credentials, time ledgers, TOC and all cover thumbnails.
    const auto metadata = cache + "/book.bin";
    if (bobo::storage::exists(metadata.c_str()) && !bobo::storage::remove(metadata.c_str())) return false;
  }
  root.close();
  LOG_INF("WR", "Obsolete content removed; account, covers and reading records preserved");
  return bobo::storage::writeFile(marker.c_str(), String("2"));
}

namespace {
// One fixed 832-byte copy avoids diagnostic SD reads and repeated allocation.
std::recursive_mutex sessionMutex;
Session cachedWebSession;
std::atomic<bool> webSessionKnown{false};
std::atomic<bool> cachedWebValid{false};
struct CacheSessionOnReturn {
  Session& session;
  bool native;
  support::Event failure = support::Event::SessionInvalid;
  ~CacheSessionOnReturn() {
    if (!native) {
      support::record(session.valid() ? support::Event::SessionLoaded : failure);
      cachedWebSession = session;
      cachedWebValid.store(session.valid());
      webSessionKnown.store(true);
    }
  }
};
}  // namespace

bool cachedSessionKnown() { return webSessionKnown.load(); }
bool hasCachedSession() { return cachedWebValid.load(); }
bool copyCachedSessionCookie(char* out, size_t capacity) {
  std::lock_guard<std::recursive_mutex> lock(sessionMutex);
  if (!out || !capacity) return false;
  out[0] = '\0';
  return cachedWebSession.valid() && cachedWebSession.cookieHeader(out, capacity);
}

bool loadSession(Session& session, bool native) {
  std::lock_guard<std::recursive_mutex> lock(sessionMutex);
  CacheSessionOnReturn cache{session, native};
  const char* sessionPath = native ? BOBO_SD_WEREAD_DIR "/native-session.bin" : kSessionPath;
  session.clear();
  if (!bobo::storage::exists(sessionPath)) {
    cache.failure = support::Event::SessionMissing;
    if (native) return false;
    // These files predate session.bin. Do not confuse a nearby key name in malformed
    // JSON with a credential (the old quote-scanner could accept a null or a number).
    for (const char* candidate : {"/weread_session.json", static_cast<const char*>(kJsonSessionPath)}) {
      if (!bobo::storage::exists(candidate)) continue;
      std::string json;
      JsonDocument doc;
      if (!bobo::storage::readFileToString("WR", candidate, kMaxSessionFileSize, json) || deserializeJson(doc, json)) continue;
      const auto field = [&](const char* key, auto& dest) {
        const JsonString s = doc[key].as<JsonString>();
        return !s.isNull() && s.size() && !memchr(s.c_str(), 0, s.size()) && setBounded(dest, s.c_str(), s.size());
      };
      session.clear();
      if (field("wr_vid", session.vid) && (field("wr_skey", session.skey) || field("accessToken", session.skey))) {
        if (!field("wr_rt", session.rt)) field("refreshToken", session.rt);
        saveSession(session);
        return true;
      }
      session.clear();
    }
    return false;
  }

  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("WR", sessionPath, file) || file.fileSize() == 0 ||
      file.fileSize() > kMaxSessionFileSize) {
    return false;
  }

  const size_t sz = file.fileSize();
  std::string encoded;
  encoded.resize(sz);
  const int bytesRead = file.read(reinterpret_cast<uint8_t*>(&encoded[0]), sz);
  file.close();
  if (bytesRead != static_cast<int>(sz)) {
    return false;
  }

  bool decodedOk = false;
  const std::string decoded = obfuscation::deobfuscateFromBase64(encoded.c_str(), &decodedOk);
  if (!decodedOk || decoded.compare(0, sizeof(kSessionMagic) - 1, kSessionMagic) != 0) {
    cache.failure = support::Event::SessionDecodeFailed;
    return false;
  }

  size_t start = sizeof(kSessionMagic) - 1;
  char* fields[] = {session.vid, session.skey, session.rt};
  const size_t capacities[] = {sizeof(session.vid), sizeof(session.skey), sizeof(session.rt)};
  for (size_t i = 0; i < 3; ++i) {
    const size_t end = decoded.find('\n', start);
    if (end == std::string::npos || end - start >= capacities[i] || memchr(decoded.data() + start, '\0', end - start)) {
      session.clear();
      return false;
    }
    memcpy(fields[i], decoded.data() + start, end - start);
    fields[i][end - start] = '\0';
    start = end + 1;
  }
  if (start != decoded.size() || !session.valid()) {
    session.clear();
    return false;
  }
  return true;
}

bool saveSession(const Session& session, bool native) {
  std::lock_guard<std::recursive_mutex> lock(sessionMutex);
  const char* sessionPath = native ? BOBO_SD_WEREAD_DIR "/native-session.bin" : kSessionPath;
  if (!session.valid() || !ensureRoot()) return false;
  // Bounded by Session's fixed fields (< 840 bytes). The shared obfuscator
  // requires std::string and this cold path writes only after cookie changes.
  std::string plain;
  plain.reserve(16 + strlen(session.vid) + strlen(session.skey) + strlen(session.rt));
  plain = kSessionMagic;
  plain += session.vid;
  plain += '\n';
  plain += session.skey;
  plain += '\n';
  plain += session.rt;
  plain += '\n';
  const String encoded = obfuscation::obfuscateToBase64(plain);
  const bool saved = bobo::storage::writeFile(sessionPath, encoded);
  if (!native) support::record(saved ? support::Event::SessionSaved : support::Event::SessionSaveFailed);
  if (saved && !native) {
    cachedWebSession = session;
    cachedWebValid.store(session.valid());
    webSessionKnown.store(true);
  }
  return saved;
}

bool clearSession() {
  std::lock_guard<std::recursive_mutex> lock(sessionMutex);
  volatile unsigned char* p = reinterpret_cast<volatile unsigned char*>(&cachedWebSession);
  for (size_t i = 0; i < sizeof(cachedWebSession); ++i) p[i] = 0;
  cachedWebValid.store(false);
  webSessionKnown.store(true);
  support::record(support::Event::SessionCleared);
  bobo::storage::remove(BOBO_SD_WEREAD_DIR "/profile.json");
  bobo::storage::remove(BOBO_SD_WEREAD_DIR "/stats_cache.json");
  const char* native = BOBO_SD_WEREAD_DIR "/native-session.bin";
  if (bobo::storage::exists(native)) bobo::storage::remove(native);
  if (!bobo::storage::exists(kSessionPath) || bobo::storage::remove(kSessionPath)) return true;
  LOG_ERR("WR", "Failed to remove session: %s", kSessionPath);
  return false;
}

bool clearShelf() {
  bool ok = true;
  for (const char* path : {kShelfPath, kShelfPartPath}) {
    if (bobo::storage::exists(path) && !bobo::storage::remove(path)) {
      LOG_ERR("WR", "Failed to remove shelf index: %s", path);
      ok = false;
    }
  }
  return ok;
}

bool clearCache() {
  if (!bobo::storage::exists(kRoot)) return true;

  bobo::storage::File root = bobo::storage::open(kRoot);
  if (!root || !root.isDirectory()) return false;

  bool ok = true;
  while (true) {
    char name[64] = {};
    bool isDirectory = false;
    {
      bobo::storage::File entry = root.openNextFile();
      if (!entry) break;
      const size_t length = entry.getName(name, sizeof(name));
      if (length == 0 || length >= sizeof(name) - 1) {
        LOG_ERR("WR", "Invalid cache entry name");
        ok = false;
        continue;
      }
      if (strcmp(name, "session.bin") == 0 || strcmp(name, "disclaimer.accepted") == 0) {
        continue;
      }
      isDirectory = entry.isDirectory();
    }

    char path[96];
    const int written = snprintf(path, sizeof(path), "%s/%s", kRoot, name);
    if (written <= 0 || static_cast<size_t>(written) >= sizeof(path)) {
      LOG_ERR("WR", "Cache entry path is too long");
      ok = false;
      continue;
    }
    const bool removed = isDirectory ? bobo::storage::removeDir(path) : bobo::storage::remove(path);
    if (!removed) {
      LOG_ERR("WR", "Failed to remove cache entry: %s", path);
      ok = false;
    }
  }
  return ok;
}

bool clearSyncState() {
  if (!bobo::storage::exists(kSyncStatePath) || bobo::storage::remove(kSyncStatePath)) return true;
  LOG_ERR("WR", "Failed to remove sync state: %s", kSyncStatePath);
  return false;
}

}  // namespace WeReadStore
