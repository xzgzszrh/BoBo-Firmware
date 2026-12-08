#include "WeReadMeActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <bobo/net_wifi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "CrossPointSettings.h"
#include "HapticFeedback.h"
#include <bobo/net.h>
#include "WeReadAccountActivity.h"
#include "WeReadCoverUi.h"
#include "WeReadHeaderAction.h"
#include "WeReadReadingSync.h"
#include "WeReadStorageActivity.h"
#include "WeReadStyle.h"
#include "WeReadTabBar.h"
#include "WifiConfirmActivity.h"
#include "activities/ActivityResult.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/settings/BoBoAccountActivity.h"
#include "activities/settings/SettingsActivity.h"
#include "components/BraunKeys.h"
#include "components/HeaderBackTapTarget.h"
#include "components/MainTabBarHelper.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "components/WeReadProgressDialog.h"
#include "components/WeReadTypography.h"
#include "components/icons/avatar.h"
#include "components/icons/listIcons.h"
#include "components/icons/weReadMeIcons.h"
#include "fontIds.h"
#include "network/BoBoCloud.h"

namespace {
constexpr int kSide = ui::pick(28, 36);
// 我's margin: the tab bar's, so the row icons line up with its first tab.
constexpr int kMainSide = ui::pick(24, 32);
constexpr int kAvatarSize = ui::pick(68, 86);
constexpr int kAvatarIconSize = ui::kIconPx;  // AvatarIcon is a fixed-size bitmap
// Reading-stats rows that open the ranking and reading-profile pages.
constexpr int kDetailRowHeight = ui::pick(72, 90);
// Bottom band of the ranking page: left half pages back, right half forward.
constexpr int kPagerHeight = ui::pick(64, 80);

void duration(char* out, size_t capacity, uint32_t seconds) {
  snprintf(out, capacity, tr(STR_WR_DURATION_FMT), static_cast<unsigned>(seconds / 3600),
           static_cast<unsigned>(seconds / 60 % 60));
}
}  // namespace

WeReadMeActivity::WeReadMeActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, bool statisticsOnly)
    : Activity("WeReadMe", renderer, mappedInput), statisticsOnly_(statisticsOnly) {}

void WeReadMeActivity::onEnter() {
  Activity::onEnter();
  {
    RenderLock lock;
    wrui::attach(renderer);
  }
  subMenu_ = statisticsOnly_ ? SubMenu::ReadingStats : SubMenu::Main;
  selectedIndex_ = 0;
  loadAccountState();
  if (SETTINGS.wereadNetworkMode == CrossPointSettings::WEREAD_NETWORK_ONLINE &&
      WeReadSkill::Client::getInstance().isAvailable() && !hasStats_)
    syncPending_ = true;
  requestUpdate();
}

void WeReadMeActivity::onExit() {
  HeaderActionTapTarget::clear();
  HeaderBackTapTarget::clear();
  Activity::onExit();
}

void WeReadMeActivity::loadAccountState() {
  session_ = {};
  signedIn_ = WeReadStore::loadSession(session_) && session_.valid();

  hasStats_ = WeReadSkill::Client::getInstance().loadCachedStats(stats_) && stats_.valid;
}

void WeReadMeActivity::syncPersonalData() {
  if (syncActive_ || syncPending_) return;
  syncJob_ = WeReadBackground::Job::Stats;
  offlineApproved_ = false;
  if (SETTINGS.wereadNetworkMode != CrossPointSettings::WEREAD_NETWORK_ONLINE) {
    auto confirm = makeUniqueNoThrow<WifiConfirmActivity>(renderer, mappedInput);
    if (!confirm) return;
    startActivityForResult(std::move(confirm), [this](const ActivityResult& result) {
      if (!result.isCancelled) {
        offlineApproved_ = SETTINGS.wereadNetworkMode != CrossPointSettings::WEREAD_NETWORK_ONLINE;
        syncPending_ = true;
        requestUpdate();
      }
    });
    return;
  }
  syncPending_ = true;
  requestUpdate();
}

