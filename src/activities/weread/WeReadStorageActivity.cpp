#include "WeReadStorageActivity.h"

#include "apps/WeReadInstall.h"
#include "reading/WeReadBookPath.h"

#include <GfxRenderer.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <Logging.h>
#include <SdPaths.h>
#include <bobo/net_wifi.h>

#include <cstdio>
#include <cstring>

#include "CrossPointSettings.h"
#include <bobo/net.h>
#include "RecentBooksStore.h"
#include "WeReadShelfActivity.h"
#include "WifiCredentialStore.h"
#include "components/UITheme.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include <bobo/time.h>
namespace {
// Statistics card, status strip and action rows; render() and the tap handler
// share this geometry.
constexpr int kCardInset = ui::pick(20, 24);
constexpr int kCardHeight = ui::pick(108, 136);
constexpr int kStatusHeight = ui::pick(28, 36);
constexpr int kRowHeight = ui::pick(70, 88);
constexpr int kRowGap = ui::pick(4, 6);

struct StorageLayout {
  int cardTop, statusY, listY;
};
StorageLayout storageLayout() {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int cardTop = metrics.topPadding + metrics.headerHeight + ui::pick(12, 14);
  const int statusY = cardTop + kCardHeight + ui::pick(10, 12);
  return {cardTop, statusY, statusY + kStatusHeight + ui::pick(8, 10)};
}

bool isEpubDir(const char* name) { return strncmp(name, "epub_", 5) == 0; }

// Bytes under `path`; WeRead chapter text sits two levels deep (text/0000/*.bwc).
uint64_t directoryBytes(const std::string& path, const int depth = 2) {
  uint64_t bytes = 0;
  auto dir = bobo::storage::open(path.c_str());
  if (!dir || !dir.isDirectory()) return 0;
  char name[128];
  for (auto file = dir.openNextFile(); file; file = dir.openNextFile()) {
    file.getName(name, sizeof(name));
    if (!file.isDirectory())
      bytes += file.fileSize();
    else if (depth > 0)
      bytes += directoryBytes(path + "/" + name, depth - 1);
    file.close();
  }
  dir.close();
  return bytes;
}

void removeBookRecordsAndCache(const std::string& bookPath) {
  // 1. Remove from Recent Books
  RECENT_BOOKS.removeByPath(bookPath);

  // 2. Remove layout cache, section indices, and progress.bin in /.bobo/epub_<hash>
  const std::string cachePath = sdpaths::epubCacheDir(bookPath);
  bobo::storage::removeDir(cachePath.c_str());

  // 3. Remove thumbnail
  const std::string thumbBmp = sdpaths::kThumbPrefix + std::to_string(std::hash<std::string>{}(bookPath)) + ".bmp";
  bobo::storage::remove(thumbBmp.c_str());
}
}  // namespace

WeReadStorageActivity::WeReadStorageActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("WeReadStorage", renderer, mappedInput), runner_(renderer) {}

void WeReadStorageActivity::onEnter() {
  Activity::onEnter();
  statusMessage_.clear();
  scanStorage();
  requestUpdate();
}

void WeReadStorageActivity::onExit() {
  shelfIndex_.close();
  if (runner_.busy()) {
    runner_.cancel();
    runner_.reset();
  }
  Activity::onExit();
}

int WeReadStorageActivity::actionCount() {
  return weread::installed() ? static_cast<int>(Action::Count) : 3;
}

WeReadStorageActivity::Action WeReadStorageActivity::actionAt(int row) {
  if (row < 0 || row >= actionCount()) return Action::Count;
  // The local page keeps Layout, Covers, Reset; only the middle two rows are remote.
  return !weread::installed() && row == 2 ? Action::ResetLocalProgress : static_cast<Action>(row);
}

