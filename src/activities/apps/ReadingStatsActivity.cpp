#include "ReadingStatsActivity.h"

#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <I18n.h>
#include <bobo/log.h>
#include <cstdint>
#include <utility>
#include <Memory.h>

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <string>

#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "activities/settings/BoBoAccountActivity.h"
#include "apps/AppPermissions.h"
#include "apps/AppRegistry.h"
#include "components/MePageUi.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include "util/TimeUtils.h"

namespace chrome = ui::chrome;
using readingstats::kChartDays;

namespace {

constexpr int kTopGap = ui::pick(12, 15);
constexpr int kTabsW = ui::pick(240, 300);
constexpr int kTabsH = ui::pick(40, 50);
constexpr int kSectionGap = ui::pick(18, 22);
constexpr int kGap = ui::pick(6, 8);
constexpr int kStatLabelGap = ui::pick(8, 10);
constexpr int kStatInset = ui::pick(18, 22);
constexpr int kUnitGap = ui::pick(4, 5);
constexpr int kRangeW = ui::pick(140, 176);
constexpr int kRangeH = ui::pick(32, 40);
constexpr int kDailyMinH = ui::pick(120, 150);
constexpr int kHoursMinH = ui::pick(64, 80);
constexpr int kWeekBarMax = ui::pick(32, 40);
constexpr int kMinBar = ui::pick(2, 3);
constexpr int kRowH = ui::pick(66, 82);
constexpr int kRankW = ui::pick(40, 50);
constexpr int kBookBarH = ui::pick(6, 8);
constexpr int kPagerH = ui::pick(40, 50);
constexpr int kPillGap = ui::pick(12, 15);
constexpr int kFooterGap = ui::pick(10, 12);

int lineH(const GfxRenderer& r, const int font) { return r.getLineHeight(font); }

// A duration as a numeral and its unit: minutes under an hour, then hours (one decimal under ten).
void durationParts(const uint32_t seconds, char (&value)[12], const char*& unit) {
  const unsigned minutes = seconds / 60;
  if (minutes < 60) {
    snprintf(value, sizeof(value), "%u", minutes);
    unit = tr(STR_ME_UNIT_MINUTES);
  } else if (minutes < 600) {
    snprintf(value, sizeof(value), "%u.%u", minutes / 60, (minutes % 60) / 6);
    unit = tr(STR_ME_UNIT_HOURS);
  } else {
    snprintf(value, sizeof(value), "%u", minutes / 60);
    unit = tr(STR_ME_UNIT_HOURS);
  }
}

// "11月18日" (or "11/18") of a local day number.
std::string dayText(const int32_t day) {
  int y = 0, m = 0, d = 0;
  readingstats::civilFromDays(day, y, m, d);
  char text[24];
  snprintf(text, sizeof(text), tr(STR_RSTAT_DATE_FMT), m, d);
  return text;
}

void centeredText(const GfxRenderer& r, const int font, const int cx, const int y, const char* text,
                  const EpdFontFamily::Style style = EpdFontFamily::REGULAR) {
  r.drawText(font, cx - r.getTextWidth(font, text, style) / 2, y, text, true, style);
}

}  // namespace

ReadingStatsActivity::ReadingStatsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("ReadingStats", renderer, mappedInput) {}

void ReadingStatsActivity::onEnter() {
  Activity::onEnter();
  {
    RenderLock lock;
    targets_.reserve(8);
    tab_ = Tab::Overview;
    page_ = 0;
    reload();
  }
  requestUpdate();
}

void ReadingStatsActivity::onExit() {
  data_.reset();
  targets_.clear();
  targets_.shrink_to_fit();
  Activity::onExit();
}

void ReadingStatsActivity::reload() {
  if (!data_) data_ = makeUniqueNoThrow<readingstats::Detail>();
  if (!data_) {
    LOG_ERR("RSTAT", "OOM: detail");
    return;
  }
  readingstats::detail(*data_);
  appIds_.clear();
  appNames_.clear();
  for (const auto& app : apps::registry().list()) {
    if (!app.installed() || !(app.permissions & apps::perms::kReadingStats)) continue;
    appIds_.push_back(app.id);
    appNames_.emplace_back(app.label());
  }
}

