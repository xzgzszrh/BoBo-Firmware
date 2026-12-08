#pragma once

#include "PublicCatalog.h"

namespace media::catalog {
// Worker-only. Local reads express interest in later check-in windows; they never start a request.
bool loadLocal(JsonDocument& published);
void refreshInWindow(Fetch fetch);
// Fence new card operations and wait for any current card operation, NOT network I/O. Reset on reboot.
void stopCardUse();
}  // namespace media::catalog