void WeReadStorageActivity::scanStorage() {
  downloadedCount_ = 0;
  downloadedBytes_ = 0;
  layoutCacheBytes_ = 0;
  coverCacheBytes_ = 0;

  // 1. Scan /WeRead for downloaded books
  if (weread::installed() && bobo::storage::exists("/WeRead")) {
    auto dir = bobo::storage::open("/WeRead");
    if (dir && dir.isDirectory()) {
      char name[128];
      for (auto file = dir.openNextFile(); file; file = dir.openNextFile()) {
        file.getName(name, sizeof(name));
        const size_t len = strlen(name);
        if (!file.isDirectory() && len > 5 && strcmp(name + len - 5, ".epub") == 0 &&
            reading::ownedLegacyWeReadBook(std::string("/WeRead/") + name)) {
          downloadedCount_++;
          downloadedBytes_ += file.fileSize();
        }
        file.close();
      }
      dir.close();
    }
  }

  // 2. Scan /.bobo for layout and cover cache
  if (bobo::storage::exists(sdpaths::kDataDir)) {
    auto root = bobo::storage::open(sdpaths::kDataDir);
    if (root && root.isDirectory()) {
      char name[128];
      for (auto file = root.openNextFile(); file; file = root.openNextFile()) {
        file.getName(name, sizeof(name));
        if (file.isDirectory() && isEpubDir(name)) {
          // Layout cache directory
          const std::string epubDirPath = std::string(BOBO_SD_DATA_DIR "/") + name;
          auto subDir = bobo::storage::open(epubDirPath.c_str());
          if (subDir && subDir.isDirectory()) {
            char subName[128];
            for (auto sf = subDir.openNextFile(); sf; sf = subDir.openNextFile()) {
              sf.getName(subName, sizeof(subName));
              layoutCacheBytes_ += sf.fileSize();
              if (sf.isDirectory()) {
                const std::string secDirPath = epubDirPath + "/" + subName;
                auto secDir = bobo::storage::open(secDirPath.c_str());
                if (secDir && secDir.isDirectory()) {
                  for (auto secf = secDir.openNextFile(); secf; secf = secDir.openNextFile()) {
                    layoutCacheBytes_ += secf.fileSize();
                    secf.close();
                  }
                  secDir.close();
                }
              }
              sf.close();
            }
            subDir.close();
          }
        } else if (strncmp(name, "thumb_", 6) == 0) {
          coverCacheBytes_ += file.fileSize();
        }
        file.close();
      }
      root.close();
    }
  }

  // 3. Scan /.bobo/weread for cover thumbnails and whole-book downloads.
  // Downloads are packaged privately as <bookDir>/reader.bobo plus chapter
  // text, and count once complete.bin marks every chapter present.
  if (weread::installed() && bobo::storage::exists(sdpaths::kWeReadDir)) {
    auto wrDir = bobo::storage::open(sdpaths::kWeReadDir);
    if (wrDir && wrDir.isDirectory()) {
      char name[128];
      for (auto file = wrDir.openNextFile(); file; file = wrDir.openNextFile()) {
        file.getName(name, sizeof(name));
        if (file.isDirectory()) {
          const std::string bookDirPath = std::string(BOBO_SD_WEREAD_DIR "/") + name;
          auto subDir = bobo::storage::open(bookDirPath.c_str());
          if (subDir && subDir.isDirectory()) {
            char subName[128];
            bool complete = false, packaged = false;
            uint64_t bookBytes = 0;
            for (auto sf = subDir.openNextFile(); sf; sf = subDir.openNextFile()) {
              sf.getName(subName, sizeof(subName));
              if (strstr(subName, "cover") != nullptr || strstr(subName, ".bmp") != nullptr) {
                coverCacheBytes_ += sf.fileSize();
              } else if (strcmp(subName, "complete.bin") == 0) {
                complete = true;
              } else if (strcmp(subName, "reader.bobo") == 0) {
                packaged = true;
                bookBytes += sf.fileSize();
              }
              sf.close();
            }
            subDir.close();
            if (complete && packaged) {
              downloadedCount_++;
              downloadedBytes_ += bookBytes + directoryBytes(bookDirPath + "/text");
            }
          }
        }
        file.close();
      }
      wrDir.close();
    }
  }
}

