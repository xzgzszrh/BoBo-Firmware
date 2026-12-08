#include "BoBoBookDetailActivity.h"
#include "apps/ReaderEngines.h"

#include <Epub.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <SdPaths.h>

#include <algorithm>
#include <cstdio>
#include <utility>
#include <variant>
#include <vector>

#include "BoBoReadKOReader.h"
#include "BoBoReadUi.h"
#include "HapticFeedback.h"
#include "activities/MainTab.h"
#include "activities/reader/EpubReaderActivity.h"
#include "activities/util/ConfirmationActivity.h"
#include "components/UITheme.h"
#include "reading/BookStatusStore.h"
#include "reading/ChoiceActivity.h"
#include "reading/ComicBooks.h"
#include "reading/LibraryEvents.h"
#include "reading/library/LibraryText.h"
#include "util/BookmarkFile.h"
#include <bobo/time.h>
using boboread::BoBoDetailUi;

namespace {
// Longest description kept (the page shows a dozen lines at most).
constexpr size_t kDescriptionMax = 4096;

std::string formatOf(const std::string& path, const bool engineFile) {
  if (engineFile) return apps::engines::formatLabel(apps::engines::formatOf(path));
  if (const char* comic = reading::comics::formatLabel(path)) return comic;
  if (FsHelpers::hasMarkdownExtension(path)) return "MD";
  return FsHelpers::hasTxtExtension(path) ? "TXT" : "EPUB";
}

int percentOf(const uint16_t permille) { return std::max<int>(1, std::min<int>(1000, permille) / 10); }
}  // namespace

BoBoBookDetailActivity::BoBoBookDetailActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string path)
    : Activity("BoBoBookDetail", renderer, mappedInput), path_(std::move(path)) {}

BoBoBookDetailActivity::~BoBoBookDetailActivity() = default;

void BoBoBookDetailActivity::onEnter() {
  Activity::onEnter();
  cover_ = makeUniqueNoThrow<HomeCoverCache>(renderer);
  if (cover_) cover_->begin();
  reload();
  requestUpdate();
}

void BoBoBookDetailActivity::onExit() {
  visibleCovers_.clear();
  cover_.reset();
  Activity::onExit();
}

void BoBoBookDetailActivity::reload() {
  found_ = reading::LocalShelfSource::describe(path_, info_);
  comic_ = found_ && reading::comics::looksLikeComic(path_);
  position_ = BookPosition{};
  if (found_ && !info_.engineFile) loadBookPosition(path_, position_);
  if (cover_) cover_->invalidate();
  loadDescription();
}

// dc:description of an EPUB, read once from the package and kept next to the
// book's other cache files (an empty file: the book has none).
void BoBoBookDetailActivity::loadDescription() {
  description_.clear();
  if (!found_ || comic_ || info_.plainText || !FsHelpers::hasEpubExtension(path_)) return;
  const std::string dir = reading::bookCachePath(path_);
  const std::string cached = dir + "/description.txt";
  bobo::storage::File file;
  if (bobo::storage::exists(cached.c_str()) && bobo::storage::openFileForRead("BOOK", cached, file)) {
    const size_t size = std::min<size_t>(file.fileSize(), kDescriptionMax);
    description_.resize(size);
    const int read = size ? file.read(reinterpret_cast<uint8_t*>(&description_[0]), size) : 0;
    description_.resize(read > 0 ? static_cast<size_t>(read) : 0);
    return;
  }
  auto epub = makeUniqueNoThrow<Epub>(path_, sdpaths::kDataDir);
  if (!epub || !epub->readDescription(description_)) {
    description_.clear();
    return;
  }
  if (description_.size() > kDescriptionMax) description_.resize(kDescriptionMax);
  if (bobo::storage::ensureDirectoryExists(dir.c_str()) && bobo::storage::openFileForWrite("BOOK", cached, file)) {
    if (!description_.empty())
      file.write(reinterpret_cast<const uint8_t*>(description_.data()), description_.size());
    file.close();
  }
}