std::string ReadingStatsActivity::appNameOf(const char* key) const {
  const std::string id = readingstats::appOfBookKey(key, appIds_.data(), appIds_.size());
  for (size_t i = 0; i < appIds_.size(); ++i)
    if (appIds_[i] == id) return appNames_[i];
  return "";
}

void ReadingStatsActivity::addTarget(const Rect& rect, const Action action) {
  Target t;
  t.rect = rect;
  t.action = action;
  targets_.push_back(t);
}

void ReadingStatsActivity::act(const Action action) {
  switch (action) {
    case Action::Overview:
      tab_ = Tab::Overview;
      break;
    case Action::Books:
      tab_ = Tab::Books;
      break;
    case Action::Week:
      month_ = false;
      break;
    case Action::Month:
      month_ = true;
      break;
    case Action::Prev:
      page_ = std::max(0, page_ - 1);
      break;
    case Action::Next:
      page_ = std::min(pages_ - 1, page_ + 1);
      break;
    case Action::SignIn: {
      auto page = makeUniqueNoThrow<BoBoAccountActivity>(renderer, mappedInput);
      if (!page) return;
      startActivityForResult(std::move(page), [this](const ActivityResult&) {
        RenderLock lock;  // result handlers run unlocked; render() reads data_
        reload();
        requestUpdate();
      });
      return;
    }
    case Action::None:
      return;
  }
  requestUpdate();
}

void ReadingStatsActivity::loop() {
  using Button = MappedInputManager::Button;
  if (mappedInput.wasReleased(Button::Back)) {
    finish();
    return;
  }
  int x = 0, y = 0;
  if (mappedInput.wasScreenTapped(x, y)) {
    for (auto it = targets_.rbegin(); it != targets_.rend(); ++it) {
      const Rect& r = it->rect;
      if (x < r.x || x >= r.x + r.width || y < r.y || y >= r.y + r.height) continue;
      haptic_feedback::touchAction();
      act(it->action);
      break;
    }
    return;
  }
  if (!data_ || !data_->signedIn) {
    if (mappedInput.wasReleased(Button::Confirm)) act(Action::SignIn);
    return;
  }
  // Left / Right: the tabs. Up / Down / Confirm: 7 or 30 days, or the book pages.
  if (mappedInput.wasReleased(Button::Left)) {
    if (tab_ != Tab::Overview) act(Action::Overview);
  } else if (mappedInput.wasReleased(Button::Right)) {
    if (tab_ != Tab::Books) act(Action::Books);
  } else if (tab_ == Tab::Overview) {
    if (mappedInput.wasReleased(Button::Up) || mappedInput.wasReleased(Button::Down) ||
        mappedInput.wasReleased(Button::Confirm))
      act(month_ ? Action::Week : Action::Month);
  } else if (mappedInput.wasReleased(Button::Up)) {
    if (page_ > 0) act(Action::Prev);
  } else if (mappedInput.wasReleased(Button::Down)) {
    if (page_ + 1 < pages_) act(Action::Next);
  } else if (mappedInput.wasReleased(Button::Confirm) && pages_ > 1) {
    page_ = (page_ + 1) % pages_;
    requestUpdate();
  }
}

int ReadingStatsActivity::contentTop() const {
  const auto& m = UITheme::getInstance().getMetrics();
  return m.topPadding + m.headerHeight;
}

// Above the footer line (and the button hints on boards without touch).
int ReadingStatsActivity::contentBottom() const {
  const auto& m = UITheme::getInstance().getMetrics();
  const int hints = mappedInput.hasTouch() ? 0 : m.buttonHintsHeight;
  return renderer.getScreenHeight() - hints - kFooterGap - lineH(renderer, SMALL_FONT_ID) - kFooterGap;
}