void WeReadStorageActivity::clearLayoutCache() {
  LOG_INF("WRST", "Clearing layout section caches...");
  if (bobo::storage::exists(sdpaths::kDataDir)) {
    auto root = bobo::storage::open(sdpaths::kDataDir);
    if (root && root.isDirectory()) {
      char name[128];
      for (auto file = root.openNextFile(); file; file = root.openNextFile()) {
        file.getName(name, sizeof(name));
        if (file.isDirectory() && isEpubDir(name)) {
          const std::string sectionsPath = std::string(BOBO_SD_DATA_DIR "/") + name + "/sections";
          file.close();
          bobo::storage::removeDir(sectionsPath.c_str());
        } else {
          file.close();
        }
      }
      root.close();
    }
  }
  statusMessage_ = "已清空排版与分节缓存 (保留图书索引加速开书)";
  scanStorage();
  requestUpdate();
}

void WeReadStorageActivity::clearCoverCache() {
  LOG_INF("WRST", "Clearing cover thumbnail caches...");
  if (bobo::storage::exists(sdpaths::kDataDir)) {
    auto root = bobo::storage::open(sdpaths::kDataDir);
    if (root && root.isDirectory()) {
      char name[128];
      for (auto file = root.openNextFile(); file; file = root.openNextFile()) {
        file.getName(name, sizeof(name));
        if (strncmp(name, "thumb_", 6) == 0) {
          const std::string fullPath = std::string(BOBO_SD_DATA_DIR "/") + name;
          file.close();
          bobo::storage::remove(fullPath.c_str());
        } else {
          file.close();
        }
      }
      root.close();
    }
  }

  if (weread::installed() && bobo::storage::exists(sdpaths::kWeReadDir)) {
    auto wrDir = bobo::storage::open(sdpaths::kWeReadDir);
    if (wrDir && wrDir.isDirectory()) {
      char name[128];
      for (auto file = wrDir.openNextFile(); file; file = wrDir.openNextFile()) {
        file.getName(name, sizeof(name));
        if (file.isDirectory()) {
          const std::string coverFile = std::string(BOBO_SD_WEREAD_DIR "/") + name + "/cover.bmp";
          if (bobo::storage::exists(coverFile.c_str())) {
            bobo::storage::remove(coverFile.c_str());
          }
        }
        file.close();
      }
      wrDir.close();
    }
  }

  statusMessage_ = "已清空封面缩略图缓存";
  scanStorage();
  requestUpdate();
}