void BoBoBookDetailActivity::close() {
  ActivityResult result{MenuResult{result_, 0, 0}};
  setResult(std::move(result));
  finish();
}

void BoBoBookDetailActivity::showMessage(const char* title, const char* message) {
  std::vector<std::string> options;
  options.emplace_back(tr(STR_CONFIRM));
  auto dialog = makeUniqueNoThrow<ChoiceActivity>(renderer, mappedInput, title ? title : "", message ? message : "",
                                                  std::move(options), 0);
  if (dialog) startActivityForResult(std::move(dialog), [this](const ActivityResult&) { requestUpdate(); });
}

// 更多: 从头开始, 标记为读完 / 未读, 同步进度.
void BoBoBookDetailActivity::showMore() {
  if (!found_) return;
  enum Item : int { Restart, Mark, Sync };
  std::vector<int> items;
  std::vector<std::string> options;
  if (info_.permille > 0) {
    items.push_back(Restart);
    options.emplace_back(tr(STR_BOBOREAD_RESTART));
  }
  items.push_back(Mark);
  options.emplace_back(info_.state == reading::ReadState::Finished ? tr(STR_BOBOREAD_MARK_UNREAD)
                                                                    : tr(STR_BOBOREAD_MARK_FINISHED));
  if (boboread::koreaderApplies(path_)) {
    items.push_back(Sync);
    options.emplace_back(tr(STR_BOBOREAD_SYNC_PROGRESS));
  }
  auto menu = makeUniqueNoThrow<ChoiceActivity>(renderer, mappedInput, info_.title.c_str(), "", std::move(options), 0);
  if (!menu) return;
  startActivityForResult(std::move(menu), [this, items](const ActivityResult& result) {
    if (result.isCancelled || !std::holds_alternative<MenuResult>(result.data)) {
      requestUpdate();
      return;
    }
    const int pick = std::get<MenuResult>(result.data).action;
    if (pick < 0 || pick >= static_cast<int>(items.size())) return;
    switch (items[pick]) {
      case Restart: {
        auto confirm = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_BOBOREAD_RESTART),
                                                               tr(STR_BOBOREAD_RESTART_CONFIRM));
        if (!confirm) return;
        startActivityForResult(std::move(confirm), [this](const ActivityResult& r) {
          if (r.isCancelled) {
            requestUpdate();
            return;
          }
          reading::restartBook(path_);
          reading::openLocalBook(path_);
        });
        return;
      }
      case Mark: {
        RenderLock lock;
        const bool finished = info_.state == reading::ReadState::Finished;
        auto& store = reading::BookStatusStore::instance();
        store.setMark(reading::BookStatusStore::hashOf(path_), info_.fileSize,
                      finished ? reading::ReadState::Unread : reading::ReadState::Finished);
        store.save();
        result_ = kChanged;
        reload();
        requestUpdate();
        return;
      }
      default: {
        auto sync = boboread::koreaderSyncNow(renderer, mappedInput, path_);
        if (!sync) return;
        // Taking the cloud position rewrites progress.bin and finishes with a
        // ProgressChangeResult; an upload or a cancel finishes cancelled.
        startActivityForResult(std::move(sync), [this](const ActivityResult& r) {
          RenderLock lock;
          if (!r.isCancelled && std::holds_alternative<ProgressChangeResult>(r.data)) result_ = kChanged;
          reload();
          requestUpdate();
        });
        return;
      }
    }
  });
}

// 加入书架: a book outside the library moves into its folder (浏览's 移入书库);
// one already indexed says so.
void BoBoBookDetailActivity::addToShelf() {
  if (info_.indexed) {
    showMessage(tr(STR_WEREAD_SEARCH_ADD_TO_SHELF), tr(STR_BOBOREAD_IN_LIBRARY));
    return;
  }
  if (reading::inLibraryScope(path_)) {
    // In the library's folder but not indexed yet: the next walk takes it.
    reading::noteLibraryChanged();
    result_ = kChanged;
    showMessage(tr(STR_WEREAD_SEARCH_ADD_TO_SHELF), tr(STR_BOBOREAD_SCANNING));
    return;
  }
  const size_t slash = path_.find_last_of('/');
  const std::string name = slash == std::string::npos ? path_ : path_.substr(slash + 1);
  const std::string target = library::joinLibraryPath(reading::libraryRoot(), name.c_str());
  if (!reading::moveBook(path_, target)) {
    showMessage(tr(STR_BOBOREAD_MOVE_TO_LIBRARY), tr(STR_BOBOREAD_MOVE_FAILED));
    return;
  }
  reading::noteLibraryChanged();
  path_ = target;
  result_ = kChanged;
  reload();
  requestUpdate();
}

