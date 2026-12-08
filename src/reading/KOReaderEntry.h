#pragma once

#include <memory>
#include <string>

class Activity;
class GfxRenderer;
class MappedInputManager;

// Entry points into KOReader progress sync for the local-reading screens
// (BoBo阅读 settings tab, book details, the reader's 更多).

// KOReader 同步 settings: server, account, 登录/注册, 自动同步, 冲突时,
// 文档匹配方式, 设备名, 上次同步. Null on OOM.
std::unique_ptr<Activity> makeKOReaderSettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

// 同步进度 for one local book: this device against the cloud, then
// 上传本机进度 / 用云端进度 / 取消. Brings Wi-Fi up itself and offers 去设置
// without an account. When the cloud position is taken it finishes with a
// ProgressChangeResult (spineIndex, visibleTextOffset when known, percentage)
// and the book's progress.bin already holds it, so a closed book opens there;
// otherwise it finishes cancelled. Null on OOM.
std::unique_ptr<Activity> makeKOReaderSyncNowActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                                      const std::string& bookPath);

// Whether 同步进度 applies to the book: EPUB / TXT / MD on the card, not a
// 微信读书 book. (The account may still be missing; the screen handles that.)
bool koreaderSyncApplies(const std::string& bookPath);
