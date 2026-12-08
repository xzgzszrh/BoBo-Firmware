#pragma once

#include <cstdint>

class GfxRenderer;

// 设置 › 系统 › 恢复出厂状态 and 格式化 SD 卡. Both run at the next start, before
// anything has a file open (main.cpp setup(), right after the card is mounted).
// The request is a flag in NVS that only the finished job clears: a power cut
// during either has the next start do it again.
//  - Reset: deletes what the firmware keeps on the card (/.bobo, and an old /.crosspoint: settings,
//    Wi-Fi, reading progress and bookmarks, caches, app data; WeRead downloads;
//    fonts from the font library) and forgets the BoBo account and the first-run
//    guide (NVS), so the next start opens the guide. The user's own files stay:
//    books, 瞬间, screenshots, sleep images, fonts copied in (/fonts).
//  - Format: a quick format of the whole card (FAT32 up to 32 GB, exFAT above);
//    the account stays bound. A card of another size than the one it was asked
//    for (swapped meanwhile) is left alone.
namespace factory {

enum class Job : uint8_t { None = 0, Reset = 1, Format = 2 };

// Puts 正在恢复出厂状态… / 正在格式化 SD 卡… on the panel, records the job and
// restarts. Main loop (the settings page); never returns.
[[noreturn]] void showAndRestart(GfxRenderer& renderer, Job job);
// setup(), right after Storage.begin(): runs a pending job.
void runPending();
// FACTORY:STATE: the pending job, if any, and the card's size. FACTORY:TREE (tests):
// builds /factory-test (nested folders, more files than one batch, long CJK names)
// and deletes it the way the reset deletes its paths.
void serialCommand(const char* arg);

}  // namespace factory