void BoBoBookDetailActivity::activate(const Action action) {
  switch (action) {
    case Action::Back:
      close();
      return;
    case Action::More:
      showMore();
      return;
    case Action::Read:
      if (found_) reading::openLocalBook(path_);
      return;
    case Action::Contents:
      if (!found_) return;
      if (!comic_) EpubReaderActivity::openPanelOnStart(path_, EpubReaderActivity::StartPanel::Contents);
      reading::openLocalBook(path_);
      return;
    case Action::Notes: {
      if (!found_) return;
      std::vector<BookmarkEntry> marks;
      if (comic_ || !BookmarkFile::load(path_, marks) || marks.empty()) {
        showMessage(tr(STR_BOOKMARKS), tr(STR_NO_BOOKMARKS));
        return;
      }
      EpubReaderActivity::openPanelOnStart(path_, EpubReaderActivity::StartPanel::Bookmarks);
      reading::openLocalBook(path_);
      return;
    }
    case Action::Shelf:
      if (found_) addToShelf();
      return;
    case Action::Delete: {
      if (!found_) return;
      const size_t slash = path_.find_last_of('/');
      auto confirm = makeUniqueNoThrow<ConfirmationActivity>(
          renderer, mappedInput, tr(STR_BOBOREAD_DELETE_CONFIRM),
          slash == std::string::npos ? path_ : path_.substr(slash + 1));
      if (!confirm) return;
      startActivityForResult(std::move(confirm), [this](const ActivityResult& result) {
        if (result.isCancelled || !reading::deleteBook(path_)) {
          requestUpdate();
          return;
        }
        result_ = kDeleted;
        close();
      });
      return;
    }
  }
}

BoBoBookDetailActivity::Action BoBoBookDetailActivity::actionAtFocus(const int focus) const {
  switch (focus) {
    case BoBoDetailUi::FocusBack:
      return Action::Back;
    case BoBoDetailUi::FocusMore:
      return Action::More;
    case BoBoDetailUi::FocusFirstAction:
      return Action::Contents;
    case BoBoDetailUi::FocusFirstAction + 1:
      return Action::Notes;
    case BoBoDetailUi::FocusFirstAction + 2:
      return Action::Shelf;
    case BoBoDetailUi::FocusFirstAction + 3:
      return Action::Delete;
    default:
      return Action::Read;
  }
}

void BoBoBookDetailActivity::loop() {
  if (visibleCovers_.poll(bobo::time::millis())) requestUpdate();
  using Button = MappedInputManager::Button;
  if (mappedInput.wasReleased(Button::Back)) {
    close();
    return;
  }
  int x = 0, y = 0;
  if (mappedInput.wasScreenTapped(x, y)) {
    const std::pair<const boboread::flat::Box*, Action> targets[] = {
        {&hits_.back, Action::Back},           {&hits_.more, Action::More},
        {&hits_.read, Action::Read},           {&hits_.actions[0], Action::Contents},
        {&hits_.actions[1], Action::Notes},    {&hits_.actions[2], Action::Shelf},
        {&hits_.actions[3], Action::Delete}};
    for (const auto& [box, action] : targets) {
      if (!box->contains(x, y)) continue;
      haptic_feedback::touchAction();
      activate(action);
      return;
    }
    return;
  }
  const bool next = mappedInput.wasReleased(Button::Down) || mappedInput.wasReleased(Button::Right);
  const bool prev = !next && (mappedInput.wasReleased(Button::Up) || mappedInput.wasReleased(Button::Left));
  if (next || prev) {
    focus_ = (focus_ + (next ? 1 : BoBoDetailUi::kFocusCount - 1)) % BoBoDetailUi::kFocusCount;
    requestUpdate();
    return;
  }
  if (mappedInput.wasReleased(Button::Confirm)) activate(actionAtFocus(focus_));
}

