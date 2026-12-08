// BoBo阅读's 设置 page (pushed over 主页 by its round button): 阅读设置 (the
// shared 阅读 settings page), KOReader 同步, the 书库 settings of
// SettingPage::BoBoRead (also a card on the web settings page), 存储, and 关于
// at the end. Section names over hairline rows, values right-aligned before
// the chevron.

#include <GfxRenderer.h>
#include <I18n.h>
#include <bobo/log.h>
#include <cstdint>
#include <string>
#include <tuple>
#include <utility>
#include <vector>
#include <Memory.h>

#include <algorithm>
#include <cstdio>
#include <variant>

#include "BoBoReadActivity.h"
#include "BoBoReadKOReader.h"
#include "BoBoReadUi.h"
#include "BoBoVersion.h"
#include "CrossPointSettings.h"
#include "activities/settings/SettingsActivity.h"
#include "activities/util/ConfirmationActivity.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "fontIds.h"
#include "reading/BookStatusStore.h"
#include "reading/ChoiceActivity.h"
#include "reading/LibraryEvents.h"
#include "reading/LibraryScanner.h"

namespace chrome = ui::chrome;

namespace {
constexpr int kRowH = ui::pick(62, 78);
constexpr int kSectionH = ui::pick(40, 50);
constexpr int kRingGap = ui::pick(4, 5);
constexpr int kTextGap = ui::pick(14, 18);
constexpr int kValueGap = ui::pick(12, 15);

constexpr StrId kSections[3] = {StrId::STR_BOBOREAD_SEC_READING, StrId::STR_BOBOREAD_TAB_SHELF,
                                StrId::STR_BOBOREAD_SEC_STORAGE};
constexpr StrId kSortLabels[4] = {StrId::STR_BOBOREAD_SORT_RECENT, StrId::STR_BOBOREAD_SORT_TITLE,
                                  StrId::STR_BOBOREAD_AUTHOR, StrId::STR_BOBOREAD_SORT_ADDED};
}  // namespace

void BoBoReadActivity::layoutSettings() {
  rows_.clear();
  rows_.reserve(14);
  const auto section = [this](const int index) {
    rows_.push_back(Row{Row::Kind::Section, static_cast<int16_t>(index), 0, static_cast<int16_t>(kSectionH)});
  };
  const auto setting = [this](const SettingRow row) {
    rows_.push_back(Row{Row::Kind::Setting, static_cast<int16_t>(row), 0, static_cast<int16_t>(kRowH)});
  };
  section(0);
  setting(SettingRow::ReadingSettings);
  setting(SettingRow::DailyGoal);
  setting(SettingRow::YearGoal);
  setting(SettingRow::KOReader);
  section(1);
  setting(SettingRow::Scope);
  setting(SettingRow::AutoScan);
  setting(SettingRow::ShowHidden);
  setting(SettingRow::DefaultSort);
  setting(SettingRow::View);
  section(2);
  setting(SettingRow::Rebuild);
  setting(SettingRow::ClearCache);
  setting(SettingRow::About);
  paginate(contentBottom() - rowsTop(Tab::Settings));
  refreshKOReaderStatus();
  if (rowSelected_ < 0 && !mappedInput.hasTouch()) rowsStep(1);
}

void BoBoReadActivity::refreshKOReaderStatus() {
  koreaderAvailable_ = boboread::koreaderAvailable();
  koreaderStatus_ = boboread::koreaderStatus();
}

// The second line under a row's title.
std::string BoBoReadActivity::settingSubtitle(const SettingRow row) const {
  switch (row) {
    case SettingRow::ReadingSettings:
      return tr(STR_BOBOREAD_READING_SETTINGS_HINT);
    case SettingRow::KOReader:
      return tr(STR_BOBOREAD_KO_HINT);
    case SettingRow::AutoScan:
      return tr(STR_BOBOREAD_AUTO_SCAN_HINT);
    case SettingRow::ShowHidden:
      return tr(STR_BOBOREAD_SHOW_HIDDEN_HINT);
    case SettingRow::Rebuild:
      return scanning_ ? tr(STR_BOBOREAD_SCANNING) : tr(STR_BOBOREAD_REBUILD_HINT);
    case SettingRow::ClearCache:
      return tr(STR_BOBOREAD_CLEAR_CACHE_HINT);
    case SettingRow::About: {
      char line[96];
      snprintf(line, sizeof(line), tr(STR_BOBOREAD_ABOUT_LINE_FMT), BOBO_FIRMWARE_VERSION,
               static_cast<unsigned>(source_.bookCount()));
      return line;
    }
    default:
      return "";
  }
}

