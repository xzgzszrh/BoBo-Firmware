#include "AppStoreActivity.h"

#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <I18n.h>
#include <Memory.h>
#include <SdPaths.h>

#include <algorithm>
#include <cstdio>
#include <utility>

#include "HapticFeedback.h"
#include "activities/apps/AppDetailActivity.h"
#include "activities/apps/AppStoreDetailActivity.h"
#include "activities/apps/StorePaging.h"
#include "activities/settings/BoBoAccountActivity.h"
#include "activities/util/ConfirmationActivity.h"
#include "apps/AppKind.h"
#include "apps/AppLauncher.h"
#include "apps/AppRegistry.h"
#include "apps/InstallTaskRunner.h"
#include "components/AppIconUi.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include "network/BoBoCloud.h"
#include "util/QrUtils.h"

namespace chrome = ui::chrome;

namespace {
constexpr int kTabsGap = ui::pick(10, 12);
constexpr int kTabsH = ui::pick(40, 50);
constexpr int kListGap = ui::pick(8, 10);
constexpr int kRowH = ui::pick(84, 104);
constexpr int kNoteH = ui::pick(96, 120);
constexpr int kSectionPad = ui::pick(16, 20);
constexpr int kDisc = ui::pick(56, 72);
constexpr int kTextGap = ui::pick(14, 18);
constexpr int kLineGap = ui::pick(2, 3);
constexpr int kPillH = ui::pick(34, 42);
constexpr int kPillMinW = ui::pick(64, 80);
constexpr int kPillSlack = ui::pick(8, 10);  // tap area around the pill
constexpr int kDotsH = ui::pick(24, 30);
constexpr int kRingGap = ui::pick(4, 5);
constexpr int kTabCount = 5;
// A 我的应用 row's review badge: padding around its text (chrome::pill keeps
// kGrid on each side of its label), gap after the title.
constexpr int kBadgePadX = chrome::kGrid;
constexpr int kBadgePadY = ui::pick(1, 2);
constexpr int kBadgeGap = ui::pick(6, 8);
// The 网页导入 card with its QR code (the address of the upload page).
constexpr int kWebOnH = ui::pick(150, 190);
}  // namespace

AppStoreActivity::AppStoreActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("AppStore", renderer, mappedInput) {}

AppStoreActivity::~AppStoreActivity() = default;

void AppStoreActivity::onEnter() {
  Activity::onEnter();
  {
    RenderLock stateLock;
    apps::registry().invalidate();  // pick up installs and removals made elsewhere
    apps::registry().list();
    session_.begin();
    layout();
  }
  requestUpdate();
}

void AppStoreActivity::onExit() {
  session_.end(renderer);
  import_.end();
  localApps_.clear();
  rows_.clear();
  rows_.shrink_to_fit();
  pageStart_.assign(1, 0);
  builtins_.clear();
  Activity::onExit();
}

// --- layout -------------------------------------------------------------------------

int AppStoreActivity::listTop() const {
  const auto& m = UITheme::getInstance().getMetrics();
  return m.topPadding + m.headerHeight + kTabsGap + kTabsH + kListGap;
}

int AppStoreActivity::listBottom() const {
  const auto& m = UITheme::getInstance().getMetrics();
  return renderer.getScreenHeight() - kDotsH - (mappedInput.hasTouch() ? 0 : m.buttonHintsHeight);
}

void AppStoreActivity::addBuiltins() {
  builtins_.clear();
  for (const auto& app : apps::registry().list())
    if (!app.installed() && app.builtin != apps::Builtin::Store) builtins_.push_back(app.id);
  if (builtins_.empty()) return;
  const int16_t sectionH = static_cast<int16_t>(renderer.getLineHeight(SMALL_FONT_ID) + kSectionPad);
  rows_.push_back(Row{Row::Kind::Section, kSystemSection, static_cast<int16_t>(builtins_.size()), 0, sectionH});
  for (size_t i = 0; i < builtins_.size(); ++i)
    rows_.push_back(Row{Row::Kind::Builtin, static_cast<int16_t>(i), 0, 0, static_cast<int16_t>(kRowH)});
}

void AppStoreActivity::addImportRows() {
  const int16_t sectionH = static_cast<int16_t>(renderer.getLineHeight(SMALL_FONT_ID) + kSectionPad);
  const bool on = import_.web() == AppImportSession::Web::On;
  rows_.push_back(Row{Row::Kind::Web, 0, 0, 0, static_cast<int16_t>(on ? kWebOnH : kRowH)});
  const auto& packages = import_.packages();
  rows_.push_back(Row{Row::Kind::Section, kImportSection, static_cast<int16_t>(packages.size()), 0, sectionH});
  if (!import_.scanned() || packages.empty()) {
    const Note note = import_.scanned() ? Note::ImportEmpty : Note::Scanning;
    rows_.push_back(Row{Row::Kind::Note, static_cast<int16_t>(note), 0, 0, static_cast<int16_t>(kNoteH)});
  }
  for (size_t i = 0; i < packages.size(); ++i)
    rows_.push_back(Row{Row::Kind::Package, static_cast<int16_t>(i), 0, 0, static_cast<int16_t>(kRowH)});
  localApps_.clear();
  for (const auto& app : apps::registry().list())
    if (app.installed() && app.localInstall) localApps_.push_back(app.id);
  if (localApps_.empty()) return;
  rows_.push_back(Row{Row::Kind::Section, kLocalSection, static_cast<int16_t>(localApps_.size()), 0, sectionH});
  for (size_t i = 0; i < localApps_.size(); ++i)
    rows_.push_back(Row{Row::Kind::Local, static_cast<int16_t>(i), 0, 0, static_cast<int16_t>(kRowH)});
}