void WeReadMeActivity::pollSync() {
  auto& worker = WeReadBackground::instance();
  if (syncActive_ && workerGeneration_ != worker.generation()) {
    syncActive_ = false;
    status_ = nullptr;
  }
  if (syncActive_ && !worker.busy() && worker.ready()) {
    std::vector<WeReadSkill::RecommendBook> books;
    std::vector<WeReadSkill::SearchResultItem> results;
    auto fresh = makeUniqueNoThrow<WeReadSkill::Stats>();
    if (!fresh) return;
    if (worker.take(books, results, *fresh)) {
      stats_ = std::move(*fresh);
      hasStats_ = stats_.valid;
      signedIn_ = WeReadStore::loadSession(session_) && session_.valid();
      status_ = stats_.monthValid && stats_.weekValid ? nullptr : tr(STR_WR_PARTIAL_STATS);
    } else {
      status_ = WeReadSkill::failureText();
    }
    syncActive_ = false;
    requestUpdate();
  }
  if (syncPending_ && !worker.busy()) {
    syncActive_ = worker.start(syncJob_, {}, syncJob_ == WeReadBackground::Job::ReadingSync ? 1 : 0, nullptr,
                               offlineApproved_);
    if (syncActive_) workerGeneration_ = worker.generation();
    syncPending_ = false;
    status_ = syncActive_ ? tr(STR_LOADING) : WeReadSkill::failureText();
    requestUpdate();
  }
}

void WeReadMeActivity::activateMainRow(int index) {
  if (index < 0 || index >= int(MainRow::Count)) return;
  if (MainRow(index) == MainRow::ReadingStats) {
    subMenu_ = SubMenu::ReadingStats;
    rankingPage_ = 0;
    requestUpdate();
    return;
  }
  if (MainRow(index) == MainRow::Home) {
    activityManager.goHome();
    return;
  }
  if (MainRow(index) == MainRow::Account) {
    auto account = makeUniqueNoThrow<WeReadAccountActivity>(renderer, mappedInput);
    if (account)
      startActivityForResult(std::move(account), [this](const ActivityResult&) {
        loadAccountState();
        requestUpdate();
      });
    return;
  }
  // The shared settings pages (设置 › 阅读, 设置 › 微信读书) and the books/cache screen.
  std::unique_ptr<Activity> page;
  if (MainRow(index) == MainRow::StorageManager)
    page = makeUniqueNoThrow<WeReadStorageActivity>(renderer, mappedInput);
  else
    page = makeUniqueNoThrow<SettingsActivity>(
        renderer, mappedInput,
        MainRow(index) == MainRow::ReadingSettings ? SettingPage::Reading : SettingPage::WeRead);
  if (page) startActivityForResult(std::move(page), [this](const ActivityResult&) { requestUpdate(); });
}