// The current value, right-aligned before the chevron.
std::string BoBoReadActivity::settingValue(const SettingRow row) const {
  switch (row) {
    case SettingRow::KOReader:
      return koreaderStatus_;
    case SettingRow::Scope: {
      const std::string root = reading::libraryRoot();
      return root == "/" ? std::string(tr(STR_BOBOREAD_SCOPE_CARD)) : root;
    }
    case SettingRow::DefaultSort:
      return I18N.get(kSortLabels[std::min<uint8_t>(SETTINGS.boboReadSort, 3)]);
    case SettingRow::View:
      return SETTINGS.boboReadView == 1 ? tr(STR_BOBOREAD_VIEW_LIST) : tr(STR_BOBOREAD_VIEW_GRID);
    case SettingRow::DailyGoal: {
      char line[32];
      snprintf(line, sizeof(line), tr(STR_BOBOREAD_MINUTES_FMT),
               static_cast<int>(boboread::goal::minutesOf(SETTINGS.readingGoalMinutes)));
      return line;
    }
    case SettingRow::YearGoal: {
      char line[32];
      snprintf(line, sizeof(line), tr(STR_BOBOREAD_BOOKS_FMT),
               static_cast<unsigned>(boboread::goal::yearOf(SETTINGS.yearlyBookGoal)));
      return line;
    }
    default:
      return "";
  }
}

void BoBoReadActivity::settingActivate(const SettingRow row) {
  switch (row) {
    case SettingRow::ReadingSettings: {
      auto page = makeUniqueNoThrow<SettingsActivity>(renderer, mappedInput, SettingPage::Reading);
      if (!page) return;
      startActivityForResult(std::move(page), [this](const ActivityResult&) {
        RenderLock lock;
        updateLayout();
        view_.invalidatePrepared();
        layoutSettings();
      });
      return;
    }
    case SettingRow::KOReader:
      openKOReader();
      return;
    case SettingRow::Scope:
      chooseScope();
      return;
    case SettingRow::AutoScan:
      SETTINGS.boboReadAutoScan = SETTINGS.boboReadAutoScan ? 0 : 1;
      SETTINGS.saveToFile();
      requestUpdate();
      return;
    case SettingRow::ShowHidden:
      SETTINGS.boboReadShowHidden = SETTINGS.boboReadShowHidden ? 0 : 1;
      SETTINGS.saveToFile();
      requestUpdate();
      return;
    case SettingRow::DefaultSort:
      chooseSort();
      return;
    case SettingRow::View:
      toggleView();
      return;
    case SettingRow::Rebuild:
      confirmRebuild();
      return;
    case SettingRow::ClearCache:
      confirmClearCache();
      return;
    case SettingRow::About:
      showAbout();
      return;
    case SettingRow::DailyGoal:
      chooseDailyGoal();
      return;
    case SettingRow::YearGoal:
      chooseYearGoal();
      return;
  }
}

void BoBoReadActivity::openKOReader() {
  auto screen = boboread::koreaderSettings(renderer, mappedInput);
  if (!screen) {
    showMessage(tr(STR_BOBOREAD_KOREADER), tr(STR_BOBOREAD_KO_UNAVAILABLE));
    return;
  }
  startActivityForResult(std::move(screen), [this](const ActivityResult&) {
    RenderLock lock;
    refreshKOReaderStatus();
  });
}

void BoBoReadActivity::chooseScope() {
  std::vector<std::string> options;
  options.reserve(2);
  options.emplace_back(tr(STR_BOBOREAD_SCOPE_CARD));
  options.emplace_back(tr(STR_BOBOREAD_PICK_FOLDER));
  const int current = reading::libraryRoot() == "/" ? 0 : 1;
  auto menu = makeUniqueNoThrow<ChoiceActivity>(renderer, mappedInput, tr(STR_BOBOREAD_SCOPE), settingValue(SettingRow::Scope),
                                                std::move(options), current);
  if (!menu) return;
  startActivityForResult(std::move(menu), [this](const ActivityResult& result) {
    if (result.isCancelled || !std::holds_alternative<MenuResult>(result.data)) return;
    const int action = std::get<MenuResult>(result.data).action;
    RenderLock lock;
    if (action == 0) {
      if (SETTINGS.boboReadScope != 0) {
        SETTINGS.boboReadScope = 0;
        SETTINGS.saveToFile();
        startScan();
      }
      layoutSettings();
      return;
    }
    if (action != 1) return;
    // 浏览 in folder-choosing mode, starting at the current library folder.
    picking_ = true;
    browseDir_ = reading::libraryRoot();
    tab_ = Tab::Browse;
    loadBrowse();
  });
}

void BoBoReadActivity::confirmRebuild() {
  auto confirm = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_BOBOREAD_REBUILD),
                                                         tr(STR_BOBOREAD_REBUILD_CONFIRM));
  if (!confirm) return;
  startActivityForResult(std::move(confirm), [this](const ActivityResult& result) {
    if (result.isCancelled) return;
    RenderLock lock;
    startScan(/*fresh=*/true);
  });
}

