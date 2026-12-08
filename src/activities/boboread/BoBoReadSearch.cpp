// BoBo阅读's 搜索 tab (UI.md 5.3): the search field (the on-screen keyboard),
// then 浏览 while there is no query (the card's folders as a pushed page, WLAN
// and USB transfer, a fresh walk of the library) or the books whose title,
// author or file name contain the query, across the whole library.
#include <I18n.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "BoBoReadActivity.h"
#include "BoBoReadUi.h"
#include "BoBoTitleFont.h"
#include "HapticFeedback.h"
#include "activities/ActivityManager.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/icons/listIcons.h"
#include "fontIds.h"
#include "reading/LibraryScanner.h"

using boboread::BoBoSearchUi;
using reading::LocalShelfSource;

namespace {
constexpr unsigned long kHoldMs = 700;
enum SearchAction : int { kBrowseCard = 0, kWifi = 1, kUsb = 2, kRescan = 3 };
}  // namespace

void BoBoReadActivity::enterSearch() {
  source_.setFilter(LocalShelfSource::Filter::All);
  source_.setQuery(searchQuery_);
  view_.reset();
  view_.invalidatePrepared();
  updateLayout();
}

void BoBoReadActivity::leaveSearch() {
  source_.setQuery("");
  source_.setFilter(static_cast<LocalShelfSource::Filter>(libraryFilter_));
  view_.reset();
  view_.invalidatePrepared();
}

void BoBoReadActivity::searchEdit() {
  auto keyboard =
      makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, tr(STR_WRUI_SEARCH), searchQuery_, 64);
  if (!keyboard) return;
  startActivityForResult(std::move(keyboard), [this](const ActivityResult& result) {
    RenderLock lock;
    if (!result.isCancelled && std::holds_alternative<KeyboardResult>(result.data)) {
      searchQuery_ = std::get<KeyboardResult>(result.data).text;
      searchFocus_ = 0;
      if (tab_ == Tab::Search) {
        source_.setQuery(searchQuery_);
        view_.reset();
        view_.invalidatePrepared();
        updateLayout();
      }
    }
    requestUpdate();
  });
}

// 浏览's rows on this device: USB transfer only where the board has it.
int BoBoReadActivity::searchRows(int* actions) const {
  int n = 0;
  actions[n++] = kBrowseCard;
  actions[n++] = kWifi;
  if constexpr (boboread::kHasUsbDrive) actions[n++] = kUsb;
  actions[n++] = kRescan;
  return n;
}

void BoBoReadActivity::searchAction(const int action) {
  switch (action) {
    case kBrowseCard:
      picking_ = false;
      selectTab(Tab::Browse);
      return;
    case kWifi:
      activityManager.goToFileTransfer();
      return;
    case kUsb:
      if constexpr (boboread::kHasUsbDrive) activityManager.goToUsbDrive();
      return;
    case kRescan:
      startScan();
      requestUpdate();
      return;
    default:
      return;
  }
}

int BoBoReadActivity::searchTargets() const {
  if (searchQuery_.empty()) {
    int actions[BoBoSearchUi::kRows];
    return 1 + searchRows(actions);
  }
  const int first = view_.page() * view_.perPage();
  return 1 + std::max(0, std::min(view_.perPage(), view_.count() - first));
}

void BoBoReadActivity::searchTap(const int x, const int y) {
  const auto& h = searchHits_;
  if (h.field.contains(x, y)) {
    haptic_feedback::touchAction();
    searchEdit();
    return;
  }
  if (searchQuery_.empty()) {
    int actions[BoBoSearchUi::kRows];
    const int n = searchRows(actions);
    for (int i = 0; i < n; ++i) {
      if (!h.rows[i].contains(x, y)) continue;
      haptic_feedback::touchAction();
      searchAction(actions[i]);
      return;
    }
    return;
  }
  if (h.pager.contains(x, y)) {
    pageBy(x < h.pager.x + h.pager.w / 2 ? -1 : 1);
    return;
  }
  const int first = view_.page() * view_.perPage();
  for (int i = 0; i < BoBoSearchUi::kMaxItems; ++i) {
    if (!h.items[i].contains(x, y)) continue;
    haptic_feedback::touchAction();
    view_.setSelected(first + i);
    libraryItemAt(first + i);
    return;
  }
}

void BoBoReadActivity::searchLongPress(const int x, const int y) {
  if (searchQuery_.empty()) return;
  const int first = view_.page() * view_.perPage();
  for (int i = 0; i < BoBoSearchUi::kMaxItems; ++i) {
    if (!searchHits_.items[i].contains(x, y)) continue;
    haptic_feedback::touchAction(true);
    libraryMenu(first + i);
    return;
  }
}