void WeReadMeActivity::loop() {
  RenderLock stateLock;
  pollSync();
  if (subMenu_ == SubMenu::ReadingStats || subMenu_ == SubMenu::ReadingRanking ||
      subMenu_ == SubMenu::ReadingPreferences) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      if (statisticsOnly_ && subMenu_ == SubMenu::ReadingStats) {
        finish();
        return;
      }
      subMenu_ = subMenu_ == SubMenu::ReadingStats ? SubMenu::Main : SubMenu::ReadingStats;
      requestUpdate();
      return;
    }
    int x = 0, y = 0;
    const bool tap = mappedInput.wasScreenTapped(x, y);
    if (subMenu_ == SubMenu::ReadingStats) {
      if (tap && y >= detailsRowY_ && y < detailsRowY_ + 2 * kDetailRowHeight) {
        subMenu_ = y < detailsRowY_ + kDetailRowHeight ? SubMenu::ReadingRanking : SubMenu::ReadingPreferences;
        rankingPage_ = 0;
        haptic_feedback::touchAction();
        requestUpdate();
      }
    } else if (subMenu_ == SubMenu::ReadingRanking) {
      const bool touchNext = tap && y > renderer.getScreenHeight() - kPagerHeight && x > renderer.getScreenWidth() / 2;
      const bool touchPrevious =
          tap && y > renderer.getScreenHeight() - kPagerHeight && x < renderer.getScreenWidth() / 2;
      const bool next = mappedInput.wasReleased(MappedInputManager::Button::Down) || touchNext;
      const bool previous = mappedInput.wasReleased(MappedInputManager::Button::Up) || touchPrevious;
      if (next || previous) {
        int count = 0;
        for (const auto& book : stats_.longest)
          if (!book.title.empty()) ++count;
        const int previousPage = rankingPage_;
        rankingPage_ =
            std::clamp(rankingPage_ + (next ? 1 : -1), 0, std::max(0, (count - 1) / std::max(1, detailsRows_)));
        if ((next ? touchNext : touchPrevious) && rankingPage_ != previousPage) haptic_feedback::touchAction();
        requestUpdate();
      }
    }
    return;
  }
  if (subMenu_ == SubMenu::Main) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      if (statisticsOnly_)
        finish();
      else
        activityManager.goToWeRead(WeReadTab::Shelf);
      return;
    }

    int tx = 0, ty = 0;
    if (mappedInput.wasScreenTapped(tx, ty)) {
      const int w = renderer.getScreenWidth();

      // 0. Header sync icon touch
      if (HeaderActionTapTarget::contains(tx, ty) || WeReadHeaderAction::contains(w, tx, ty)) {
        syncPersonalData();
        return;
      }

      // 1. Bottom tab bar touch
      int pageDelta = 0;
      if (WeReadTabBar::handleTap(renderer, tx, ty, WeReadTab::Me, pageDelta)) return;

      // 2. Profile card: the 微信读书 account (QR login, sign out)
      if (ty >= profileY_ && ty < profileY_ + profileH_ && (w <= renderer.getScreenHeight() || tx < w / 2)) {
        haptic_feedback::touchAction();
        activateMainRow(static_cast<int>(MainRow::Account));
        return;
      }

      // 3. Main Menu items touch
      if (ty >= menuStartY_ && ty < menuStartY_ + static_cast<int>(MainRow::Count) * menuRowH_ &&
          (w <= renderer.getScreenHeight() || tx >= w / 2)) {
        const int row = (ty - menuStartY_) / menuRowH_;
        if (row >= 0 && row < static_cast<int>(MainRow::Count)) {
          selectedIndex_ = row;
          haptic_feedback::touchAction();
          activateMainRow(row);
          return;
        }
      }
    }

    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      activateMainRow(selectedIndex_);
      return;
    }

    buttonNavigator_.onNext([this] {
      selectedIndex_ = (selectedIndex_ + 1) % static_cast<int>(MainRow::Count);
      requestUpdate();
    });
    buttonNavigator_.onPrevious([this] {
      selectedIndex_ = (selectedIndex_ - 1 + static_cast<int>(MainRow::Count)) % static_cast<int>(MainRow::Count);
      requestUpdate();
    });
  }
}