void AppStoreActivity::addMineRows() {
  const int16_t sectionH = static_cast<int16_t>(renderer.getLineHeight(SMALL_FONT_ID) + kSectionPad);
  if (!session_.loaded()) {
    rows_.push_back(Row{Row::Kind::Note, static_cast<int16_t>(Note::Status), 0, 0, static_cast<int16_t>(kNoteH)});
  } else {
    const int first = session_.publishedCount();
    const int count = session_.mineCount();
    if (count > 0) {
      rows_.push_back(Row{Row::Kind::Section, kMineSection, static_cast<int16_t>(count), 0, sectionH});
      for (int i = 0; i < count; ++i)
        rows_.push_back(Row{Row::Kind::Mine, static_cast<int16_t>(first + i), 0, 0, static_cast<int16_t>(kRowH)});
    } else {
      // The cloud sends "mine" (maybe empty) to a bound device whose account has uploads.
      const Note note = session_.mineListed()       ? Note::MineNoneHere
                        : bobocloud::status().bound ? Note::MineEmpty
                                                    : Note::SignIn;
      rows_.push_back(Row{Row::Kind::Note, static_cast<int16_t>(note), 0, 0, static_cast<int16_t>(kNoteH)});
    }
    if (session_.mineSkipped() > 0)
      rows_.push_back(Row{Row::Kind::Note, static_cast<int16_t>(Note::MineSkipped), 0, 0, static_cast<int16_t>(kRowH)});
  }
  // Installed from 我的应用 but no longer listed (signed out, deleted on the website): still open, 应用信息, uninstall.
  localApps_.clear();
  for (const auto& app : apps::registry().list())
    if (app.installed() && app.mineInstall && session_.findMine(app.id.c_str()) < 0) localApps_.push_back(app.id);
  if (localApps_.empty()) return;
  rows_.push_back(Row{Row::Kind::Section, kMineLocalSection, static_cast<int16_t>(localApps_.size()), 0, sectionH});
  for (size_t i = 0; i < localApps_.size(); ++i)
    rows_.push_back(Row{Row::Kind::Local, static_cast<int16_t>(i), 0, 0, static_cast<int16_t>(kRowH)});
}

void AppStoreActivity::layout() {
  rows_.clear();
  const auto& catalog = session_.catalog();
  rows_.reserve(catalog.size() + 24);
  const int16_t sectionH = static_cast<int16_t>(renderer.getLineHeight(SMALL_FONT_ID) + kSectionPad);
  const auto app = [&](const size_t i) {
    rows_.push_back(Row{Row::Kind::App, static_cast<int16_t>(i), 0, 0, static_cast<int16_t>(kRowH)});
  };
  const auto note = [&](const Note n) {
    rows_.push_back(Row{Row::Kind::Note, static_cast<int16_t>(n), 0, 0, static_cast<int16_t>(kNoteH)});
  };
  const bool loaded = session_.loaded();
  // The published apps; the account's own ("mine") follow them in the catalog.
  const size_t published = static_cast<size_t>(session_.publishedCount());
  switch (tab_) {
    case Tab::Featured:
      if (!loaded)
        note(Note::Status);
      else if (published == 0)
        note(Note::Empty);
      for (size_t i = 0; loaded && i < published; ++i) app(i);
      addBuiltins();
      break;
    case Tab::Categories:
      if (!loaded) note(Note::Status);
      for (int c = 0; loaded && c < apps::categoryCount(); ++c) {
        int16_t count = 0;
        for (size_t i = 0; i < published; ++i) count += apps::categoryIndex(catalog[i].category.c_str()) == c ? 1 : 0;
        if (count == 0) continue;
        rows_.push_back(Row{Row::Kind::Section, static_cast<int16_t>(c), count, 0, sectionH});
        for (size_t i = 0; i < published; ++i)
          if (apps::categoryIndex(catalog[i].category.c_str()) == c) app(i);
      }
      addBuiltins();
      break;
    case Tab::Updates:
      if (!loaded) {
        note(Note::Status);
        break;
      }
      for (size_t i = 0; i < published; ++i)
        if (session_.hasUpdate(static_cast<int>(i))) app(i);
      if (rows_.empty()) note(Note::UpToDate);
      break;
    case Tab::Mine:
      addMineRows();
      break;
    case Tab::Import:
      addImportRows();
      break;
  }

  // Pages end on a whole row; a section heading keeps its first row with it.
  pageStart_.assign(1, 0);
  const int band = listBottom() - listTop();
  int y = 0;
  for (size_t i = 0; i < rows_.size(); ++i) {
    Row& row = rows_[i];
    const bool heading = row.kind == Row::Kind::Section;
    const int need = row.height + (heading && i + 1 < rows_.size() ? rows_[i + 1].height : 0);
    if (y > 0 && y + need > band) {
      pageStart_.push_back(static_cast<int>(i));
      y = 0;
    }
    row.y = static_cast<int16_t>(y);
    y += row.height;
  }
  page_ = std::clamp(page_, 0, static_cast<int>(pageStart_.size()) - 1);
  if (selected_ >= static_cast<int>(rows_.size())) selected_ = -1;
  showPage(page_);
}

