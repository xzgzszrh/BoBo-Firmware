#include "KOReaderEntry.h"

#include <bobo/log.h>
#include <memory>
#include <string>
#include <Memory.h>

#include "KOReaderSync.h"
#include "activities/kosync/KOReaderSettingsActivity.h"
#include "activities/kosync/KOReaderSyncNowActivity.h"

std::unique_ptr<Activity> makeKOReaderSettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput) {
  auto activity = makeUniqueNoThrow<KOReaderSettingsActivity>(renderer, mappedInput);
  if (!activity) LOG_ERR("KOS", "OOM: KOReader settings");
  return activity;
}

std::unique_ptr<Activity> makeKOReaderSyncNowActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                                      const std::string& bookPath) {
  auto activity = makeUniqueNoThrow<KOReaderSyncNowActivity>(renderer, mappedInput, bookPath);
  if (!activity) LOG_ERR("KOS", "OOM: KOReader sync screen");
  return activity;
}

bool koreaderSyncApplies(const std::string& bookPath) { return kosync::localBook(bookPath); }
