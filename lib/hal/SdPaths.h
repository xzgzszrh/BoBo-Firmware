#pragma once

#include <functional>
#include <string>

// SD-card locations the firmware owns, in one place: a folder or file moves by
// a change here only. Code takes its paths from here.
//
// The macros exist for string-literal concatenation (BOBO_SD_DATA_DIR "/apps",
// char arrays, std::string_view constants); prefer the constants elsewhere.
#define BOBO_SD_DATA_DIR "/.bobo"
// The data folder before BoBo OS took its own name (upstream CrossPoint's).
// Only the first start of this firmware reads it: util/DataDirMigration.h
// renames it to BOBO_SD_DATA_DIR. 恢复出厂状态 deletes it too.
#define BOBO_SD_LEGACY_DATA_DIR "/.crosspoint"
#define BOBO_SD_WEREAD_DIR BOBO_SD_DATA_DIR "/weread"
#define BOBO_SD_LIBRARY_DIR BOBO_SD_DATA_DIR "/library"
#define BOBO_SD_POSTER_DIR BOBO_SD_DATA_DIR "/poster"
#define BOBO_SD_FONTS_HIDDEN "/.fonts"
#define BOBO_SD_FONTS_VISIBLE "/fonts"

namespace sdpaths {

// Settings, stores and caches.
inline constexpr const char* kDataDir = BOBO_SD_DATA_DIR;
inline constexpr const char* kLegacyDataDir = BOBO_SD_LEGACY_DATA_DIR;

// The PersistableStore JSON files and other single files in the data folder.
inline constexpr const char* kSettingsFile = BOBO_SD_DATA_DIR "/settings.json";
inline constexpr const char* kStateFile = BOBO_SD_DATA_DIR "/state.json";
inline constexpr const char* kRecentBooksFile = BOBO_SD_DATA_DIR "/recent.json";
// API 8: the permissions the user switched off per app, and the reading engine per book format.
inline constexpr const char* kAppPermsFile = BOBO_SD_DATA_DIR "/app-perms.json";
inline constexpr const char* kReaderEnginesFile = BOBO_SD_DATA_DIR "/reader-engines.json";
inline constexpr const char* kWifiFile = BOBO_SD_DATA_DIR "/wifi.json";
inline constexpr const char* kKoreaderFile = BOBO_SD_DATA_DIR "/koreader.json";
inline constexpr const char* kKosyncLastFile = BOBO_SD_DATA_DIR "/kosync-last.bin";
inline constexpr const char* kBluetoothFile = BOBO_SD_DATA_DIR "/bluetooth.json";
inline constexpr const char* kRecentAppsFile = BOBO_SD_DATA_DIR "/recent_apps.json";
inline constexpr const char* kPomodoroFile = BOBO_SD_DATA_DIR "/pomodoro.json";
inline constexpr const char* kWeatherFile = BOBO_SD_DATA_DIR "/weather.json";
// 主题与设置's three 自定义 slots and the light / night mode a theme took over (ReaderThemeStore).
inline constexpr const char* kReaderThemesFile = BOBO_SD_DATA_DIR "/reader-themes.json";
inline constexpr const char* kPublicMediaSlots[] = {BOBO_SD_DATA_DIR "/media0.cat", BOBO_SD_DATA_DIR "/media1.cat",
                                                  BOBO_SD_DATA_DIR "/media2.cat"};
inline constexpr const char* kPublicMediaTemp = BOBO_SD_DATA_DIR "/media.cat.tmp";
// The lock screen's frame kept for a Quick Resume wake (main.cpp).
inline constexpr const char* kSleepFrameFile = BOBO_SD_DATA_DIR "/sleep_frame.bin";

// Reading. A book's reader cache (layout, progress.bin, cover and thumbnails)
// is kEpubCachePrefix + std::hash of the book's path: epubCacheDir().
inline constexpr const char* kEpubCachePrefix = BOBO_SD_DATA_DIR "/epub_";
// Cover thumbnails of older builds, keyed like the cache folders (thumb_<hash>.bmp).
inline constexpr const char* kThumbPrefix = BOBO_SD_DATA_DIR "/thumb_";
// One JSON file per book (util/BookmarkUtil.h); the trailing slash is part of it.
inline constexpr const char* kBookmarksDir = BOBO_SD_DATA_DIR "/bookmarks/";
// BoBo阅读: the library index, its status store and the shelf covers.
inline constexpr const char* kLibraryDir = BOBO_SD_LIBRARY_DIR;
inline constexpr const char* kLibraryCoversDir = BOBO_SD_LIBRARY_DIR "/covers";
// 微信读书: session, shelf, downloaded books (<id>/reader.bobo) and caches.
inline constexpr const char* kWeReadDir = BOBO_SD_WEREAD_DIR;
// BoBo account avatar, independent of any installed reading app.
inline constexpr const char* kAvatarDir = BOBO_SD_DATA_DIR "/bobo-avatar";
// Cover thumbnails being built (WeReadBackground), moved into place when done.
inline constexpr const char* kThumbnailWorkDir = BOBO_SD_DATA_DIR "/thumbnail-work";

// Font families: one folder each under either root. The hidden root is
// preferred for new installs; a PC user may find the visible one easier.
inline constexpr const char* kFontsHidden = BOBO_SD_FONTS_HIDDEN;
inline constexpr const char* kFontsVisible = BOBO_SD_FONTS_VISIBLE;

// The cloud font manifest while it is parsed (removed right after).
inline constexpr const char* kFontManifestTmp = "/fonts_manifest.tmp";

// Installed apps, one folder per app id (apps::appDir).
inline constexpr const char* kAppsDir = BOBO_SD_DATA_DIR "/apps";
// App folders copied here by hand (USB drive, web file manager) are installed
// by the next launcher scan.
inline constexpr const char* kSideloadDir = "/apps";
// 应用商店 › 导入: store packages (bobo pack zips) and unpacked app folders
// copied here by hand or uploaded on the device web page (/apps) wait to be
// checked and installed by the user (apps/AppImport.h). Nothing in it is
// installed without a tap on the device.
inline constexpr const char* kAppImportDir = "/apps-import";
// Marker in an installed app's folder: the app came from 导入, a side-load or
// the dev protocol, not from the store. One word: import, sideload or dev. A
// store install or update replaces the folder, and the marker with it.
inline constexpr const char* kAppSourceFile = ".source";
// The store's catalog cache and the icons of apps not installed yet.
inline constexpr const char* kStoreDir = BOBO_SD_DATA_DIR "/store";
inline constexpr const char* kStoreIconsDir = BOBO_SD_DATA_DIR "/store/icons";
// The dev protocol's scratch area (src/debug/DevProtocol.h, Developer Mode):
// uploaded app packages wait here for app.install.
inline constexpr const char* kDevDir = BOBO_SD_DATA_DIR "/dev";
// 阅读统计: one file per BoBo account on this device (src/reading/ReadingStats.h).
inline constexpr const char* kStatsDir = BOBO_SD_DATA_DIR "/stats";
// Pet growth: guest or canonical owner UUID, never the S2 transport directory.
inline constexpr const char* kPetDir = BOBO_SD_DATA_DIR "/pet";
// Per-owner journal, cursors and replicas; never exposed by file transfer services.
inline constexpr const char* kSyncDir = BOBO_SD_DATA_DIR "/sync";
// 闪念胶囊 recordings waiting for upload, and the ones the cloud refused.
inline constexpr const char* kCapsulesDir = BOBO_SD_DATA_DIR "/capsules";
inline constexpr const char* kCapsulesFailedDir = BOBO_SD_DATA_DIR "/capsules/failed";
// The planner's last good responses, one JSON file each.
inline constexpr const char* kPlannerDir = BOBO_SD_DATA_DIR "/planner";
// 画报: one folder per poster plus state.json (poster/PosterStore.h).
inline constexpr const char* kPosterDir = BOBO_SD_POSTER_DIR;

// Camera: its log, the picture CAM:FAKE serves, the capsule photo under review.
inline constexpr const char* kCameraLog = BOBO_SD_DATA_DIR "/camera.log";
inline constexpr const char* kCameraTestJpeg = BOBO_SD_DATA_DIR "/camera-test.jpg";
inline constexpr const char* kCameraShotJpg = BOBO_SD_DATA_DIR "/camera-shot.jpg";
inline constexpr const char* kCameraShotBmp = BOBO_SD_DATA_DIR "/camera-shot.bmp";
// CMD:EPD_STRESS's scratch file (removed when the command ends).
inline constexpr const char* kEpdStressFile = BOBO_SD_DATA_DIR "/epd-stress.bin";

// The move from the legacy folder (util/DataDirMigration.h). The marker is
// written before the rename and removed when every step after it is done; a
// start that finds it finishes the move. Removed apps wait in kAppsRemovedDir
// until they are deleted; kAppsReinstallFile lists them for the notice
// (activities/apps/AppsReinstallNoticeActivity.h) until it is dismissed.
inline constexpr const char* kMigrationMarker = BOBO_SD_DATA_DIR "/.migrating";
inline constexpr const char* kLegacyMigrationMarker = BOBO_SD_LEGACY_DATA_DIR "/.migrating";
inline constexpr const char* kAppsRemovedDir = BOBO_SD_DATA_DIR "/apps-removed";
inline constexpr const char* kAppsReinstallFile = BOBO_SD_DATA_DIR "/apps-reinstall.txt";

// The last panic (HalSystem::checkPanic): text for people, JSON for tools
// (dev protocol crash.get, app-sdk/tools/bobo.py crash).
inline constexpr const char* kCrashReport = "/crash_report.txt";
inline constexpr const char* kCrashReportJson = "/crash_report.json";

// The reader cache folder of the book at `bookPath` (Epub's naming).
inline std::string epubCacheDir(const std::string& bookPath) {
  return kEpubCachePrefix + std::to_string(std::hash<std::string>{}(bookPath));
}

}  // namespace sdpaths