int ReadingStatsActivity::drawTabs(const int y) {
  const int w = renderer.getScreenWidth();
  const Rect rect{(w - kTabsW) / 2, y, kTabsW, kTabsH};
  const char* labels[] = {tr(STR_RSTAT_TAB_OVERVIEW), tr(STR_RSTAT_TAB_BOOKS)};
  chrome::segmented(renderer, rect, labels, 2, tab_ == Tab::Overview ? 0 : 1, UI_10_FONT_ID);
  addTarget(chrome::segmentRect(rect, 2, 0), Action::Overview);
  addTarget(chrome::segmentRect(rect, 2, 1), Action::Books);
  return y + kTabsH + kSectionGap;
}

void ReadingStatsActivity::drawSignedOut(int y) {
  const int w = renderer.getScreenWidth();
  const int titleH = lineH(renderer, UI_12_FONT_ID);
  const int smallH = lineH(renderer, SMALL_FONT_ID);
  y += (contentBottom() - y) / 4;
  centeredText(renderer, UI_12_FONT_ID, w / 2, y, tr(STR_RSTAT_SIGN_IN), EpdFontFamily::BOLD);
  y += titleH + kGap * 2;
  centeredText(renderer, SMALL_FONT_ID, w / 2, y, tr(STR_RSTAT_SIGN_IN_HINT_1));
  y += smallH + kGap;
  centeredText(renderer, SMALL_FONT_ID, w / 2, y, tr(STR_RSTAT_SIGN_IN_HINT_2));
  y += smallH + kSectionGap * 2;
  const char* label = tr(STR_RSTAT_SIGN_IN_BUTTON);
  const int pw = std::max(chrome::kTouch * 3, chrome::pillWidth(renderer, UI_10_FONT_ID, label));
  const Rect pill{(w - pw) / 2, y, pw, kPagerH};
  chrome::pill(renderer, pill, UI_10_FONT_ID, label, true);
  addTarget(Rect{pill.x - kGap, pill.y - kGap, pill.width + kGap * 2, pill.height + kGap * 2}, Action::SignIn);
}

// 今日 / 本周 / 累计 as thin numerals with their units, labels under them.
int ReadingStatsActivity::drawTotals(const int y) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int side = m.contentSidePadding;
  const int column = renderer.getScreenWidth() - side * 2;
  const int colW = column / 3;
  const int font = meui::statFont();
  const int cap = meui::statCap(renderer);
  const int baseline = y + cap;
  const int valueTop = baseline - renderer.getFontAscenderSize(font);
  const int unitTop = baseline - renderer.getFontAscenderSize(SMALL_FONT_ID);
  const int labelY = baseline + kStatLabelGap;
  const int bottom = labelY + lineH(renderer, SMALL_FONT_ID);
  const uint32_t values[3] = {data_->today, data_->week, data_->total};
  const char* labels[3] = {tr(STR_RSTAT_TODAY), tr(STR_RSTAT_WEEK), tr(STR_RSTAT_TOTAL)};
  for (int i = 0; i < 3; ++i) {
    const int x = side + i * colW + (i ? kStatInset : 0);
    if (i) renderer.fillRect(side + i * colW, y, chrome::kHairline, bottom - y, true);
    char value[12];
    const char* unit = "";
    if (i < 2 && !data_->clockValid) {
      snprintf(value, sizeof(value), "--");
    } else {
      durationParts(values[i], value, unit);
    }
    renderer.drawText(font, x, valueTop, value);
    if (*unit) renderer.drawText(SMALL_FONT_ID, x + renderer.getTextWidth(font, value) + kUnitGap, unitTop, unit);
    renderer.drawText(SMALL_FONT_ID, x, labelY, labels[i]);
  }
  int next = bottom + kGap * 2;
  // 连续 5 天 · 最长 12 天
  char streak[96];
  snprintf(streak, sizeof(streak), tr(STR_RSTAT_STREAK_FMT), data_->streak, data_->bestStreak);
  renderer.drawText(UI_10_FONT_ID, side, next, streak);
  next += lineH(renderer, UI_10_FONT_ID) + kGap * 2;
  chrome::rule(renderer, side, next, column);
  return next + chrome::kHairline + kSectionGap;
}