void WeReadStorageActivity::deleteWeReadBooks() {
  if (!weread::installed()) return;
  LOG_INF("WRST", "Deleting WeChat downloaded books...");
  if (bobo::storage::exists("/WeRead")) {
    auto dir = bobo::storage::open("/WeRead");
    if (dir && dir.isDirectory()) {
      char name[128];
      std::vector<std::string> epubsToDelete;
      for (auto file = dir.openNextFile(); file; file = dir.openNextFile()) {
        file.getName(name, sizeof(name));
        const size_t len = strlen(name);
        if (!file.isDirectory() && len > 5 && strcmp(name + len - 5, ".epub") == 0 &&
            reading::ownedLegacyWeReadBook(std::string("/WeRead/") + name)) {
          epubsToDelete.push_back(std::string("/WeRead/") + name);
        }
        file.close();
      }
      dir.close();

      for (const auto& path : epubsToDelete) {
        bobo::storage::remove(path.c_str());
        removeBookRecordsAndCache(path);
      }
    }
  }

  // Private downloads: drop the packaged book, its chapter text, the
  // completion marker and the layout built from them. Shelf metadata, covers,
  // recent entries and local progress stay; reading again streams the book.
  if (weread::installed() && bobo::storage::exists(sdpaths::kWeReadDir)) {
    std::vector<std::string> bookDirs;
    auto wrDir = bobo::storage::open(sdpaths::kWeReadDir);
    if (wrDir && wrDir.isDirectory()) {
      char name[128];
      for (auto file = wrDir.openNextFile(); file; file = wrDir.openNextFile()) {
        file.getName(name, sizeof(name));
        if (file.isDirectory()) bookDirs.push_back(std::string(BOBO_SD_WEREAD_DIR "/") + name);
        file.close();
      }
      wrDir.close();
    }
    for (const auto& bookDir : bookDirs) {
      const std::string readerPath = bookDir + "/reader.bobo";
      if (!bobo::storage::exists(readerPath.c_str())) continue;
      bobo::storage::remove((bookDir + "/complete.bin").c_str());
      bobo::storage::removeDir((bookDir + "/text").c_str());
      bobo::storage::remove(readerPath.c_str());
      const std::string cache = sdpaths::epubCacheDir(readerPath);
      bobo::storage::removeDir((cache + "/sections").c_str());
      bobo::storage::removeDir((cache + "/html").c_str());
      bobo::storage::remove((cache + "/book.bin").c_str());
    }
    WeReadShelfActivity::markDirty();
  }

  // Clear downloaded chapter files in /weread/books/*/chapters
  if (bobo::storage::exists("/weread/books")) {
    auto bDir = bobo::storage::open("/weread/books");
    if (bDir && bDir.isDirectory()) {
      char bName[128];
      for (auto bf = bDir.openNextFile(); bf; bf = bDir.openNextFile()) {
        bf.getName(bName, sizeof(bName));
        if (bf.isDirectory() && WeReadStore::isBookOnShelf(bName)) {
          const std::string chapDir = std::string("/weread/books/") + bName + "/chapters";
          if (bobo::storage::exists(chapDir.c_str())) {
            bobo::storage::removeDir(chapDir.c_str());
            bobo::storage::mkdir(chapDir.c_str());
          }
        }
        bf.close();
      }
      bDir.close();
    }
  }

  RECENT_BOOKS.saveToFile();
  statusMessage_ = tr(STR_WRX_CLEARED_DOWNLOADS);
  scanStorage();
  requestUpdate();
}

void WeReadStorageActivity::resetLocalProgress() {
  LOG_INF("WRST", "Resetting local reading progress...");
  if (bobo::storage::exists(sdpaths::kDataDir)) {
    auto root = bobo::storage::open(sdpaths::kDataDir);
    if (root && root.isDirectory()) {
      char name[128];
      for (auto file = root.openNextFile(); file; file = root.openNextFile()) {
        file.getName(name, sizeof(name));
        if (file.isDirectory() && isEpubDir(name)) {
          const std::string progFile = std::string(BOBO_SD_DATA_DIR "/") + name + "/progress.bin";
          if (bobo::storage::exists(progFile.c_str())) {
            bobo::storage::remove(progFile.c_str());
          }
        }
        file.close();
      }
      root.close();
    }
  }
  statusMessage_ = tr(STR_WRX_RESET_DONE);
  scanStorage();
  requestUpdate();
}

void WeReadStorageActivity::startProgressSync() {
  if (!weread::installed() || isBusy_) return;
  statusMessage_ = tr(STR_WRX_SYNC_CONNECTING);
  requestUpdate();

  if (bobo::net::online()) {
    isBusy_ = true;
    runner_.start(WeReadJobRunner::Job::SyncShelf);
    return;
  }

  WIFI_STORE.loadFromFile();
  if (WIFI_STORE.getCredentialCount() > 0) {
    waitingForWifi_ = true;
    wifiConnectStartTime_ = bobo::time::millis();
    bobo::net::prepare(renderer);
    auto cred = WIFI_STORE.findCredential(WIFI_STORE.getLastConnectedSsid());
    if (!cred) cred = WIFI_STORE.getCredentialAt(0);
    connectingSsid_ = cred ? cred->ssid : "";
    bobo::net::request();
  } else {
    statusMessage_ = tr(STR_WRX_NO_WIFI_CONFIGURED);
    requestUpdate();
  }
}