int AppStoreActivity::pageEnd() const {
  return page_ + 1 < static_cast<int>(pageStart_.size()) ? pageStart_[page_ + 1] : static_cast<int>(rows_.size());
}

void AppStoreActivity::showPage(const int page) {
  page_ = std::clamp(page, 0, static_cast<int>(pageStart_.size()) - 1);
  int visible[24];
  int count = 0;
  for (int i = pageStart_[page_]; i < pageEnd() && count < 24; ++i)
    if (rows_[i].kind == Row::Kind::App || rows_[i].kind == Row::Kind::Mine) visible[count++] = rows_[i].index;
  session_.showIcons(visible, count);
}

void AppStoreActivity::selectTab(const int tab) {
  const int next = (tab + kTabCount) % kTabCount;
  if (next == static_cast<int>(tab_)) return;
  if (tab_ == Tab::Import) import_.stopWeb();  // the upload page lives on its tab only
  tab_ = static_cast<Tab>(next);
  if (tab_ == Tab::Import) {
    session_.connectForImport();
    import_.rescan();  // the card may have changed since
  }
  page_ = 0;
  selected_ = -1;
  layout();
  requestUpdate();
}

void AppStoreActivity::stepPage(const int direction) {
  const auto target = storepaging::step(static_cast<int>(tab_), page_, static_cast<int>(pageStart_.size()),
                                        kTabCount, direction);
  switch (target.kind) {
    case storepaging::Target::Kind::Page:
      showPage(target.value);
      break;
    case storepaging::Target::Kind::Tab:
      selectTab(target.value);
      if (target.toLastPage) showPage(static_cast<int>(pageStart_.size()) - 1);
      break;
    case storepaging::Target::Kind::None:
      return;
  }
  if (!mappedInput.hasTouch()) {
    // The cursor follows onto the page: its first row that is not a heading.
    selected_ = -1;
    for (int i = pageStart_[page_]; i < pageEnd(); ++i) {
      if (rows_[i].kind != Row::Kind::Section) {
        selected_ = i;
        break;
      }
    }
  }
  requestUpdate();
}

// --- input --------------------------------------------------------------------------

std::string AppStoreActivity::pillLabel(const Row& row) const {
  switch (row.kind) {
    case Row::Kind::App:
    case Row::Kind::Mine:
      return session_.actionLabel(row.index);
    case Row::Kind::Web:
      return import_.web() == AppImportSession::Web::On ? tr(STR_IMPORT_WEB_STOP) : tr(STR_IMPORT_WEB_START);
    case Row::Kind::Package: {
      const auto& pkg = import_.packages()[row.index];
      if (import_.installing() == row.index) {
        char text[48];
        snprintf(text, sizeof(text), tr(STR_IMPORT_INSTALLING_FMT), static_cast<unsigned>(import_.percent()));
        return text;
      }
      if (!pkg.ok()) return tr(STR_IMPORT_CANNOT);
      const apps::AppInfo* installed = apps::registry().find(pkg.id);
      if (!installed) return tr(STR_IMPORT_INSTALL);
      return apps::compareVersions(pkg.version.c_str(), installed->version.c_str()) > 0 ? tr(STR_STORE_UPDATE)
                                                                                           : tr(STR_IMPORT_REINSTALL);
    }
    default:
      return tr(STR_STORE3_OPEN);
  }
}

::Rect AppStoreActivity::pillRect(const Row& row, const int top) const {
  const auto& m = UITheme::getInstance().getMetrics();
  const std::string label = pillLabel(row);
  const int width = std::max(kPillMinW, chrome::pillWidth(renderer, SMALL_FONT_ID, label.c_str()));
  return ::Rect{renderer.getScreenWidth() - m.contentSidePadding - width, top + (row.height - kPillH) / 2, width,
                kPillH};
}

int AppStoreActivity::rowAt(const int x, const int y) const {
  const int top = listTop();
  for (int i = pageStart_[page_]; i < pageEnd(); ++i) {
    const Row& row = rows_[i];
    if (y >= top + row.y && y < top + row.y + row.height) return row.kind == Row::Kind::Section ? -1 : i;
  }
  return -1;
}

void AppStoreActivity::handleTap(const int x, const int y) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int tabsY = m.topPadding + m.headerHeight + kTabsGap;
  if (y >= tabsY - kTabsGap && y < tabsY + kTabsH + kListGap / 2) {
    const int left = m.contentSidePadding;
    const int width = renderer.getScreenWidth() - left * 2;
    if (x >= left && x < left + width) {
      haptic_feedback::touchAction();
      selectTab((x - left) * kTabCount / width);
    }
    return;
  }
  const int index = rowAt(x, y);
  if (index < 0) return;
  const Row& row = rows_[index];
  const ::Rect pill = pillRect(row, listTop() + row.y);
  const bool onPill = row.kind != Row::Kind::Note && row.kind != Row::Kind::Section && x >= pill.x - kPillSlack;
  haptic_feedback::touchAction();
  activate(row, onPill);
}