// 每日阅读: the label, 7 天 | 30 天, bars over a baseline with the days under
// them, the most read day's time over its bar, 日均 and the days read under.
int ReadingStatsActivity::drawDaily(int y, const int chartH) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int side = m.contentSidePadding;
  const int smallH = lineH(renderer, SMALL_FONT_ID);
  const Rect range{w - side - kRangeW, y, kRangeW, kRangeH};
  chrome::sectionLabel(renderer, side, y + (kRangeH - smallH) / 2, tr(STR_RSTAT_DAILY));
  const char* ranges[] = {tr(STR_RSTAT_RANGE_7), tr(STR_RSTAT_RANGE_30)};
  chrome::segmented(renderer, range, ranges, 2, month_ ? 1 : 0, SMALL_FONT_ID);
  addTarget(chrome::segmentRect(range, 2, 0), Action::Week);
  addTarget(chrome::segmentRect(range, 2, 1), Action::Month);
  y += kRangeH + kGap + smallH + kGap;  // room for the most read day's time over its bar

  const int n = month_ ? 30 : 7;
  const int first = kChartDays - n;
  const int x0 = side, width = w - side * 2;
  const int slot = width / n;
  const int barW = month_ ? std::max(ui::pick(4, 5), slot * 3 / 5) : std::min(kWeekBarMax, slot / 2);
  const int axis = y + chartH;
  uint32_t most = 0, sum = 0;
  int read = 0, mostAt = -1;
  for (int i = 0; i < n; ++i) {
    const uint32_t s = data_->days[first + i];
    sum += s;
    if (s >= readingstats::kStreakSeconds) ++read;
    if (s > most) {
      most = s;
      mostAt = i;
    }
  }
  const uint32_t scale = std::max<uint32_t>(most, 10 * 60);
  for (int i = 0; i < n; ++i) {
    const uint32_t s = data_->days[first + i];
    if (s == 0) continue;
    const int bx = x0 + i * slot + (slot - barW) / 2;
    const int bh = std::max(kMinBar, static_cast<int>(static_cast<uint64_t>(s) * chartH / scale));
    renderer.fillRect(bx, axis - bh, barW, bh, true);
  }
  chrome::rule(renderer, x0, axis, width, chrome::kHairline);
  if (mostAt >= 0) {
    const std::string text = readingstats::durationShort(most);
    const int tw = renderer.getTextWidth(SMALL_FONT_ID, text.c_str());
    const int bh = std::max(kMinBar, static_cast<int>(static_cast<uint64_t>(most) * chartH / scale));
    const int cx = x0 + mostAt * slot + slot / 2;
    const int tx = std::clamp(cx - tw / 2, x0, x0 + width - tw);
    renderer.drawText(SMALL_FONT_ID, tx, axis - bh - kGap / 2 - smallH, text.c_str());
  }

  // Days under the bars: the weekdays (today in bold), or a date every week back from today.
  const int labelY = axis + kGap;
  const int32_t today = data_->todayDay;
  for (int i = 0; i < n && today != readingstats::kNoDay; ++i) {
    const int32_t day = today - (n - 1 - i);
    const int cx = x0 + i * slot + slot / 2;
    if (!month_) {
      static constexpr StrId kWeekdays[7] = {StrId::STR_WEEKDAY_SHORT_1, StrId::STR_WEEKDAY_SHORT_2,
                                             StrId::STR_WEEKDAY_SHORT_3, StrId::STR_WEEKDAY_SHORT_4,
                                             StrId::STR_WEEKDAY_SHORT_5, StrId::STR_WEEKDAY_SHORT_6,
                                             StrId::STR_WEEKDAY_SHORT_7};
      const bool isToday = i == n - 1;
      centeredText(renderer, SMALL_FONT_ID, cx, labelY,
                   isToday ? tr(STR_RSTAT_TODAY) : I18N.get(kWeekdays[readingstats::weekdayMon0(day)]),
                   isToday ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
    } else if ((n - 1 - i) % 7 == 0) {
      const std::string text = i == n - 1 ? std::string(tr(STR_RSTAT_TODAY)) : dayText(day);
      const int tw = renderer.getTextWidth(SMALL_FONT_ID, text.c_str());
      renderer.drawText(SMALL_FONT_ID, std::clamp(cx - tw / 2, x0, x0 + width - tw), labelY, text.c_str());
    }
  }
  y = labelY + smallH + kGap;

  // 日均 23 分钟 · 读了 18 天
  char line[96];
  snprintf(line, sizeof(line), tr(STR_RSTAT_AVG_FMT), readingstats::durationShort(sum / n).c_str(), read);
  renderer.drawText(SMALL_FONT_ID, side, y, line);
  return y + smallH;
}