void WeReadStorageActivity::executeAction(Action action) {
  switch (action) {
    case Action::ClearLayoutCache:
      clearLayoutCache();
      break;
    case Action::ClearCoverCache:
      clearCoverCache();
      break;
    case Action::DeleteWeReadBooks:
      deleteWeReadBooks();
      break;
    case Action::SyncProgress:
      startProgressSync();
      break;
    case Action::ResetLocalProgress:
      resetLocalProgress();
      break;
    default:
      break;
  }
}

void WeReadStorageActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (runner_.busy()) {
      runner_.cancel();
      runner_.reset();
      isBusy_ = false;
      waitingForWifi_ = false;
      statusMessage_ = tr(STR_WRX_ACTION_CANCELLED);
      requestUpdate();
      return;
    }
    finish();
    return;
  }

  if (!weread::installed() && (isBusy_ || waitingForWifi_)) {
    runner_.cancel();
    runner_.reset();
    isBusy_ = waitingForWifi_ = false;
    statusMessage_.clear();
    requestUpdate();
  }
  if (selectedIndex_ >= actionCount()) selectedIndex_ = 0;

  // Handle Wi-Fi connecting for progress sync
  if (waitingForWifi_) {
    if (bobo::net::online()) {
      waitingForWifi_ = false;
      isBusy_ = true;
      WIFI_STORE.setLastConnectedSsid(connectingSsid_);
      statusMessage_ = tr(STR_WRX_SYNCING_CLOUD);
      requestUpdate();
      runner_.start(WeReadJobRunner::Job::SyncShelf);
    } else if (bobo::time::millis() - wifiConnectStartTime_ > 15000) {
      waitingForWifi_ = false;
      statusMessage_ = tr(STR_WRX_WIFI_TIMEOUT);
      requestUpdate();
    }
    return;
  }

  // Handle runner events
  if (isBusy_ && runner_.poll()) {
    switch (runner_.state()) {
      case WeReadJobRunner::State::Succeeded:
        isBusy_ = false;
        runner_.reset();
        // shelf.bin was rewritten; the Shelf tab's cached list must not outlive it.
        WeReadShelfActivity::markDirty();
        statusMessage_ = tr(STR_WRX_SYNC_OK);
        scanStorage();
        requestUpdate();
        break;
      case WeReadJobRunner::State::Failed:
        isBusy_ = false;
        runner_.reset();
        statusMessage_ = tr(STR_WRX_SYNC_FAILED);
        requestUpdate();
        break;
      case WeReadJobRunner::State::Cancelled:
        isBusy_ = false;
        runner_.reset();
        statusMessage_ = tr(STR_WRX_SYNC_CANCELLED);
        requestUpdate();
        break;
      default:
        break;
    }
  }

  int tx = 0, ty = 0;
  if (mappedInput.wasScreenTapped(tx, ty)) {
    // Header back button
    if (ty < ui::pick(50, 62) && tx < ui::pick(80, 100)) {
      finish();
      return;
    }

    const auto layout = storageLayout();
    for (int i = 0; i < actionCount(); ++i) {
      const int ry = layout.listY + i * kRowHeight;
      if (tx >= kCardInset && tx < renderer.getScreenWidth() - kCardInset && ty >= ry && ty < ry + kRowHeight) {
        selectedIndex_ = i;
        executeAction(actionAt(i));
        return;
      }
    }
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    executeAction(actionAt(selectedIndex_));
    return;
  }

  buttonNavigator_.onNext([this] {
    selectedIndex_ = (selectedIndex_ + 1) % actionCount();
    requestUpdate();
  });
  buttonNavigator_.onPrevious([this] {
    selectedIndex_ = (selectedIndex_ - 1 + actionCount()) % actionCount();
    requestUpdate();
  });
}

