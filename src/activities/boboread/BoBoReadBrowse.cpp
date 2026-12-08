// BoBo阅读's 浏览 tab: the card's folders and books (CrossPoint's
// FileBrowserActivity, as a tab). A breadcrumb with 上一级, then folders first
// and the books the reader opens (.epub, .txt, .md) in hairline rows with their
// format, size and progress, tagged 已在书架 when the library has them. Opening
// a book adds it to the library (reading::openLocalBook).

#include <ComicBook.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <bobo/log.h>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>
#include <Memory.h>
#include <SdPaths.h>
#include <strings.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <variant>

#include "BoBoReadActivity.h"
#include "reading/WeReadBookPath.h"
#include "BoBoReadUi.h"
#include "CrossPointSettings.h"
#include "HapticFeedback.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/icons/listIcons.h"
#include "fontIds.h"
#include "reading/BookStatusStore.h"
#include "reading/ChoiceActivity.h"
#include "reading/ComicBooks.h"
#include "reading/LibraryEvents.h"
#include "reading/library/LibraryText.h"

namespace chrome = ui::chrome;

namespace {
// The breadcrumb row under the head, then the list.
constexpr int kCrumbTop = ui::pick(10, 12);
constexpr int kCrumbH = ui::pick(34, 42);
constexpr int kCrumbPillH = ui::pick(28, 34);
constexpr int kCrumbPad = ui::pick(12, 15);
constexpr int kRowH = ui::pick(66, 82);
// The glyph column at the margin: a folder icon or a small book.
constexpr int kGlyph = ui::pick(40, 50);
constexpr int kBookW = ui::pick(26, 32);
constexpr int kBookH = ui::pick(34, 42);
constexpr int kTextGap = ui::pick(14, 18);
constexpr int kRingGap = ui::pick(4, 5);
constexpr size_t kNameBytes = 256;

// Folders an OS keeps on the card, never books (as the library walk skips them).
bool isSystemFolder(const char* name) {
  static constexpr const char* kSystem[] = {"System Volume Information", "$RECYCLE.BIN", "RECYCLER", "LOST.DIR",
                                            "FOUND.000"};
  for (const char* system : kSystem)
    if (strcasecmp(name, system) == 0) return true;
  return false;
}

// Numeric-aware, case-insensitive ("2" < "10"), like FsHelpers::naturalLess,
// on the PSRAM names without copying them.
bool naturalLess(const char* a, const char* b) {
  while (*a && *b) {
    if (isdigit(static_cast<unsigned char>(*a)) && isdigit(static_cast<unsigned char>(*b))) {
      while (*a == '0') ++a;
      while (*b == '0') ++b;
      const char* ea = a;
      const char* eb = b;
      while (isdigit(static_cast<unsigned char>(*ea))) ++ea;
      while (isdigit(static_cast<unsigned char>(*eb))) ++eb;
      if (ea - a != eb - b) return ea - a < eb - b;
      for (; a < ea; ++a, ++b)
        if (*a != *b) return *a < *b;
      continue;
    }
    const int ca = tolower(static_cast<unsigned char>(*a));
    const int cb = tolower(static_cast<unsigned char>(*b));
    if (ca != cb) return ca < cb;
    ++a;
    ++b;
  }
  return *b != '\0';
}

std::string formatOf(const std::string_view name) {
  const auto ext = apps::engines::formatOf(name);
  if (apps::engines::engineOnly(ext)) return apps::engines::formatLabel(ext);
  if (comic::hasArchiveExtension(name)) return "CBZ";
  if (FsHelpers::hasJpgExtension(name)) return "JPG";
  if (FsHelpers::hasPngExtension(name)) return "PNG";
  if (FsHelpers::hasMarkdownExtension(name)) return "MD";
  return FsHelpers::hasTxtExtension(name) ? "TXT" : "EPUB";
}

std::string parentOf(const std::string& dir) {
  const size_t slash = dir.find_last_of('/');
  return slash == 0 || slash == std::string::npos ? std::string("/") : dir.substr(0, slash);
}

std::string lastComponent(const std::string& dir) {
  const size_t slash = dir.find_last_of('/');
  return slash == std::string::npos ? dir : dir.substr(slash + 1);
}

// An outlined (or, solid, inked) capsule with a SMALL label, its right edge at right.
Rect crumbPill(const GfxRenderer& renderer, const int right, const int cy, const char* label, const bool solid) {
  const int w = renderer.getTextWidth(SMALL_FONT_ID, label) + kCrumbPad * 2;
  const Rect pill{right - w, cy - kCrumbPillH / 2, w, kCrumbPillH};
  if (solid) {
    chrome::fillCapsule(renderer, pill, true);
  } else {
    chrome::fillCapsule(renderer, pill, false);
    chrome::strokeCapsule(renderer, pill, chrome::kStroke);
  }
  renderer.drawText(SMALL_FONT_ID, pill.x + kCrumbPad, chrome::textTop(renderer, SMALL_FONT_ID, pill.y, pill.height),
                    label, !solid);
  return pill;
}
}  // namespace