// 阅读时段: 24 bars, one per hour of the day, over the last 30 days.
int ReadingStatsActivity::drawHours(int y, const int chartH) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int side = m.contentSidePadding;
  const int smallH = lineH(renderer, SMALL_FONT_ID);
  chrome::sectionLabel(renderer, side, y, tr(STR_RSTAT_HOURS));
  y += smallH + kGap;
  const int x0 = side, width = w - side * 2;
  const int slot = width / 24;
  const int barW = std::max(ui::pick(4, 5), slot * 2 / 3);
  const int axis = y + chartH;
  uint32_t most = 0;
  for (const uint32_t s : data_->hours) most = std::max(most, s);
  if (most == 0) {
    centeredText(renderer, SMALL_FONT_ID, w / 2, y + (chartH - smallH) / 2, tr(STR_RSTAT_NO_HOURS));
  } else {
    for (int h = 0; h < 24; ++h) {
      const uint32_t s = data_->hours[h];
      if (s == 0) continue;
      const int bh = std::max(kMinBar, static_cast<int>(static_cast<uint64_t>(s) * chartH / most));
      renderer.fillRect(x0 + h * slot + (slot - barW) / 2, axis - bh, barW, bh, true);
    }
  }
  chrome::rule(renderer, x0, axis, slot * 24, chrome::kHairline);
  const int labelY = axis + kGap;
  for (int h = 0; h <= 24; h += 6) {
    char text[4];
    snprintf(text, sizeof(text), "%d", h);
    const int tw = renderer.getTextWidth(SMALL_FONT_ID, text);
    renderer.drawText(SMALL_FONT_ID, std::clamp(x0 + h * slot - tw / 2, x0, x0 + slot * 24 - tw), labelY, text);
  }
  return labelY + smallH;
}

void ReadingStatsActivity::drawOverview(int y) {
  y = drawTotals(y);
  // The two charts share what is left: the daily one gets three fifths.
  const int smallH = lineH(renderer, SMALL_FONT_ID);
  const int dailyFixed = kRangeH + kGap + smallH + kGap + kGap + smallH + kGap + smallH;
  const int hoursFixed = smallH + kGap + kGap + smallH;
  const int room = contentBottom() - y - dailyFixed - kSectionGap - hoursFixed;
  const int dailyH = std::max(kDailyMinH, room * 3 / 5);
  const int hoursH = std::max(kHoursMinH, room - dailyH);
  y = drawDaily(y, dailyH);
  drawHours(y + kSectionGap, hoursH);
}

