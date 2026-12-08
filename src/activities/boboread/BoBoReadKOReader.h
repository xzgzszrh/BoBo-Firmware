#pragma once

#include <memory>
#include <string>

#include "activities/Activity.h"

// BoBo阅读's link to KOReader sync (reading/KOReaderEntry.h). This file is the
// only place that depends on it: without the header the rows say the feature
// is missing and the factories return nullptr.
namespace boboread {

bool koreaderAvailable();
// 同步进度 applies to the book (a local EPUB / TXT / MD, not a 微信读书 book).
bool koreaderApplies(const std::string& bookPath);
// KOReader 同步's settings and sign-in screen.
std::unique_ptr<Activity> koreaderSettings(GfxRenderer& renderer, MappedInputManager& input);
// Syncs one book's position now.
std::unique_ptr<Activity> koreaderSyncNow(GfxRenderer& renderer, MappedInputManager& input,
                                          const std::string& bookPath);
// "未登录", "已登录 · name" or "已登录 · name · 上次同步 11-05 21:30" (main task).
std::string koreaderStatus();

}  // namespace boboread