std::string BoBoReadActivity::entryPath(const Entry& entry) const {
  return library::joinLibraryPath(browseDir_, std::string_view(entry.name.data(), entry.name.size()));
}

void BoBoReadActivity::loadBrowse(const std::string& selectName) {
  entries_.clear();
  if (!reading::bookPathAvailable(browseDir_)) browseDir_ = "/";
  auto name = makeUniqueNoThrow<char[]>(kNameBytes);
  if (!name) {
    LOG_ERR("BOBOREAD", "OOM: browse name buffer");
    layoutBrowse();
    return;
  }
  bobo::storage::File dir = bobo::storage::open(browseDir_.c_str());
  if (!dir || !dir.isDirectory()) {
    if (dir) dir.close();
    browseDir_ = "/";
    dir = bobo::storage::open("/");
  }
  if (dir && dir.isDirectory()) {
    dir.rewindDirectory();
    const auto extraFormats = apps::engines::installedExtraFormats();
    const bool atRoot = browseDir_ == "/";
    for (bobo::storage::File file = dir.openNextFile(); file; file = dir.openNextFile()) {
      name[0] = '\0';
      file.getName(name.get(), kNameBytes);
      const bool isDir = file.isDirectory();
      const uint32_t size = isDir ? 0 : static_cast<uint32_t>(file.fileSize());
      file.close();
      if (!name[0] || strcmp(name.get(), ".") == 0 || strcmp(name.get(), "..") == 0) continue;
      if (!weread::installed() && reading::pathEqualsFold(browseDir_, "/WeRead") &&
          !reading::bookPathAvailable(library::joinLibraryPath(browseDir_, name.get()))) continue;
      if (name[0] == '.') {
        // The firmware's own folder (and the one it replaced) stays out of reach even with hidden files shown.
        if (!SETTINGS.boboReadShowHidden ||
            (atRoot && (strcasecmp(name.get(), sdpaths::kDataDir + 1) == 0 ||
                        strcasecmp(name.get(), sdpaths::kLegacyDataDir + 1) == 0)))
          continue;
      }
      const bool image = !isDir && comic::isPageImageName(name.get());
      if (isDir ? isSystemFolder(name.get()) : !(image || apps::engines::bookFileListed(name.get(), extraFormats))) continue;
      if (!isDir && apps::engines::engineOnly(apps::engines::formatOf(name.get())) &&
          !apps::engines::publicBookPath(library::joinLibraryPath(browseDir_, name.get()))) continue;
      if (!isDir && size == 0) continue;  // a dangling entry: the name lists, the contents do not exist
      Entry entry;
      entry.name.assign(name.get());
      entry.size = size;
      entry.flags = isDir ? kEntryDir : (image ? kEntryImage : 0);
      entries_.push_back(std::move(entry));
    }
    dir.close();
  }
  // Pictures are listed only as the pages of an image-folder book (lib/Comic).
  const auto isImage = [](const Entry& e) { return (e.flags & kEntryImage) != 0; };
  if (std::any_of(entries_.begin(), entries_.end(), isImage) && !comic::isImageFolder(browseDir_))
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(), isImage), entries_.end());
  std::sort(entries_.begin(), entries_.end(), [](const Entry& a, const Entry& b) {
    const bool da = a.flags & kEntryDir, db = b.flags & kEntryDir;
    if (da != db) return da;
    return naturalLess(a.name.c_str(), b.name.c_str());
  });
  folderCount_ = bookCount_ = 0;
  for (auto& entry : entries_) {
    if (entry.flags & kEntryDir) {
      ++folderCount_;
      continue;
    }
    if (entry.flags & kEntryImage) continue;
    ++bookCount_;
    const std::string path = entryPath(entry);
    if (source_.contains(reading::BookStatusStore::hashOf(path))) entry.flags |= kEntryIndexed;
    if (reading::inLibraryScope(path)) entry.flags |= kEntryInScope;
  }
  rowsPage_ = 0;
  rowSelected_ = -1;
  layoutBrowse();
  if (!selectName.empty()) {
    for (size_t i = 0; i < entries_.size(); ++i) {
      if (selectName != entries_[i].name.c_str()) continue;
      for (size_t r = 0; r < rows_.size(); ++r) {
        if (rows_[r].kind != Row::Kind::Entry || rows_[r].index != static_cast<int16_t>(i)) continue;
        rowSelected_ = mappedInput.hasTouch() ? -1 : static_cast<int>(r);
        for (int p = static_cast<int>(pageStart_.size()) - 1; p >= 0; --p) {
          if (pageStart_[p] <= static_cast<int>(r)) {
            rowsPage_ = p;
            break;
          }
        }
        break;
      }
      break;
    }
  }
  if (rowSelected_ < 0 && !mappedInput.hasTouch()) rowsStep(1);
}