void AppStoreActivity::activate(const Row& row, const bool pill) {
  switch (row.kind) {
    case Row::Kind::Note:
      if (static_cast<Note>(row.index) == Note::Status && !session_.busy()) {
        session_.reload();
        layout();
        requestUpdate();
      } else if (static_cast<Note>(row.index) == Note::ImportEmpty) {
        import_.rescan();
      } else if (static_cast<Note>(row.index) == Note::SignIn) {
        openSignIn();
      } else if (static_cast<Note>(row.index) == Note::MineEmpty ||
                 static_cast<Note>(row.index) == Note::MineNoneHere) {
        session_.reload();  // uploaded on the website just now
        layout();
        requestUpdate();
      }
      return;
    case Row::Kind::Web:
    case Row::Kind::Package:
    case Row::Kind::Local:
      activateImport(row, pill);
      return;
    case Row::Kind::Builtin:
      if (pill)
        launch(builtins_[row.index]);
      else
        openDetail(builtins_[row.index], true);
      return;
    case Row::Kind::App:
    case Row::Kind::Mine: {
      const std::string id(session_.catalog()[row.index].id.c_str());
      if (!pill) {
        openDetail(id, false, row.kind == Row::Kind::Mine);
        return;
      }
      switch (session_.action(row.index)) {
        case AppStoreSession::Action::Get:
        case AppStoreSession::Action::Update:
          session_.install(row.index);
          requestUpdate();
          return;
        case AppStoreSession::Action::Open:
          launch(id);
          return;
        default:
          return;  // already on its way
      }
    }
    case Row::Kind::Section:
      return;
  }
}

void AppStoreActivity::activateImport(const Row& row, const bool pill) {
  switch (row.kind) {
    case Row::Kind::Web:
      if (import_.web() == AppImportSession::Web::On)
        import_.stopWeb();
      else
        import_.startWeb();
      layout();
      requestUpdate();
      return;
    case Row::Kind::Package: {
      if (import_.busy() || row.index >= static_cast<int>(import_.packages().size())) return;
      const auto& pkg = import_.packages()[row.index];
      // Button boards have no pill to aim at: Confirm installs.
      if ((pill || !mappedInput.hasTouch()) && pkg.ok())
        confirmInstall(row.index);
      else
        confirmDelete(row.index);  // shows what is wrong, or the summary
      return;
    }
    case Row::Kind::Local:
      if (row.index >= static_cast<int>(localApps_.size())) return;
      if (pill || !mappedInput.hasTouch())
        launch(localApps_[row.index]);
      else
        openInfo(localApps_[row.index]);
      return;
    default:
      return;
  }
}

int AppStoreActivity::packageIndex(const std::string& file) const {
  const auto& list = import_.packages();
  for (size_t i = 0; i < list.size(); ++i)
    if (list[i].file == file) return static_cast<int>(i);
  return -1;
}

void AppStoreActivity::confirmInstall(const int index) {
  const auto& pkg = import_.packages()[index];
  std::string subject = pkg.label();
  subject += " " + pkg.version;
  if (const apps::AppInfo* installed = apps::registry().find(pkg.id)) {
    char line[96];
    snprintf(line, sizeof(line), tr(STR_IMPORT_REPLACES_FMT), installed->version.c_str());
    subject += " · ";
    subject += line;
  }
  subject += " · ";
  subject += tr(STR_IMPORT_UNREVIEWED);
  // API 8: installing grants what it asks for (each can be switched off later in 应用信息).
  if (!pkg.permissions.empty()) {
    subject += " · ";
    subject += tr(STR_PERM_GRANTS_ON_INSTALL);
    for (size_t i = 0; i < pkg.permissions.size(); ++i) subject += (i ? "；" : "") + pkg.permissions[i];
  }
  const std::string file = pkg.file;
  auto confirm = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_IMPORT_CONFIRM_TITLE), subject);
  if (!confirm) return;
  startActivityForResult(std::move(confirm), [this, file](const ActivityResult& result) {
    RenderLock stateLock;
    if (!result.isCancelled) {
      const int i = packageIndex(file);
      if (i >= 0) import_.install(i);
    }
    layout();
    requestUpdate();
  });
}

void AppStoreActivity::confirmDelete(const int index) {
  const auto& pkg = import_.packages()[index];
  std::string subject = pkg.file + "：";
  if (pkg.ok()) {
    subject += tr(STR_IMPORT_READY);
  } else {
    for (size_t i = 0; i < pkg.problems.size(); ++i) subject += (i ? "；" : "") + pkg.problems[i];
  }
  const std::string file = pkg.file;
  auto confirm = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_IMPORT_DELETE_TITLE), subject);
  if (!confirm) return;
  startActivityForResult(std::move(confirm), [this, file](const ActivityResult& result) {
    RenderLock stateLock;
    if (!result.isCancelled) {
      const int i = packageIndex(file);
      if (i >= 0) import_.remove(i);
    }
    layout();
    requestUpdate();
  });
}