void ReadingStatsActivity::drawBooks(int y) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int side = m.contentSidePadding;
  const int smallH = lineH(renderer, SMALL_FONT_ID);
  const int bodyH = lineH(renderer, UI_10_FONT_ID);
  const int shown = std::min(data_->bookCount, readingstats::kTopBooks);
  if (shown == 0) {
    y += (contentBottom() - y) / 4;
    centeredText(renderer, UI_10_FONT_ID, w / 2, y, tr(STR_RSTAT_NO_BOOKS), EpdFontFamily::BOLD);
    centeredText(renderer, SMALL_FONT_ID, w / 2, y + bodyH + kGap, tr(STR_RSTAT_NO_BOOKS_HINT));
    pages_ = 1;
    page_ = 0;
    return;
  }

  // 共 12 本 · 累计 56 小时
  char line[96];
  snprintf(line, sizeof(line), tr(STR_RSTAT_BOOKS_FMT), data_->bookCount,
           readingstats::durationShort(data_->total).c_str());
  renderer.drawText(SMALL_FONT_ID, side, y, line);
  y += smallH + kGap;
  chrome::rule(renderer, side, y, w - side * 2);
  y += chrome::kHairline;

  int perPage = std::max(1, (contentBottom() - y) / kRowH);
  if (shown > perPage) perPage = std::max(1, (contentBottom() - y - kPagerH - kGap) / kRowH);
  pages_ = (shown + perPage - 1) / perPage;
  page_ = std::clamp(page_, 0, pages_ - 1);
  const uint32_t top = std::max<uint32_t>(1, data_->books[0].seconds);
  const int textX = side + kRankW;
  const int right = w - side;
  for (int r = 0; r < perPage; ++r) {
    const int i = page_ * perPage + r;
    if (i >= shown) break;
    const readingstats::BookRow& book = data_->books[i];
    const int rowY = y + r * kRowH;
    const int titleY = rowY + kGap;
    char rank[8];
    snprintf(rank, sizeof(rank), "%d", i + 1);
    renderer.drawText(UI_12_FONT_ID, side, titleY + (bodyH - lineH(renderer, UI_12_FONT_ID)) / 2, rank, true,
                      EpdFontFamily::BOLD);
    const std::string time = readingstats::durationLong(book.seconds);
    const int timeW = renderer.getTextWidth(SMALL_FONT_ID, time.c_str());
    renderer.drawText(SMALL_FONT_ID, right - timeW, titleY + (bodyH - smallH) / 2, time.c_str());
    // An app's book (API 8 reading.stats) names the app after the title.
    std::string title = book.title[0] ? book.title : tr(STR_RSTAT_UNTITLED);
    const std::string app = appNameOf(book.key);
    if (!app.empty()) title += " · " + app;
    renderer.drawText(UI_10_FONT_ID, textX, titleY,
                      renderer.truncatedText(UI_10_FONT_ID, title.c_str(), right - timeW - kGap * 2 - textX).c_str());
    // The share of the most read book, and when this one was last read.
    const int barY = titleY + bodyH + kGap;
    std::string last;
    if (book.lastReadAt) {
      std::tm t{};
      int32_t day = readingstats::kNoDay;
      if (TimeUtils::getLocalDateTime(book.lastReadAt, t))
        day = readingstats::daysFromCivil(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
      if (day != readingstats::kNoDay) last = day == data_->todayDay ? tr(STR_RSTAT_TODAY) : dayText(day);
    }
    const int lastW = last.empty() ? 0 : renderer.getTextWidth(SMALL_FONT_ID, last.c_str());
    if (!last.empty()) renderer.drawText(SMALL_FONT_ID, right - lastW, barY + (kBookBarH - smallH) / 2, last.c_str());
    const int track = right - textX - (lastW ? lastW + kGap * 2 : 0);
    const int barW = std::max(kMinBar, static_cast<int>(static_cast<uint64_t>(book.seconds) * track / top));
    renderer.fillRect(textX, barY, barW, kBookBarH, true);
    if (r + 1 < perPage && i + 1 < shown) chrome::rule(renderer, side, rowY + kRowH - chrome::kHairline, right - side);
  }

  if (pages_ > 1) {
    // ‹ 上一页   2 / 5   下一页 ›
    const int pagerY = contentBottom() - kPagerH;
    char pageText[16];
    snprintf(pageText, sizeof(pageText), "%d / %d", page_ + 1, pages_);
    const char* prev = tr(STR_RSTAT_PREV);
    const char* next = tr(STR_RSTAT_NEXT);
    const int prevW = std::max(chrome::kTouch * 2, chrome::pillWidth(renderer, SMALL_FONT_ID, prev));
    const int nextW = std::max(chrome::kTouch * 2, chrome::pillWidth(renderer, SMALL_FONT_ID, next));
    const Rect prevRect{side, pagerY, prevW, kPagerH};
    const Rect nextRect{right - nextW, pagerY, nextW, kPagerH};
    if (page_ > 0) {
      chrome::pill(renderer, prevRect, SMALL_FONT_ID, prev, false);
      addTarget(prevRect, Action::Prev);
    }
    if (page_ + 1 < pages_) {
      chrome::pill(renderer, nextRect, SMALL_FONT_ID, next, false);
      addTarget(nextRect, Action::Next);
    }
    centeredText(renderer, SMALL_FONT_ID, w / 2, chrome::textTop(renderer, SMALL_FONT_ID, pagerY, kPagerH), pageText);
  }
}