void WeReadMeActivity::renderMain(const Rect&) {
  // After the official 我: the reader's name, the lifetime reading time, then
  // circle-framed rows.
  const int w = renderer.getScreenWidth(), side = kMainSide, column = w - side * 2;
  int y = wrui::drawStatus(renderer) + ui::pick(14, 20);
  profileY_ = y;
  const int nameFont = wrui::displayFont() ? wrui::displayFont() : UI_12_FONT_ID;
  const char* name = !stats_.nickname.empty() ? stats_.nickname.c_str()
                     : signedIn_              ? tr(STR_APP_WEREAD)
                                              : tr(STR_WEREAD_ME_SIGNED_OUT);
  wrui::drawBold(renderer, nameFont, side, y, renderer.truncatedText(nameFont, name, column).c_str());
  y += renderer.getLineHeight(nameFont) + ui::pick(8, 12);

  // 累计阅读 6 小时 27 分钟: small bold words, large bold numbers, one baseline.
  char hours[16], minutes[8];
  snprintf(hours, sizeof(hours), hasStats_ ? "%u" : "--", static_cast<unsigned>(stats_.totalReadTime / 3600));
  snprintf(minutes, sizeof(minutes), hasStats_ ? "%u" : "--", static_cast<unsigned>(stats_.totalReadTime / 60 % 60));
  struct Run {
    const char* text;
    bool large;
  };
  const Run runs[] = {{tr(STR_WR_LIFETIME), false}, {" ", false},    {hours, true},
                      {tr(STR_WRUI_HOURS), false},  {minutes, true}, {tr(STR_WRUI_MINUTES), false}};
  const int bigAscent = renderer.getFontAscenderSize(UI_12_FONT_ID);
  const int smallAscent = renderer.getFontAscenderSize(UI_10_FONT_ID);
  int x = side;
  for (const auto& run : runs) {
    const int font = run.large ? UI_12_FONT_ID : UI_10_FONT_ID;
    renderer.drawText(font, x, y + (run.large ? 0 : bigAscent - smallAscent), run.text, true, EpdFontFamily::BOLD);
    x += renderer.getTextWidth(font, run.text, EpdFontFamily::BOLD) + ui::pick(3, 4);
  }
  y += renderer.getLineHeight(UI_12_FONT_ID) + ui::pick(4, 6);
  char detail[96];
  snprintf(detail, sizeof(detail), tr(STR_WRUI_MONTH_FMT), static_cast<unsigned>(stats_.monthReadTime / 3600),
           static_cast<unsigned>(stats_.monthReadTime / 60 % 60), static_cast<unsigned>(stats_.readDays));
  if (hasStats_) renderer.drawText(SMALL_FONT_ID, side, y, detail);
  if (status_) renderer.drawText(SMALL_FONT_ID, side, y, status_);
  y += renderer.getLineHeight(SMALL_FONT_ID) + ui::pick(14, 20);
  profileH_ = y - profileY_;
  ui::chrome::rule(renderer, side, y, column, 1);

  struct Item {
    const freeink::Icon* icon;
    const char* title;
    const char* hint;
  };
  const Item items[] = {
      {&icon_wrme_account, tr(STR_WEREAD_ACCOUNT_TITLE),
       signedIn_ ? tr(STR_WR_ACCOUNT_CONNECTED) : tr(STR_WR_ACCOUNT_HINT)},
      {&icon_wrme_stats, tr(STR_HUB_STATS), tr(STR_HUB_STATS_HINT)},
      {&icon_wrme_reading, tr(STR_HUB_READING), tr(STR_HUB_READING_HINT)},
      {&icon_wrme_storage, tr(STR_HUB_DOWNLOADS), tr(STR_HUB_DOWNLOADS_HINT)},
      {&icon_wrme_sync, tr(STR_CFG_SYNC_TITLE), tr(STR_SET3_WEREAD_HINT)},
      {&icon_wrme_home, tr(STR_GO_HOME_BUTTON), tr(STR_WRUI_HOME_HINT)},
  };
  static_assert(sizeof(items) / sizeof(items[0]) == static_cast<size_t>(MainRow::Count));
  menuStartY_ = y;
  menuRowH_ = ui::pick(88, 116);
  // Lucide row glyphs (weReadMeIcons.h), no ring; the text column starts after them.
  const int icon = ui::pick(28, 36);
  const int textX = side + icon + ui::pick(18, 22);
  const int titleH = renderer.getLineHeight(UI_12_FONT_ID), hintH = renderer.getLineHeight(UI_10_FONT_ID);
  for (int i = 0; i < static_cast<int>(MainRow::Count); ++i) {
    const int top = menuStartY_ + i * menuRowH_;
    const int textY = top + (menuRowH_ - titleH - hintH - ui::pick(2, 4)) / 2;
    // The glyph's optical centre on the middle of the title and hint.
    const auto& glyph = *items[i].icon;
    ui::keys::drawBits(renderer, glyph.bits, glyph.w, glyph.h, side,
                       textY + (titleH + ui::pick(4, 6) + hintH) / 2 - glyph.opticalCenterY, true);
    renderer.drawText(UI_12_FONT_ID, textX, textY, items[i].title, true, EpdFontFamily::BOLD);
    renderer.drawText(
        UI_10_FONT_ID, textX, textY + titleH + ui::pick(4, 6),
        renderer.truncatedText(UI_10_FONT_ID, items[i].hint, w - side - textX - ui::pick(24, 30)).c_str());
    wrui::chevronRight(renderer, w - side, top + menuRowH_ / 2);
    ui::chrome::rule(renderer, side, top + menuRowH_ - 1, column, 1);
    if (!mappedInput.hasTouch() && i == selectedIndex_)
      renderer.fillRect(side - ui::pick(10, 12), top + (menuRowH_ - ui::pick(26, 32)) / 2, ui::pick(3, 4),
                        ui::pick(26, 32));
  }
  WeReadTabBar::draw(renderer, WeReadTab::Me, false, false);
}

