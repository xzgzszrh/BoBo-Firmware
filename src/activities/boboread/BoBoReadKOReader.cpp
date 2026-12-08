#include "BoBoReadKOReader.h"

#include <I18n.h>

#include <cstdio>

#include "BoBoReadUi.h"

#if __has_include("reading/KOReaderEntry.h")
#include <KOReaderCredentialStore.h>

#include "reading/KOReaderEntry.h"
#include "reading/KOReaderSync.h"
#define BOBOREAD_HAS_KOREADER 1
#else
// Firmware without KOReader sync: the KOReader 同步 row and the detail page's
// 同步进度 report the feature as missing.
#define BOBOREAD_HAS_KOREADER 0
#endif

namespace boboread {

bool koreaderAvailable() { return BOBOREAD_HAS_KOREADER != 0; }

bool koreaderApplies(const std::string& bookPath) {
#if BOBOREAD_HAS_KOREADER
  return koreaderSyncApplies(bookPath);
#else
  (void)bookPath;
  return false;
#endif
}

std::unique_ptr<Activity> koreaderSettings(GfxRenderer& renderer, MappedInputManager& input) {
#if BOBOREAD_HAS_KOREADER
  return makeKOReaderSettingsActivity(renderer, input);
#else
  (void)renderer;
  (void)input;
  return nullptr;
#endif
}

std::unique_ptr<Activity> koreaderSyncNow(GfxRenderer& renderer, MappedInputManager& input,
                                          const std::string& bookPath) {
#if BOBOREAD_HAS_KOREADER
  return makeKOReaderSyncNowActivity(renderer, input, bookPath);
#else
  (void)renderer;
  (void)input;
  (void)bookPath;
  return nullptr;
#endif
}

std::string koreaderStatus() {
#if BOBOREAD_HAS_KOREADER
  KOREADER_STORE.ensureLoaded();
  if (!KOREADER_STORE.hasCredentials()) return tr(STR_BOBOREAD_KO_SIGNED_OUT);
  char line[160];
  snprintf(line, sizeof(line), tr(STR_BOBOREAD_KO_SIGNED_IN_FMT), KOREADER_STORE.getUsername().c_str());
  const kosync::LastSync last = kosync::lastSync();
  const bool progress =
      last.kind == kosync::Kind::Pull || last.kind == kosync::Kind::Push || last.kind == kosync::Kind::Compare;
  char when[24];
  if (progress && formatWhen(last.at, when, sizeof(when))) {
    char full[200];
    snprintf(full, sizeof(full), tr(STR_BOBOREAD_KO_LAST_SYNC_FMT), line, when);
    return full;
  }
  return line;
#else
  return tr(STR_BOBOREAD_KO_UNAVAILABLE);
#endif
}

}  // namespace boboread