void BoBoBookDetailActivity::render(RenderLock&&) {
  visibleCovers_.beginFrame();
  renderer.clearScreen();
  const auto& m = UITheme::getInstance().getMetrics();
  // The status strip alone (as on BoBo阅读's tabs); the page draws its own bar.
  GUI.drawHeader(renderer, Rect{0, m.topPadding, renderer.getScreenWidth(), MainTabs::statusBarHeight}, nullptr,
                 nullptr, false);
  BoBoDetailUi::Page page;
  page.focus = mappedInput.hasTouch() ? -1 : focus_;
  char meta0[48] = "", meta1[48] = "", meta2[48] = "", progress[256] = "";
  if (!found_) {
    page.missing = tr(STR_BOBOREAD_NO_FILES);
  } else {
    page.title = info_.title.c_str();
    page.author = info_.author.c_str();
    char size[24];
    boboread::formatSize(info_.fileSize, size, sizeof(size));
    snprintf(meta0, sizeof(meta0), "%s · %s", formatOf(path_, info_.engineFile).c_str(), size);
    page.meta[0] = meta0;
    if (position_.chapters > 0) {
      snprintf(meta1, sizeof(meta1), tr(STR_BOBOREAD_CHAPTERS_FMT), position_.chapters);
      page.meta[1] = meta1;
    }
    const unsigned date = info_.addedFat >> 16;
    if (date) {
      snprintf(meta2, sizeof(meta2), tr(STR_BOBOREAD_ADDED_ON_FMT), static_cast<int>((date >> 5) & 0x0F),
               static_cast<int>(date & 0x1F));
      page.meta[2] = meta2;
    }
    const bool finished = info_.state == reading::ReadState::Finished;
    if (finished) {
      snprintf(progress, sizeof(progress), "%s", tr(STR_BOBOREAD_FINISHED));
    } else if (info_.permille > 0) {
      char pct[32];
      snprintf(pct, sizeof(pct), tr(STR_BOBOREAD_READ_PCT_FMT), percentOf(info_.permille));
      if (!position_.chapter.empty())
        snprintf(progress, sizeof(progress), "%s  ·  %s", pct, position_.chapter.c_str());
      else
        snprintf(progress, sizeof(progress), "%s", pct);
    } else {
      snprintf(progress, sizeof(progress), "%s", tr(STR_BOBOREAD_UNREAD));
    }
    page.progress = progress;
    page.permille = finished ? 1000 : info_.permille;
    page.button = info_.permille > 0 || finished ? tr(STR_BOBOREAD_CONTINUE) : tr(STR_BOBOREAD_START_READING);
    page.description = description_.empty() ? nullptr : description_.c_str();
    page.user = this;
    page.paintCover = [](void* user, const boboread::flat::Box& box) {
      auto& self = *static_cast<BoBoBookDetailActivity*>(user);
      if (self.info_.plainText || self.info_.engineFile || !self.cover_) return false;
      const auto& path = self.visibleCovers_.resolve(0, self.path_, box.w, box.h);
      if (path.empty()) return false;
      self.cover_->prepare();
      return self.cover_->paint({static_cast<int16_t>(box.x), static_cast<int16_t>(box.y),
                                 static_cast<int16_t>(box.w), static_cast<int16_t>(box.h)},
                                0, path, /*fillSlot=*/true, /*spine=*/false, /*frame=*/false, /*placeholder=*/false);
    };
  }
  hits_ = BoBoDetailUi::draw(renderer, page);
  if (!mappedInput.hasTouch()) {
    const auto hints = mappedInput.mapLabels(tr(STR_BACK), tr(STR_SELECT), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
    GUI.drawButtonHints(renderer, hints.btn1, hints.btn2, hints.btn3, hints.btn4);
  }
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