void BoBoReadActivity::confirmClearCache() {
  auto confirm = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_BOBOREAD_CLEAR_CACHE),
                                                         tr(STR_BOBOREAD_CLEAR_CACHE_CONFIRM));
  if (!confirm) return;
  startActivityForResult(std::move(confirm), [this](const ActivityResult& result) {
    if (result.isCancelled) return;
    RenderLock lock;
    // Runs on the pass after its toast is on screen (runJob).
    job_ = Job::ClearCache;
    busyDrawn_.store(false);
  });
}

void BoBoReadActivity::showAbout() {
  char text[512];
  snprintf(text, sizeof(text), tr(STR_BOBOREAD_ABOUT_FMT), static_cast<unsigned>(source_.bookCount()),
           source_.readingCount(), source_.finishedCount());
  showMessage(tr(STR_BOBOREAD_ABOUT), text);
}

void BoBoReadActivity::drawSettingRow(const SettingRow row, const int top, const int height, const bool focused,
                                      const bool rule) {
  static constexpr StrId kTitles[] = {
      StrId::STR_BOBOREAD_READING_SETTINGS, StrId::STR_BOBOREAD_KOREADER,     StrId::STR_BOBOREAD_SCOPE,
      StrId::STR_BOBOREAD_AUTO_SCAN,        StrId::STR_BOBOREAD_SHOW_HIDDEN,  StrId::STR_BOBOREAD_DEFAULT_SORT,
      StrId::STR_BOBOREAD_VIEW,             StrId::STR_BOBOREAD_REBUILD,      StrId::STR_BOBOREAD_CLEAR_CACHE,
      StrId::STR_BOBOREAD_ABOUT,            StrId::STR_BOBOREAD_DAILY_GOAL,   StrId::STR_BOBOREAD_YEARLY_GOAL,
  };
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int side = m.contentSidePadding;
  if (focused)
    renderer.drawRoundedRect(side - kRingGap * 2, top + kRingGap, w - 2 * (side - kRingGap * 2), height - kRingGap * 2,
                             chrome::kStroke, chrome::kSmallRadius, true);
  const int cy = top + height / 2;
  const bool toggle = row == SettingRow::AutoScan || row == SettingRow::ShowHidden;
  int accessoryW = chrome::kChevronWidth;
  if (toggle) {
    const bool on = row == SettingRow::AutoScan ? SETTINGS.boboReadAutoScan : SETTINGS.boboReadShowHidden;
    boboread::drawToggle(renderer, w - side, cy, on);
    accessoryW = boboread::kToggleW;
  } else {
    chrome::chevron(renderer, w - side, cy);
  }
  int textRight = w - side - accessoryW - kTextGap;
  const std::string value = settingValue(row);
  if (!value.empty()) {
    const auto text = renderer.truncatedText(SMALL_FONT_ID, value.c_str(), (w - side * 2) * 9 / 20);
    const int vw = renderer.getTextWidth(SMALL_FONT_ID, text.c_str());
    const int vx = w - side - accessoryW - kValueGap - vw;
    renderer.drawText(SMALL_FONT_ID, vx, chrome::textTop(renderer, SMALL_FONT_ID, top, height), text.c_str());
    textRight = vx - kTextGap;
  }
  const int textW = textRight - side;
  const std::string subtitle = settingSubtitle(row);
  const int titleH = renderer.getLineHeight(UI_10_FONT_ID);
  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  const int gap = ui::pick(2, 3);
  const int y = top + (height - titleH - (subtitle.empty() ? 0 : smallH + gap)) / 2;
  renderer.drawText(UI_10_FONT_ID, side, y,
                    renderer.truncatedText(UI_10_FONT_ID, I18N.get(kTitles[static_cast<int>(row)]), textW).c_str());
  if (!subtitle.empty())
    renderer.drawText(SMALL_FONT_ID, side, y + titleH + gap,
                      renderer.truncatedText(SMALL_FONT_ID, subtitle.c_str(), textW).c_str());
  if (rule) chrome::rule(renderer, side, top + height - chrome::kHairline, w - side * 2);
}

void BoBoReadActivity::drawSettings() {
  drawHead(tr(STR_BOBOREAD_TAB_SETTINGS), nullptr);
  const int top = rowsTop(Tab::Settings);
  const int end = rowsPageEnd();
  const bool cursor = !mappedInput.hasTouch();
  for (int i = pageStart_[rowsPage_]; i < end; ++i) {
    const Row& row = rows_[i];
    if (row.kind == Row::Kind::Section) {
      drawSection(I18N.get(kSections[std::clamp<int>(row.index, 0, 2)]), top + row.y, row.height);
      continue;
    }
    if (row.kind != Row::Kind::Setting) continue;
    const auto setting = static_cast<SettingRow>(row.index);
    drawSettingRow(setting, top + row.y, row.height, cursor && rowSelected_ == i, i + 1 < end);
  }
  drawPager(static_cast<int>(pageStart_.size()), rowsPage_);
}