void WeReadStorageActivity::render(RenderLock&&) {
  const int w = renderer.getScreenWidth();
  const auto& metrics = UITheme::getInstance().getMetrics();

  renderer.clearScreen();

  // Header
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, w, metrics.headerHeight}, tr(STR_WRX_STORAGE_TITLE), nullptr, true);

  const auto layout = storageLayout();
  const int cardTop = layout.cardTop;

  // 1. Storage Statistics Card
  const int cardX = kCardInset;
  const int cardW = w - kCardInset * 2;
  renderer.drawRect(cardX, cardTop, cardW, kCardHeight, ui::pick(1, 2), true);

  // Line 1: Downloaded books
  if (weread::installed()) {
    char buf1[96];
    snprintf(buf1, sizeof(buf1), tr(STR_WRX_DOWNLOADED_FMT), (unsigned)downloadedCount_,
             downloadedBytes_ / (1024.0 * 1024.0));
    renderer.drawText(UI_10_FONT_ID, cardX + ui::pick(16, 20), cardTop + ui::pick(14, 18), buf1, true,
                      EpdFontFamily::BOLD);
  }

  // Line 2: Layout cache
  char buf2[96];
  snprintf(buf2, sizeof(buf2), tr(STR_WRX_LAYOUT_CACHE_FMT), layoutCacheBytes_ / (1024.0 * 1024.0));
  renderer.drawText(SMALL_FONT_ID, cardX + ui::pick(16, 20), cardTop + ui::pick(44, 56), buf2);

  // Line 3: Cover cache
  char buf3[96];
  snprintf(buf3, sizeof(buf3), tr(STR_WRX_COVER_CACHE_FMT), coverCacheBytes_ / (1024.0 * 1024.0));
  renderer.drawText(SMALL_FONT_ID, cardX + ui::pick(16, 20), cardTop + ui::pick(72, 90), buf3);

  // Status message bar (if any)
  const int statusY = layout.statusY;
  if (!statusMessage_.empty()) {
    renderer.fillRect(cardX, statusY, cardW, kStatusHeight, true);
    renderer.drawCenteredText(SMALL_FONT_ID, statusY + (kStatusHeight - renderer.getLineHeight(SMALL_FONT_ID)) / 2,
                              statusMessage_.c_str(), false, EpdFontFamily::BOLD);
  }

  // 2. Action Rows
  const struct RowInfo {
    const char* title;
    const char* desc;
  } rows[] = {
      {tr(STR_WRX_ROW_LAYOUT), tr(STR_WRX_ROW_LAYOUT_DESC)},
      {tr(STR_WRX_ROW_COVERS), tr(STR_WRX_ROW_COVERS_DESC)},
      {tr(STR_WRX_ROW_DOWNLOADS), tr(STR_WRX_ROW_DOWNLOADS_DESC)},
      {tr(STR_WRX_ROW_SYNC), tr(STR_WRX_ROW_SYNC_DESC)},
      {tr(STR_WRX_ROW_RESET), tr(STR_WRX_ROW_RESET_DESC)},
  };

  for (int i = 0; i < actionCount(); ++i) {
    const int ry = layout.listY + i * kRowHeight;
    const auto action = actionAt(i);
    if (action == Action::Count) continue;
    const auto& row = rows[static_cast<int>(action)];
    const bool isSelected = (i == selectedIndex_);

    if (isSelected) {
      renderer.fillRect(cardX, ry, cardW, kRowHeight - kRowGap, true);
    } else {
      renderer.drawLine(cardX, ry + kRowHeight - kRowGap, cardX + cardW, ry + kRowHeight - kRowGap, ui::pick(1, 2),
                        true);
    }

    renderer.drawText(UI_10_FONT_ID, cardX + ui::pick(14, 18), ry + ui::pick(10, 12), row.title, !isSelected,
                      EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, cardX + ui::pick(14, 18), ry + ui::pick(38, 48), row.desc, !isSelected);

    // Chevron >
    renderer.drawText(UI_10_FONT_ID, cardX + cardW - ui::pick(22, 28), ry + ui::pick(22, 28), ">", !isSelected);
  }

  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