void AppStoreActivity::openInfo(const std::string& id) {
  auto info = makeUniqueNoThrow<AppDetailActivity>(renderer, mappedInput, id);
  if (!info) return;
  import_.stopWeb();
  startActivityForResult(std::move(info), [this](const ActivityResult&) {
    RenderLock stateLock;
    apps::registry().invalidate();  // uninstalled from 应用信息
    apps::registry().list();
    layout();
    requestUpdate();
  });
}

void AppStoreActivity::openSignIn() {
  auto account = makeUniqueNoThrow<BoBoAccountActivity>(renderer, mappedInput);
  if (!account) return;
  import_.stopWeb();
  startActivityForResult(std::move(account), [this](const ActivityResult&) {
    RenderLock stateLock;
    session_.reload();  // a newly bound account brings its own apps
    layout();
    requestUpdate();
  });
}

void AppStoreActivity::openDetail(const std::string& id, const bool builtin, const bool mine) {
  auto detail = makeUniqueNoThrow<AppStoreDetailActivity>(renderer, mappedInput, session_, id, builtin, mine);
  if (!detail) return;
  startActivityForResult(std::move(detail), [this](const ActivityResult&) {
    RenderLock stateLock;  // result handlers run unlocked; render() reads rows_ and the registry
    layout();
    requestUpdate();
  });
}

void AppStoreActivity::launch(const std::string& id) {
  const apps::AppInfo* info = apps::registry().find(id);
  if (!info) return;
  import_.stopWeb();  // nothing serves the upload page while another screen is on top
  auto screen = apps::makeAppActivity(*info, renderer, mappedInput);
  if (!screen) return;  // 传输 replaced the whole stack, or out of memory
  startActivityForResult(std::move(screen), [this](const ActivityResult&) {
    RenderLock stateLock;
    apps::registry().invalidate();  // the app may have removed itself
    apps::registry().list();
    layout();
    requestUpdate();
  });
}

void AppStoreActivity::moveSelection(const int direction) {
  const int count = static_cast<int>(rows_.size());
  int next = selected_ < 0 ? (direction > 0 ? pageStart_[page_] - 1 : pageEnd()) : selected_;
  do {
    next += direction;
  } while (next >= 0 && next < count && rows_[next].kind == Row::Kind::Section);
  if (next < 0 || next >= count) return;
  selected_ = next;
  for (int p = static_cast<int>(pageStart_.size()) - 1; p >= 0; --p) {
    if (pageStart_[p] <= selected_) {
      if (p != page_) showPage(p);
      break;
    }
  }
  requestUpdate();
}

void AppStoreActivity::loop() {
  RenderLock stateLock;  // render() reads rows_, the catalog and the registry
  if (session_.poll()) {
    layout();
    requestUpdate();
  }
  if (import_.poll()) {
    layout();
    requestUpdate();
  }
  using Button = MappedInputManager::Button;
  if (mappedInput.wasReleased(Button::Back)) {
    finish();
    return;
  }
  int x = 0, y = 0;
  if (mappedInput.wasScreenTapped(x, y)) {
    handleTap(x, y);
    return;
  }
  switch (mappedInput.wasSwipe()) {
    case MappedInputManager::SwipeDir::Up:
      if (page_ + 1 < static_cast<int>(pageStart_.size())) {
        showPage(page_ + 1);
        requestUpdate();
      }
      return;
    case MappedInputManager::SwipeDir::Down:
      if (page_ > 0) {
        showPage(page_ - 1);
        requestUpdate();
      }
      return;
    case MappedInputManager::SwipeDir::Left:
      stepPage(1);
      return;
    case MappedInputManager::SwipeDir::Right:
      stepPage(-1);
      return;
    default:
      break;
  }
  if (mappedInput.wasReleased(Button::Left)) {
    selectTab(static_cast<int>(tab_) - 1);
    return;
  }
  if (mappedInput.wasReleased(Button::Right)) {
    selectTab(static_cast<int>(tab_) + 1);
    return;
  }
  const bool up = mappedInput.wasReleased(Button::Up);
  const bool down = !up && mappedInput.wasReleased(Button::Down);
  if (mappedInput.hasTouch()) {
    // The side keys are the page keys: they step like a horizontal swipe.
    if (up || down) stepPage(down ? 1 : -1);
    return;
  }
  if (up || down) moveSelection(down ? 1 : -1);
  if (mappedInput.wasReleased(Button::Confirm) && selected_ >= 0 && selected_ < static_cast<int>(rows_.size()))
    activate(rows_[selected_], false);
}

// --- render -------------------------------------------------------------------------