void BoBoReadActivity::layoutBrowse() {
  rows_.clear();
  rows_.reserve(entries_.empty() ? 1 : entries_.size());
  if (entries_.empty()) {
    rows_.push_back(Row{Row::Kind::Note, 0, 0, static_cast<int16_t>(kRowH * 2)});
  } else {
    for (size_t i = 0; i < entries_.size(); ++i)
      rows_.push_back(Row{Row::Kind::Entry, static_cast<int16_t>(i), 0, static_cast<int16_t>(kRowH)});
  }
  paginate(contentBottom() - rowsTop(Tab::Browse));
}

void BoBoReadActivity::enterFolder(const std::string& name) {
  browseDir_ = library::joinLibraryPath(browseDir_, name);
  loadBrowse();
  requestUpdate();
}

void BoBoReadActivity::browseUp() {
  if (browseDir_ == "/") return;
  const std::string from = lastComponent(browseDir_);
  browseDir_ = parentOf(browseDir_);
  loadBrowse(from);
  requestUpdate();
}

void BoBoReadActivity::browseActivate(const int entryIndex) {
  if (entryIndex < 0 || entryIndex >= static_cast<int>(entries_.size())) return;
  const Entry& entry = entries_[entryIndex];
  if (entry.flags & kEntryDir) {
    enterFolder(entry.name.c_str());
    return;
  }
  if (picking_) return;
  // Back from the reader lands on this folder with the book selected (onExit keeps both).
  browseSelect_ = entry.name.c_str();
  if (entry.flags & kEntryImage) {
    // A page of an image-folder book: the book opens at it.
    comic::ComicBook book(browseDir_);
    if (book.load()) {
      for (size_t i = 0; i < book.pageCount(); ++i) {
        if (book.pageName(i) != entry.name.c_str()) continue;
        reading::comics::setStartPage(browseDir_, static_cast<uint16_t>(i));
        break;
      }
    }
    openBook(browseDir_);
    return;
  }
  openBook(entryPath(entry));
}

