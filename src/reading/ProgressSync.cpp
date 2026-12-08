#include "ProgressSync.h"
#include "apps/WeReadInstall.h"
#include "reading/WeReadBookPath.h"

#include <bobo/log.h>
#include <memory>
#include <string>
#include <Memory.h>
#include <WeReadStore.h>

#include "KOReaderProgressSync.h"
#include "KOReaderSync.h"
#include "activities/weread/WeReadProgressSync.h"

namespace reading {

std::unique_ptr<ProgressSync> ProgressSync::forBook(const std::string& path) {
  char bookId[64] = {};
  if (weread::installed() && reading::isWeReadBookPath(path) && WeReadStore::findBookIdForPath(path, bookId, sizeof(bookId))) {
    auto sync = makeUniqueNoThrow<WeReadProgressSync>(bookId);
    if (!sync) LOG_ERR("RDSYNC", "OOM: progress sync");
    return sync;
  }
  // Local books: KOReader sync, once an account is set and 自动同步 is on.
  if (kosync::autoSyncEnabled() && kosync::localBook(path)) {
    auto sync = makeUniqueNoThrow<KOReaderProgressSync>();
    if (!sync) LOG_ERR("RDSYNC", "OOM: KOReader progress sync");
    return sync;
  }
  return nullptr;
}

}  // namespace reading