void AppStoreActivity::drawTabs() {
  const auto& m = UITheme::getInstance().getMetrics();
  char updates[32];
  const int pending = session_.loaded() ? session_.updateCount() : 0;
  if (pending > 0)
    snprintf(updates, sizeof(updates), tr(STR_STORE3_TAB_UPDATES_FMT), pending);
  else
    snprintf(updates, sizeof(updates), "%s", tr(STR_STORE3_TAB_UPDATES));
  const char* labels[kTabCount] = {tr(STR_STORE3_TAB_FEATURED), tr(STR_STORE3_TAB_CATEGORIES), updates,
                                   tr(STR_STORE3_TAB_MINE), tr(STR_STORE3_TAB_IMPORT)};
  const int left = m.contentSidePadding;
  const ::Rect rect{left, m.topPadding + m.headerHeight + kTabsGap, renderer.getScreenWidth() - left * 2, kTabsH};
  chrome::segmented(renderer, rect, nullptr, kTabCount, static_cast<int>(tab_), UI_10_FONT_ID);
  // Five segments are narrow: a label too wide for UI_10 takes the small font before it is cut.
  for (int i = 0; i < kTabCount; ++i) {
    const ::Rect seg = chrome::segmentRect(rect, kTabCount, i);
    const int room = std::max(0, seg.width - chrome::kGrid);
    const int font = renderer.getTextWidth(UI_10_FONT_ID, labels[i]) <= room ? UI_10_FONT_ID : SMALL_FONT_ID;
    const auto text = renderer.truncatedText(font, labels[i], room);
    const int textW = renderer.getTextWidth(font, text.c_str());
    renderer.drawText(font, seg.x + (seg.width - textW) / 2, chrome::textTop(renderer, font, seg.y, seg.height),
                      text.c_str(), i != static_cast<int>(tab_));
  }
}

void AppStoreActivity::drawTextBlock(const int x, const int centerY, const int width, const char* title,
                                     const char* line2, const char* line3, const char* badge, const char* kind) {
  const int titleH = renderer.getLineHeight(UI_10_FONT_ID);
  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  const bool has2 = line2 && *line2;
  const bool has3 = line3 && *line3;
  const int total = titleH + (has2 ? kLineGap + smallH : 0) + (has3 ? kLineGap + smallH : 0);
  int y = centerY - total / 2;
  const auto tagWidth = [&](const char* text) {
    return text && *text ? renderer.getTextWidth(SMALL_FONT_ID, text) + kBadgePadX * 2 : 0;
  };
  const int kindW = tagWidth(kind);
  const int badgeW = tagWidth(badge);
  const int tagsW = (kindW ? kindW + kBadgeGap : 0) + (badgeW ? badgeW + kBadgeGap : 0);
  const auto fittedTitle = renderer.truncatedText(UI_10_FONT_ID, title, std::max(0, width - tagsW));
  renderer.drawText(UI_10_FONT_ID, x, y, fittedTitle.c_str());
  const int badgeH = std::min(titleH, smallH + kBadgePadY * 2);
  int tagX = x + renderer.getTextWidth(UI_10_FONT_ID, fittedTitle.c_str()) + kBadgeGap;
  for (const auto& [text, tagW] : {std::pair<const char*, int>{kind, kindW}, std::pair<const char*, int>{badge, badgeW}}) {
    if (!tagW) continue;
    chrome::pill(renderer, ::Rect{tagX, y + (titleH - badgeH) / 2, tagW, badgeH}, SMALL_FONT_ID, text, false,
                 chrome::kHairline);
    tagX += tagW + kBadgeGap;
  }
  y += titleH + kLineGap;
  for (const char* line : {has2 ? line2 : nullptr, has3 ? line3 : nullptr}) {
    if (!line) continue;
    const auto fitted = renderer.truncatedText(SMALL_FONT_ID, line, width);
    renderer.drawText(SMALL_FONT_ID, x, y, fitted.c_str());
    y += smallH + kLineGap;
  }
}