void BoBoReadActivity::browseMenu(const int entryIndex) {
  if (entryIndex < 0 || entryIndex >= static_cast<int>(entries_.size())) return;
  const Entry& entry = entries_[entryIndex];
  const bool isDir = entry.flags & kEntryDir;
  const std::string path = entryPath(entry);
  enum Action { Open, Add, Detail, Delete, UseFolder, OpenComic, OpenWith };
  std::vector<std::string> options;
  std::vector<int> actions;
  options.reserve(4);
  actions.reserve(4);
  options.emplace_back(tr(STR_BOBOREAD_OPEN));
  actions.push_back(Open);
  if (isDir) {
    if (comic::isImageFolder(path)) {
      options.emplace_back(tr(STR_COMIC_OPEN_AS_BOOK));
      actions.push_back(OpenComic);
    }
    options.emplace_back(tr(STR_BOBOREAD_SET_LIBRARY_FOLDER));
    actions.push_back(UseFolder);
  } else if (!(entry.flags & kEntryImage)) {
    if (!(entry.flags & kEntryIndexed)) {
      options.emplace_back((entry.flags & kEntryInScope) ? tr(STR_BOBOREAD_ADD_TO_LIBRARY)
                                                         : tr(STR_BOBOREAD_MOVE_TO_LIBRARY));
      actions.push_back(Add);
    }
    options.emplace_back(tr(STR_BOBOREAD_DETAILS));
    actions.push_back(Detail);
    if (apps::engines::hasEngineForFile(path)) {
      options.emplace_back(tr(STR_ENGINE_OPEN_WITH));
      actions.push_back(OpenWith);
    }
    options.emplace_back(tr(STR_BOBOREAD_DELETE));
    actions.push_back(Delete);
  }
  auto menu = makeUniqueNoThrow<ChoiceActivity>(renderer, mappedInput, entry.name.c_str(), "", std::move(options), 0);
  if (!menu) return;
  startActivityForResult(std::move(menu), [this, actions, entryIndex, path](const ActivityResult& result) {
    if (result.isCancelled || !std::holds_alternative<MenuResult>(result.data)) return;
    const int choice = std::get<MenuResult>(result.data).action;
    if (choice < 0 || choice >= static_cast<int>(actions.size())) return;
    RenderLock lock;
    switch (actions[choice]) {
      case Open:
        browseActivate(entryIndex);
        break;
      case OpenWith:
        activityManager.goToReader(path, true, apps::engines::kOpenWith);
        break;
      case Add:
        addToLibrary(entryIndex);
        break;
      case Detail:
        openDetail(path);
        break;
      case Delete:
        confirmDelete(path);
        break;
      case UseFolder:
        useFolderAsLibrary(path);
        break;
      case OpenComic:
        browseSelect_ = lastComponent(path);
        openBook(path);
        break;
      default:
        break;
    }
  });
}

void BoBoReadActivity::addToLibrary(const int entryIndex) {
  if (entryIndex < 0 || entryIndex >= static_cast<int>(entries_.size())) return;
  const Entry& entry = entries_[entryIndex];
  const std::string path = entryPath(entry);
  if (entry.flags & kEntryInScope) {
    // In the library's folder but not indexed yet (copied with the app closed): walk again.
    reading::noteLibraryChanged();
    startScan();
    requestUpdate();
    return;
  }
  const std::string target = library::joinLibraryPath(reading::libraryRoot(), entry.name.c_str());
  if (!reading::moveBook(path, target)) {
    showMessage(tr(STR_BOBOREAD_MOVE_TO_LIBRARY), tr(STR_BOBOREAD_MOVE_FAILED));
    return;
  }
  startScan();
  loadBrowse();
  requestUpdate();
}

void BoBoReadActivity::useFolderAsLibrary(const std::string& folder) {
  if (folder == "/" || folder.size() >= sizeof(SETTINGS.boboReadFolder)) {
    SETTINGS.boboReadScope = 0;
    SETTINGS.boboReadFolder[0] = '\0';
  } else {
    SETTINGS.boboReadScope = 1;
    snprintf(SETTINGS.boboReadFolder, sizeof(SETTINGS.boboReadFolder), "%s", folder.c_str());
  }
  SETTINGS.saveToFile();
  LOG_INF("BOBOREAD", "Library location: %s", reading::libraryRoot().c_str());
  startScan();
  if (picking_) {
    picking_ = false;
    selectTab(Tab::Settings);
    return;
  }
  loadBrowse();
  requestUpdate();
}