void WeReadMeActivity::renderReadingData(const Rect& content) {
  const int w = renderer.getScreenWidth(), h = renderer.getScreenHeight(), side = kSide;
  const auto& m = UITheme::getInstance().getMetrics();
  const char* title = subMenu_ == SubMenu::ReadingRanking       ? tr(STR_WR_MOST_READ)
                      : subMenu_ == SubMenu::ReadingPreferences ? tr(STR_WR_READING_PROFILE)
                                                                : tr(STR_ME_READING_STATS);
  GUI.drawHeader(renderer, Rect{0, m.topPadding, w, m.headerHeight}, title, nullptr, true);
  int y = content.y + ui::pick(24, 30);
  auto text = [&](int font, int x, int yy, int width, const char* value, bool bold = false) {
    const auto style = bold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    renderer.drawText(font, x, yy, renderer.truncatedText(font, value, width, style).c_str(), true, style);
  };
  char value[96];
  if (subMenu_ == SubMenu::ReadingRanking) {
    // Rows per page follow the screen height.
    constexpr int kRankRowHeight = ui::pick(104, 130);
    constexpr int kRankIndent = ui::pick(48, 60);
    detailsRows_ = std::max(1, (h - y - ui::pick(70, 88)) / kRankRowHeight);
    int count = 0;
    for (const auto& book : stats_.longest)
      if (!book.title.empty()) ++count;
    const int titleLineH = renderer.getLineHeight(UI_10_FONT_ID) + ui::sz(2);
    for (int row = 0; row < detailsRows_; ++row) {
      const size_t index = rankingPage_ * detailsRows_ + row;
      if (index >= stats_.longest.size() || stats_.longest[index].title.empty()) break;
      const auto& book = stats_.longest[index];
      snprintf(value, sizeof(value), "%u", unsigned(index + 1));
      text(UI_12_FONT_ID, side, y, kRankIndent - ui::pick(12, 14), value, true);
      const auto lines = wrapReadingText(renderer, UI_10_FONT_ID, book.title, w - side * 2 - kRankIndent, 2);
      for (size_t j = 0; j < lines.size(); ++j)
        renderer.drawText(UI_10_FONT_ID, side + kRankIndent, y + j * titleLineH, lines[j].c_str());
      duration(value, sizeof(value), book.seconds);
      text(SMALL_FONT_ID, side + kRankIndent, y + ui::pick(60, 76), w - side * 2 - kRankIndent, value);
      renderer.drawLine(side, y + ui::pick(92, 116), w - side, y + ui::pick(92, 116), ui::pick(1, 2), true);
      y += kRankRowHeight;
    }
    if (!count) text(UI_10_FONT_ID, side, y, w - side * 2, tr(STR_WR_NO_RANKING));
    snprintf(value, sizeof(value), "<    %u / %u    >", unsigned(rankingPage_ + 1),
             unsigned(std::max(1, (count + detailsRows_ - 1) / detailsRows_)));
    renderer.drawCenteredText(SMALL_FONT_ID, h - ui::pick(42, 52), value);
    return;
  }
  if (subMenu_ == SubMenu::ReadingPreferences) {
    const char* labels[] = {tr(STR_ME_CATEGORIES), tr(STR_ME_AUTHORS), tr(STR_ME_READING_HABITS)};
    const char* values[] = {stats_.preferCategory.c_str(), stats_.preferAuthor.c_str(), stats_.preferTime.c_str()};
    for (int i = 0; i < 3; ++i) {
      text(SMALL_FONT_ID, side, y, w - side * 2, labels[i]);
      y += ui::pick(32, 40);
      const auto lines = wrapReadingText(renderer, UI_10_FONT_ID, values[i][0] ? values[i] : tr(STR_WR_NO_PREFERENCE),
                                         w - side * 2, 3);
      for (const auto& line : lines) {
        renderer.drawText(UI_10_FONT_ID, side, y, line.c_str());
        y += ui::pick(28, 36);
      }
      y += ui::pick(30, 38);
    }
    return;
  }
  // Landscape keeps the two headline metrics tight to leave room for the detail rows.
  const bool compact = h < ui::pick(600, 750);
  const int metricHeight = compact ? ui::pick(65, 82) : ui::pick(94, 118);
  const char* labels[] = {tr(STR_WR_LIFETIME), tr(STR_WR_THIS_MONTH)};
  const uint32_t seconds[] = {stats_.totalReadTime, stats_.monthReadTime};
  for (int i = 0; i < 2; ++i) {
    text(SMALL_FONT_ID, side, y, w / 2, labels[i]);
    duration(value, sizeof(value), seconds[i]);
    text(UI_12_FONT_ID, side, y + ui::pick(28, 36), w * 2 / 3 - side, value, true);
    snprintf(value, sizeof(value), tr(STR_WR_DAYS_FMT), unsigned(i ? stats_.monthReadDays : stats_.readDays));
    text(UI_10_FONT_ID, w * 2 / 3, y + ui::pick(30, 38), w / 3 - side, value);
    y += metricHeight;
  }
  snprintf(value, sizeof(value), tr(STR_WR_SUMMARY_FMT), stats_.readCount.empty() ? "--" : stats_.readCount.c_str(),
           stats_.finishedCount.empty() ? "--" : stats_.finishedCount.c_str(),
           stats_.notesText.empty() ? "--" : stats_.notesText.c_str());
  text(SMALL_FONT_ID, side, y, w - side * 2, value);
  y += ui::pick(36, 46);
  text(SMALL_FONT_ID, side, y, w - side * 2,
       stats_.rankText.empty() ? tr(STR_WR_RANK_UNAVAILABLE) : stats_.rankText.c_str());
  detailsRowY_ = std::max(y + ui::pick(48, 60), h - ui::pick(36, 46) - 2 * kDetailRowHeight);
  const char* rows[] = {tr(STR_WR_MOST_READ), tr(STR_WR_READING_PROFILE)};
  const int rowTextY = (kDetailRowHeight - renderer.getLineHeight(UI_10_FONT_ID)) / 2;
  for (int i = 0; i < 2; ++i) {
    int yy = detailsRowY_ + i * kDetailRowHeight;
    renderer.drawLine(side, yy, w - side, yy, ui::pick(1, 2), true);
    text(UI_10_FONT_ID, side, yy + rowTextY, w - side * 2 - ui::pick(24, 30), rows[i]);
    if (ui::chrome::braun())
      ui::chrome::chevron(renderer, w - side, yy + kDetailRowHeight / 2);
    else
      text(UI_10_FONT_ID, w - side - ui::pick(12, 16), yy + rowTextY, ui::pick(16, 20), ">");
  }
}

void WeReadMeActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int top = metrics.topPadding + metrics.headerHeight;
  const int bottom = renderer.getScreenHeight() - metrics.buttonHintsHeight;
  const Rect content{0, top, renderer.getScreenWidth(), bottom - top};

  switch (subMenu_) {
    case SubMenu::Main:
      renderMain(content);
      break;
    case SubMenu::ReadingStats:
    case SubMenu::ReadingRanking:
    case SubMenu::ReadingPreferences:
      renderReadingData(content);
      break;
  }

  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