void AppStoreActivity::drawRow(const Row& row, const int top, const bool focused, const bool rule) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int side = m.contentSidePadding;
  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  if (focused)
    renderer.drawRoundedRect(side - kRingGap * 2, top + kRingGap, w - 2 * (side - kRingGap * 2), row.height - kRingGap * 2,
                             chrome::kStroke, chrome::kSmallRadius, true);

  switch (row.kind) {
    case Row::Kind::Section: {
      char label[96];
      char folder[64];
      snprintf(folder, sizeof(folder), tr(STR_IMPORT_SD_SECTION_FMT), sdpaths::kAppImportDir);
      const char* name = row.index == kSystemSection      ? tr(STR_STORE3_SYSTEM_APPS)
                         : row.index == kImportSection    ? folder
                         : row.index == kLocalSection     ? tr(STR_IMPORT_LOCAL_SECTION)
                         : row.index == kMineSection      ? tr(STR_MINE_SECTION)
                         : row.index == kMineLocalSection ? tr(STR_MINE_LOCAL_SECTION)
                                                          : apps::categoryLabel(apps::categorySlug(row.index));
      snprintf(label, sizeof(label), "%s  %d", name, row.count);
      const int ly = top + row.height - smallH - kSectionPad / 3;
      chrome::sectionLabel(renderer, side, ly, label);
      const int ruleX = side + chrome::sectionLabelWidth(renderer, label) + chrome::kGrid;
      chrome::rule(renderer, ruleX, ly + smallH / 2, w - side - ruleX);
      return;
    }
    case Row::Kind::Note: {
      const ::Rect box{side, top + kRingGap, w - side * 2, row.height - kRingGap * 2};
      renderer.drawRoundedRect(box.x, box.y, box.width, box.height, chrome::kHairline, chrome::kCardRadius, true);
      const Note note = static_cast<Note>(row.index);
      char skipped[128];
      snprintf(skipped, sizeof(skipped), tr(STR_MINE_SKIPPED_FMT), session_.mineSkipped());
      const char* text = note == Note::Empty         ? tr(STR_STORE_EMPTY)
                         : note == Note::UpToDate    ? tr(STR_STORE3_UP_TO_DATE)
                         : note == Note::ImportEmpty ? tr(STR_IMPORT_EMPTY)
                         : note == Note::Scanning    ? tr(STR_IMPORT_SCANNING)
                         : note == Note::SignIn      ? tr(STR_MINE_SIGN_IN)
                         : note == Note::MineEmpty   ? tr(STR_MINE_EMPTY)
                         : note == Note::MineNoneHere ? tr(STR_MINE_NONE_HERE)
                         : note == Note::MineSkipped ? skipped
                         : session_.status().empty() ? tr(STR_STORE3_LOADING)
                                                     : session_.status().c_str();
      const auto lines = renderer.wrappedText(UI_10_FONT_ID, text, box.width - chrome::kGrid * 4, 3);
      const int lineH = renderer.getLineHeight(UI_10_FONT_ID);
      int y = box.y + (box.height - lineH * static_cast<int>(lines.size())) / 2;
      for (const auto& line : lines) {
        const int lw = renderer.getTextWidth(UI_10_FONT_ID, line.c_str());
        renderer.drawText(UI_10_FONT_ID, box.x + (box.width - lw) / 2, y, line.c_str());
        y += lineH;
      }
      return;
    }
    case Row::Kind::Web:
      drawWebRow(row, top);
      return;
    case Row::Kind::App:
    case Row::Kind::Builtin:
    case Row::Kind::Package:
    case Row::Kind::Local:
    case Row::Kind::Mine:
      break;
  }

  const int cy = top + row.height / 2;
  const std::string label = pillLabel(row);
  const ::Rect pill = pillRect(row, top);
  const int textX = side + kDisc + kTextGap;
  const int textW = pill.x - kTextGap - textX;
  if (row.kind == Row::Kind::App) {
    const auto& app = session_.catalog()[row.index];
    appicon::drawDisc(renderer, app.label(), nullptr, session_.icon(row.index), side + kDisc / 2, cy, kDisc, false);
    const auto action = session_.action(row.index);
    chrome::pill(renderer, pill, SMALL_FONT_ID, label.c_str(),
                 action == AppStoreSession::Action::Get || action == AppStoreSession::Action::Update);
    std::string meta;
    if (const char* failure = session_.failure(row.index)) {
      meta = failure;
    } else {
      meta = apps::categoryLabel(app.category.c_str(), app.categoryLabel.c_str());
      meta += " · ";
      meta += apps::sizeText(app.size);
    }
    drawTextBlock(textX, cy, textW, app.label(), app.summary.empty() ? app.description.c_str() : app.summary.c_str(),
                  meta.c_str(), nullptr, apps::appKindLabel(apps::appKind(false, app.light)));
  } else if (row.kind == Row::Kind::Mine) {
    // 我的应用: name and version with the review badge, the summary, then what is installed and the size.
    const auto& app = session_.catalog()[row.index];
    appicon::drawDisc(renderer, app.label(), nullptr, session_.icon(row.index), side + kDisc / 2, cy, kDisc, false);
    const auto action = session_.action(row.index);
    chrome::pill(renderer, pill, SMALL_FONT_ID, label.c_str(),
                 action == AppStoreSession::Action::Get || action == AppStoreSession::Action::Update);
    std::string title = app.label();
    if (!app.version.empty()) title += std::string("  ") + app.version.c_str();
    std::string meta;
    if (const char* failure = session_.failure(row.index)) {
      meta = failure;
    } else {
      if (const apps::AppInfo* installed = apps::registry().find(std::string(app.id.c_str()))) {
        char line[64];
        snprintf(line, sizeof(line), tr(STR_IMPORT_INSTALLED_FMT), installed->version.c_str());
        meta = line;
      } else {
        meta = apps::categoryLabel(app.category.c_str(), app.categoryLabel.c_str());
      }
      meta += " · ";
      meta += apps::sizeText(app.size);
    }
    // 新 before the review badge: installed by install_app and not opened since.
    const char* review = apps::mineStatusLabel(app.status);
    std::string badge = review ? review : "";
    if (apps::installtask::isNew(app.id.c_str()) && apps::registry().find(std::string(app.id.c_str())))
      badge = std::string(tr(STR_STORE_NEW_TAG)) + (review ? " · " : "") + badge;
    drawTextBlock(textX, cy, textW, title.c_str(),
                  app.summary.empty() ? app.description.c_str() : app.summary.c_str(), meta.c_str(), badge.c_str(),
                  apps::appKindLabel(apps::appKind(false, app.light)));
  } else if (row.kind == Row::Kind::Package) {
    const auto& pkg = import_.packages()[row.index];
    appicon::drawDisc(renderer, pkg.label(), nullptr, nullptr, side + kDisc / 2, cy, kDisc, false);
    chrome::pill(renderer, pill, SMALL_FONT_ID, label.c_str(), pkg.ok() && import_.installing() != row.index);
    std::string title = pkg.label();
    if (!pkg.version.empty()) title += "  " + pkg.version;
    const std::string where = pkg.file + " · " + apps::sizeText(pkg.packageBytes);
    std::string verdict;
    if (const char* failure = import_.failure(row.index)) {
      verdict = failure;
    } else if (!pkg.ok()) {
      verdict = pkg.problems.front();
    } else {
      verdict = tr(STR_IMPORT_READY);
      verdict += " · " + apps::sizeText(pkg.installBytes);
      if (const apps::AppInfo* installed = apps::registry().find(pkg.id)) {
        char line[64];
        snprintf(line, sizeof(line), tr(STR_IMPORT_INSTALLED_FMT), installed->version.c_str());
        verdict += " · ";
        verdict += line;
      }
    }
    drawTextBlock(textX, cy, textW, title.c_str(), where.c_str(), verdict.c_str(), nullptr,
                  pkg.ok() ? apps::appKindLabel(apps::appKind(false, pkg.hasLua)) : nullptr);
  } else if (row.kind == Row::Kind::Local) {
    const apps::AppInfo* info = apps::registry().find(localApps_[row.index]);
    if (!info) return;
    appicon::drawDisc(renderer, info->label(), nullptr, nullptr, side + kDisc / 2, cy, kDisc, false);
    chrome::pill(renderer, pill, SMALL_FONT_ID, label.c_str(), false);
    const std::string title = std::string(info->label()) + "  " + info->version;
    const std::string meta =
        std::string(info->mineInstall ? tr(STR_APP_SOURCE_MINE) : tr(STR_APP_SOURCE_LOCAL)) + " · " + info->id;
    drawTextBlock(textX, cy, textW, title.c_str(), meta.c_str(), nullptr, nullptr,
                  apps::appKindLabel(apps::appKind(false, info->light())));
  } else {
    const apps::AppInfo* info = apps::registry().find(builtins_[row.index]);
    if (!info) return;
    const apps::BuiltinAbout about = apps::builtinAbout(info->id);
    appicon::drawDisc(renderer, info->label(), appicon::builtinGlyph(info->builtin), nullptr, side + kDisc / 2, cy,
                      kDisc, false);
    chrome::pill(renderer, pill, SMALL_FONT_ID, label.c_str(), false);
    std::string meta = tr(STR_STORE3_SYSTEM_APPS);
    if (*about.category) {
      meta += " · ";
      meta += apps::categoryLabel(about.category);
    }
    drawTextBlock(textX, cy, textW, info->label(), *about.description ? about.description : info->description.c_str(),
                  meta.c_str());
  }
  if (rule) chrome::rule(renderer, textX, top + row.height - chrome::kHairline, w - side - textX);
}