void BoBoReadActivity::drawEntryRow(const Entry& entry, const int top, const int height, const bool focused) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int side = m.contentSidePadding;
  if (focused)
    renderer.drawRoundedRect(side - kRingGap * 2, top + kRingGap, w - 2 * (side - kRingGap * 2), height - kRingGap * 2,
                             chrome::kStroke, chrome::kSmallRadius, true);
  const bool isDir = entry.flags & kEntryDir;
  const bool indexed = entry.flags & kEntryIndexed;
  const int cy = top + height / 2;
  if (isDir) {
    const freeink::Icon& icon = icon_folder_40;
    boboread::drawIcon(renderer, icon, side + (kGlyph - icon.w) / 2, cy - icon.h / 2);
  } else {
    boboread::drawBookGlyph(renderer, side + (kGlyph - kBookW) / 2, cy - kBookH / 2, kBookW, kBookH);
  }
  const int textX = side + kGlyph + kTextGap;
  // Right: 已在书架 for a book the library has, else a chevron (a folder opens, a book opens and joins).
  int accessoryW = chrome::kChevronWidth;
  if (indexed) {
    accessoryW = boboread::drawTag(renderer, w - side, cy, tr(STR_BOBOREAD_IN_SHELF));
  } else {
    chrome::chevron(renderer, w - side, cy);
  }
  const int textW = w - side - accessoryW - kTextGap - textX;
  char subtitle[128];
  if (isDir) {
    snprintf(subtitle, sizeof(subtitle), "%s", tr(STR_BOBOREAD_FOLDER));
  } else {
    char size[24];
    boboread::formatSize(entry.size, size, sizeof(size));
    char state[48];
    state[0] = '\0';
    if (indexed) {
      reading::BookStatusStore::Entry status;
      if (reading::BookStatusStore::instance().find(reading::BookStatusStore::hashOf(entryPath(entry)), status)) {
        if (reading::BookStatusStore::stateOf(status) == reading::ReadState::Finished)
          snprintf(state, sizeof(state), "%s", tr(STR_BOBOREAD_FINISHED));
        else if (status.permille > 0)
          snprintf(state, sizeof(state), tr(STR_READ3_PROGRESS_LOCAL_FMT),
                   std::max(1, std::min<int>(1000, status.permille) / 10));
      }
    } else if (!(entry.flags & kEntryImage)) {
      snprintf(state, sizeof(state), "%s",
               (entry.flags & kEntryInScope) ? tr(STR_BOBOREAD_JOIN_ON_OPEN) : tr(STR_BOBOREAD_OUTSIDE));
    }
    if (state[0])
      snprintf(subtitle, sizeof(subtitle), "%s · %s · %s", formatOf(entry.name.c_str()).c_str(), size, state);
    else
      snprintf(subtitle, sizeof(subtitle), "%s · %s", formatOf(entry.name.c_str()).c_str(), size);
  }
  const int titleH = renderer.getLineHeight(UI_10_FONT_ID);
  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  const int gap = ui::pick(2, 3);
  const int y = top + (height - titleH - smallH - gap) / 2;
  renderer.drawText(UI_10_FONT_ID, textX, y, renderer.truncatedText(UI_10_FONT_ID, entry.name.c_str(), textW).c_str());
  renderer.drawText(SMALL_FONT_ID, textX, y + titleH + gap, renderer.truncatedText(SMALL_FONT_ID, subtitle, textW).c_str());
  chrome::rule(renderer, side, top + height - chrome::kHairline, w - side * 2);
}