// 仅统计本设备 · 已同步 14:20, or the clock's state.
void ReadingStatsActivity::drawFooter() {
  const int w = renderer.getScreenWidth();
  const int y = contentBottom() + kFooterGap;
  char line[128];
  if (!data_->clockValid) {
    snprintf(line, sizeof(line), "%s", tr(STR_RSTAT_CLOCK_HINT));
  } else if (data_->lastSyncAt && !data_->syncPending) {
    std::tm t{};
    char when[24] = {};
    if (TimeUtils::getLocalDateTime(data_->lastSyncAt, t)) {
      const int32_t day = readingstats::daysFromCivil(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
      if (day == data_->todayDay)
        snprintf(when, sizeof(when), "%02d:%02d", t.tm_hour, t.tm_min);
      else
        snprintf(when, sizeof(when), "%s", dayText(day).c_str());
    }
    snprintf(line, sizeof(line), tr(STR_RSTAT_SYNCED_FMT), when);
  } else {
    snprintf(line, sizeof(line), "%s", tr(STR_RSTAT_SYNC_WAIT));
  }
  const auto text = renderer.truncatedText(SMALL_FONT_ID, line, w - UITheme::getInstance().getMetrics().contentSidePadding * 2);
  centeredText(renderer, SMALL_FONT_ID, w / 2, y, text.c_str());
}

void ReadingStatsActivity::render(RenderLock&&) {
  targets_.clear();
  renderer.clearScreen();
  const auto& m = UITheme::getInstance().getMetrics();
  GUI.drawHeader(renderer, Rect{0, m.topPadding, renderer.getScreenWidth(), m.headerHeight}, tr(STR_RSTAT_APP_NAME),
                 nullptr, true);
  int y = contentTop() + kTopGap;
  const bool signedIn = data_ && data_->signedIn;
  if (!signedIn) {
    drawSignedOut(y);
  } else {
    y = drawTabs(y);
    if (tab_ == Tab::Overview)
      drawOverview(y);
    else
      drawBooks(y);
    drawFooter();
  }
  if (!mappedInput.hasTouch()) {
    const char* confirm = !signedIn                ? tr(STR_RSTAT_SIGN_IN_BUTTON)
                          : tab_ == Tab::Overview ? (month_ ? tr(STR_RSTAT_RANGE_7) : tr(STR_RSTAT_RANGE_30))
                          : pages_ > 1            ? tr(STR_RSTAT_NEXT)
                                                  : "";
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), confirm, signedIn ? tr(STR_RSTAT_TAB_OVERVIEW) : "",
                                              signedIn ? tr(STR_RSTAT_TAB_BOOKS) : "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