void BoBoReadActivity::searchButtons() {
  using Button = MappedInputManager::Button;
  const bool results = !searchQuery_.empty();
  if (mappedInput.wasReleased(Button::Left)) {
    if (results && view_.turnPage(-1)) {
      searchFocus_ = std::min(searchFocus_, searchTargets() - 1);
      requestUpdate();
    } else {
      stepTab(-1);
    }
    return;
  }
  if (mappedInput.wasReleased(Button::Right)) {
    if (results && view_.turnPage(1)) {
      searchFocus_ = std::min(searchFocus_, searchTargets() - 1);
      requestUpdate();
    }
    return;
  }
  const bool up = mappedInput.wasReleased(Button::Up);
  const bool down = !up && mappedInput.wasReleased(Button::Down);
  if (up || down) {
    if (mappedInput.hasTouch()) {
      if (results && view_.turnPage(down ? 1 : -1)) requestUpdate();
      return;
    }
    const int n = searchTargets();
    const int next = searchFocus_ + (down ? 1 : -1);
    if (next >= n && results && view_.turnPage(1)) {
      searchFocus_ = 1;
    } else if (next < 1 && searchFocus_ >= 1 && results && view_.page() > 0 && view_.turnPage(-1)) {
      searchFocus_ = searchTargets() - 1;
    } else {
      searchFocus_ = std::clamp(next, 0, n - 1);
    }
    requestUpdate();
    return;
  }
  if (!mappedInput.wasReleased(Button::Confirm)) return;
  const bool held = mappedInput.getHeldTime() >= kHoldMs;
  if (searchFocus_ <= 0) {
    searchEdit();
    return;
  }
  if (!results) {
    int actions[BoBoSearchUi::kRows];
    const int n = searchRows(actions);
    if (searchFocus_ - 1 < n) searchAction(actions[searchFocus_ - 1]);
    return;
  }
  const int index = view_.page() * view_.perPage() + searchFocus_ - 1;
  if (index >= view_.count()) return;
  view_.setSelected(index);
  if (held)
    libraryMenu(index);
  else
    libraryItemAt(index);
}

void BoBoReadActivity::drawSearch() {
  BoBoSearchUi::Page page;
  page.titleFont = boboread::titleFont();
  page.title = tr(STR_WRUI_SEARCH);
  page.query = searchQuery_.c_str();
  page.hint = tr(STR_BOBOREAD_SEARCH_HINT);
  page.browseHeading = tr(STR_BOBOREAD_TAB_BROWSE);
  page.tabTop = tabTop();
  page.focus = mappedInput.hasTouch() ? -1 : searchFocus_;
  page.user = this;
  page.paintCover = [](void* user, const boboread::flat::Box& box, const int i) {
    auto& self = *static_cast<BoBoReadActivity*>(user);
    const size_t index = static_cast<size_t>(self.view_.page()) * self.view_.perPage() + i;
    const reading::ShelfItem* item = self.source_.item(index);
    return item && self.paintArt(box, i, *item);
  };
  if (searchQuery_.empty()) {
    int actions[BoBoSearchUi::kRows];
    page.rowCount = searchRows(actions);
    for (int i = 0; i < page.rowCount; ++i) {
      auto& row = page.rows[i];
      switch (actions[i]) {
        case kBrowseCard:
          row = {&icon_folder_30, tr(STR_BOBOREAD_ADD_BROWSE), nullptr};
          break;
        case kWifi:
          row = {&icon_wifi_30, tr(STR_BOBOREAD_ADD_WIFI), nullptr};
          break;
        case kUsb:
          row = {&icon_usb_30, tr(STR_BOBOREAD_ADD_USB), nullptr};
          break;
        default:
          row = {&icon_refresh_cw_30, tr(STR_BOBOREAD_RESCAN_LIBRARY), scanning_ ? tr(STR_BOBOREAD_SCANNING) : nullptr};
          break;
      }
    }
    searchHits_ = BoBoSearchUi::draw(renderer, page);
    return;
  }
  char found[48];
  snprintf(found, sizeof(found), tr(STR_BOBOREAD_FOUND_FMT), static_cast<unsigned>(view_.count()));
  page.found = found;
  std::vector<std::string> text;  // the visible rows' strings, alive until draw() returns
  char pageLabel[24] = "";
  if (view_.count() == 0) {
    page.message = tr(STR_BOBOREAD_FILTER_EMPTY);
  } else {
    const int per = std::min(view_.perPage(), BoBoSearchUi::kMaxItems);
    const size_t first = static_cast<size_t>(view_.page()) * view_.perPage();
    text.reserve(per * 3);
    int n = 0;
    for (; n < per; ++n) {
      const reading::ShelfItem* item = first + n < source_.count() ? source_.item(first + n) : nullptr;
      if (!item) break;
      char status[96];
      bookStatus(*item, first + n, status, sizeof(status));
      text.emplace_back(item->title.empty() ? tr(STR_RSTAT_UNTITLED) : item->title.c_str());
      text.emplace_back(item->author.c_str());
      text.emplace_back(status);
    }
    for (int i = 0; i < n; ++i)
      page.items[i] = {text[i * 3].c_str(), text[i * 3 + 1].c_str(), text[i * 3 + 2].c_str()};
    page.itemCount = n;
    if (view_.pageCount() > 1) {
      snprintf(pageLabel, sizeof(pageLabel), "%d / %d", view_.page() + 1, view_.pageCount());
      page.pageLabel = pageLabel;
    }
  }
  searchHits_ = BoBoSearchUi::draw(renderer, page);
}