// TF 卡 › Books › 小说: the deepest folder last and always kept; a long path
// is cut from the left behind an ellipsis.
void BoBoReadActivity::drawCrumbs(const int top, const int height, const int right) {
  const int side = UITheme::getInstance().getMetrics().contentSidePadding;
  std::vector<std::string> parts;
  parts.emplace_back(tr(STR_BOBOREAD_CARD));
  for (size_t start = 1; browseDir_ != "/" && start < browseDir_.size();) {
    const size_t slash = browseDir_.find('/', start);
    parts.push_back(browseDir_.substr(start, slash == std::string::npos ? std::string::npos : slash - start));
    if (slash == std::string::npos) break;
    start = slash + 1;
  }
  const int half = ui::pick(3, 4);
  const int sep = ui::pick(10, 12) * 2 + half;
  const int cy = top + height / 2;
  const int textY = chrome::textTop(renderer, SMALL_FONT_ID, top, height);
  const char* ellipsis = "\xe2\x80\xa6";
  const int ellipsisW = renderer.getTextWidth(SMALL_FONT_ID, ellipsis) + sep;
  const int room = right - side;
  // Keep segments from the deepest one back while they fit.
  size_t first = parts.size() - 1;
  int used = renderer.getTextWidth(SMALL_FONT_ID, parts.back().c_str());
  while (first > 0) {
    const int next = renderer.getTextWidth(SMALL_FONT_ID, parts[first - 1].c_str()) + sep;
    const int reserve = first - 1 > 0 ? ellipsisW : 0;
    if (used + next + reserve > room) break;
    used += next;
    --first;
  }
  int x = side;
  if (first > 0) {
    renderer.drawText(SMALL_FONT_ID, x, textY, ellipsis);
    x += ellipsisW - sep;
    boboread::drawChevron(renderer, x + sep / 2, cy, half, boboread::Chevron::Right, true, 1);
    x += sep;
  }
  for (size_t i = first; i < parts.size(); ++i) {
    const bool last = i + 1 == parts.size();
    // Folder names are the card's own text: REGULAR, so glyphs the UI face lacks still draw.
    const std::string text = renderer.truncatedText(SMALL_FONT_ID, parts[i].c_str(), std::max(0, right - x));
    renderer.drawText(SMALL_FONT_ID, x, textY, text.c_str());
    x += renderer.getTextWidth(SMALL_FONT_ID, text.c_str());
    if (last) break;
    boboread::drawChevron(renderer, x + sep / 2, cy, half, boboread::Chevron::Right, true, 1);
    x += sep;
  }
}

void BoBoReadActivity::drawBrowse() {
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int side = m.contentSidePadding;
  char aside[64];
  aside[0] = '\0';
  if (folderCount_ || bookCount_) snprintf(aside, sizeof(aside), tr(STR_BOBOREAD_BROWSE_COUNT_FMT), folderCount_, bookCount_);
  drawHead(picking_ ? tr(STR_BOBOREAD_PICK_FOLDER) : tr(STR_BOBOREAD_TAB_BROWSE), aside);
  const int top = contentTop() + kCrumbTop;
  const int cy = top + kCrumbH / 2;
  // Right: 使用此文件夹 while choosing the library folder, then 上一级 below the root.
  int right = w - side;
  if (browseDir_ != "/") {
    const Rect pill = crumbPill(renderer, right, cy, tr(STR_BOBOREAD_UP), false);
    pathUpRect_ = Rect{pill.x - chrome::kGrid / 2, top - ui::pick(4, 5), pill.width + chrome::kGrid, kCrumbH + ui::pick(8, 10)};
    right = pill.x - chrome::kGrid;
  }
  if (picking_) {
    const Rect pill = crumbPill(renderer, right, cy, tr(STR_BOBOREAD_USE_FOLDER), true);
    useFolderRect_ = Rect{pill.x - chrome::kGrid / 2, top - ui::pick(4, 5), pill.width + chrome::kGrid, kCrumbH + ui::pick(8, 10)};
    right = pill.x - chrome::kGrid;
  }
  drawCrumbs(top, kCrumbH, right - ui::pick(10, 12));

  const int listTop = rowsTop(Tab::Browse);
  const int end = rowsPageEnd();
  const bool cursor = !mappedInput.hasTouch();
  for (int i = pageStart_[rowsPage_]; i < end; ++i) {
    const Row& row = rows_[i];
    if (row.kind == Row::Kind::Note) {
      renderer.drawCenteredText(UI_10_FONT_ID, listTop + row.y + row.height / 2 - renderer.getLineHeight(UI_10_FONT_ID) / 2,
                                tr(STR_BOBOREAD_NO_FILES));
      continue;
    }
    if (row.kind != Row::Kind::Entry || row.index >= static_cast<int>(entries_.size())) continue;
    drawEntryRow(entries_[row.index], listTop + row.y, row.height, cursor && rowSelected_ == i);
  }
  drawPager(static_cast<int>(pageStart_.size()), rowsPage_);
}