void AppStoreActivity::drawWebRow(const Row& row, const int top) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int side = m.contentSidePadding;
  const bool on = import_.web() == AppImportSession::Web::On;
  const std::string label = pillLabel(row);
  const ::Rect pill = pillRect(row, top);
  chrome::pill(renderer, pill, SMALL_FONT_ID, label.c_str(), !on);
  const int cy = top + row.height / 2;
  int textX = side + kDisc + kTextGap;
  if (on) {
    const int q = row.height - kRingGap * 4;
    QrUtils::drawQrCode(renderer, ::Rect{side, top + kRingGap * 2, q, q}, import_.url());
    textX = side + q + kTextGap;
  } else {
    appicon::drawDisc(renderer, tr(STR_IMPORT_WEB_TITLE), nullptr, nullptr, side + kDisc / 2, cy, kDisc, false);
  }
  const char* title = on ? tr(STR_IMPORT_WEB_ON_TITLE) : tr(STR_IMPORT_WEB_TITLE);
  const char* line2 = tr(STR_IMPORT_WEB_HINT);
  const char* line3 = nullptr;
  switch (import_.web()) {
    case AppImportSession::Web::On:
      line2 = import_.url().c_str();
      line3 = tr(STR_IMPORT_WEB_ON_HINT);
      break;
    case AppImportSession::Web::NoWifi:
      line2 = tr(STR_IMPORT_WEB_NO_WIFI);
      break;
    case AppImportSession::Web::Failed:
      line2 = tr(STR_IMPORT_WEB_FAILED);
      break;
    case AppImportSession::Web::Off:
      break;
  }
  drawTextBlock(textX, cy, pill.x - kTextGap - textX, title, line2, line3);
}

void AppStoreActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  GUI.drawHeader(renderer, ::Rect{0, m.topPadding, w, m.headerHeight}, tr(STR_APP_STORE), nullptr, true);
  drawTabs();

  const int top = listTop();
  const int end = pageEnd();
  const bool cursor = !mappedInput.hasTouch();
  for (int i = pageStart_[page_]; i < end; ++i) {
    const Row& row = rows_[i];
    const bool next = i + 1 < end && rows_[i + 1].kind != Row::Kind::Section;
    const bool listRow = row.kind == Row::Kind::App || row.kind == Row::Kind::Builtin ||
                         row.kind == Row::Kind::Package || row.kind == Row::Kind::Local ||
                         row.kind == Row::Kind::Mine;
    drawRow(row, top + row.y, cursor && selected_ == i, listRow && next);
  }

  chrome::pageDots(renderer, ::Rect{0, listBottom(), w, kDotsH}, static_cast<int>(pageStart_.size()), page_);
  if (cursor) {
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_SELECT), tr(STR_DIR_LEFT), tr(STR_DIR_RIGHT));
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
