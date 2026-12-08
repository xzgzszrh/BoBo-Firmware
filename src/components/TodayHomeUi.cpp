#include "TodayHomeUi.h"

#include <BoardConfig.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <WeReadStore.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "CrossPointSettings.h"
#include "activities/weread/WeReadCoverUi.h"
#include "apps/RecentApps.h"
#include "components/BraunKeys.h"
#include "components/ButtonDevice.h"
#include "components/MainTabBarHelper.h"
#include "components/PlannerUi.h"
#include "components/TimeGridUi.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include "planner/Agenda.h"
#include "planner/Calendar.h"
#include "util/TimeUtils.h"

namespace chrome = ui::chrome;
using todayfocus::Mode;

namespace {
// Thin numerals: the date and the focus timer.
// The face keeps a tall line box, so numerals are placed by baseline and their
// digit height, never by line height.
#ifdef DIGITS_DATE_FONT_ID
constexpr int kNumeralFont = DIGITS_DATE_FONT_ID;
constexpr int kNumeralDigitH = ui::pickPx(37, 46);
#else
constexpr int kNumeralFont = UI_12_FONT_ID;
constexpr int kNumeralDigitH = ui::pickPx(17, 21);
#endif
// The light face's side bearing: pull the numeral onto the margin.
constexpr int kNumeralBearing = 2;

// Date block: status strip -> date line + greeting beside the numeral -> hairline.
constexpr int kDateTopGap = ui::pickPx(14, 17);
constexpr int kDateRuleGap = ui::pickPx(13, 16);
constexpr int kNumeralGap = ui::pickPx(12, 15);
constexpr int kNumeralDrop = ui::pickPx(2, 3);  // numeral baseline under the greeting's
// Focus slot.
constexpr int kSlotPad = ui::pickPx(12, 15);
constexpr int kSlotLabelGap = ui::pickPx(7, 9);
constexpr int kLabelGlyphD = ui::pickPx(14, 18);
constexpr int kCaretGap = ui::pickPx(10, 12);
constexpr int kColumnGap = ui::pickPx(22, 28);
constexpr int kShadow = 2;
constexpr int kTrackH = ui::pickPx(10, 12);
constexpr int kTrackRoom = ui::pickPx(50, 62);  // the percent beside the track
constexpr int kBigPillH = ui::pickPx(38, 46);
constexpr int kBigPillMinW = ui::pickPx(128, 160);
constexpr int kPillH = ui::pickPx(34, 42);
constexpr int kBriefLeading = ui::pickPx(4, 5);
constexpr int kBriefItemH = ui::pickPx(32, 40);
constexpr int kBriefNumW = ui::pickPx(27, 34);
constexpr int kBriefGlyphD = ui::pickPx(18, 22);
constexpr int kBriefTitleGap = ui::pickPx(11, 14);
// Lower modules stay put while the focus carousel moves.
constexpr int kLabelGap = ui::pickPx(10, 10);
constexpr int kGridGap = ui::pickPx(7, 7);
constexpr int kRowsGap = ui::pick(4, 5);
constexpr int kMaxRows = 3;
constexpr int kFooterGap = ui::pickPx(12, 15);
// Air between the footer and the Apps orb rising out of the tab bar.
constexpr int kFooterAir = ui::pickPx(23, 28);
constexpr int kCapsuleTextX = ui::pickPx(30, 38);
constexpr int kGap = ui::pickPx(6, 8);
constexpr int kRingGap = ui::pickPx(4, 5);
// Carousel: the books it pages through, and the band of its page dots at the slot's foot.
constexpr int kMaxCarouselBooks = 5;
constexpr int kDotsBand = ui::pickPx(18, 22);
// Lower modules: 最近应用 keys, 最近在读 covers, the 番茄钟 panel.
constexpr int kAppCols = 4;
constexpr int kAppRows = 2;
constexpr int kAppRowGap = ui::pickPx(12, 9);
// 最近在读: three books, the covers as tall as the module allows (user 12-03: four small covers left wide empty bands
// above and below).
constexpr int kBookCols = 3;
constexpr int kBookGap = ui::pickPx(14, 18);
constexpr int kTomatoD = ui::pickPx(10, 12);
constexpr int kTomatoGap = ui::pickPx(5, 6);
constexpr int kMaxTomatoes = 8;
constexpr int kPomoTrackGap = ui::pickPx(10, 12);

constexpr int appLabelHeight(const int smallH) { return ui::keys::kLabelGap + smallH; }
constexpr int bookLabelHeight(const int smallH) { return kGap / 2 + smallH * 2; }
constexpr int pomoBlockHeight(const int bodyH) {
  return bodyH + kNumeralDigitH + kPomoTrackGap + kTrackH + kGap * 4 + kPillH;
}

int lineH(const GfxRenderer& r, const int font) { return r.getLineHeight(font); }

bool hasSource(const std::string& bookDir) {
  return bobo::storage::exists((bookDir + "/cover.source.jpg").c_str()) ||
         bobo::storage::exists((bookDir + "/cover.source.png").c_str());
}

// Epub's thumbnail template at one height (as UITheme::getCoverThumbPath, kept
// local so the host page test needs no more of UITheme).
std::string thumbAt(std::string path, const int height) {
  const size_t pos = path.find("[HEIGHT]");
  if (pos != std::string::npos) path.replace(pos, 8, std::to_string(height));
  return path;
}

bool localTime(const uint32_t now, std::tm& out) { return now && TimeUtils::getLocalDateTime(now, out); }

int localMinutes(const uint32_t now) {
  std::tm t{};
  return localTime(now, t) ? t.tm_hour * 60 + t.tm_min : -1;
}

const char* weekdayName(const int weekday) {
  static constexpr StrId kNames[] = {StrId::STR_WEEKDAY_1, StrId::STR_WEEKDAY_2, StrId::STR_WEEKDAY_3,
                                     StrId::STR_WEEKDAY_4, StrId::STR_WEEKDAY_5, StrId::STR_WEEKDAY_6,
                                     StrId::STR_WEEKDAY_7};
  return I18N.get(kNames[(std::clamp(weekday, 1, 7) - 1)]);
}

// "Nov" / "11月": the month's entry in STR_ME_MONTHS (twelve names, comma-separated).
std::string monthName(const int month) {
  const char* p = tr(STR_ME_MONTHS);
  for (int i = 1; i < month && p; ++i)
    if ((p = strchr(p, ','))) ++p;
  if (!p || month < 1) return std::to_string(month);
  const char* end = strchr(p, ',');
  return end ? std::string(p, end) : std::string(p);
}

// Focus time: "3小时05分" / "25分钟".
void formatDuration(char* out, const size_t size, const int minutes) {
  if (minutes >= 60)
    snprintf(out, size, tr(STR_TODAY_HOURS_MINUTES_FMT), minutes / 60, minutes % 60);
  else
    snprintf(out, size, tr(STR_WR_MINUTES_FMT), static_cast<unsigned>(minutes));
}

// A greeting from the device clock when the cloud has none (signed out).
const char* localGreeting(const int hour) {
  if (hour < 0) return "";
  if (hour < 5) return tr(STR_TODAY_GREET_NIGHT);
  if (hour < 11) return tr(STR_TODAY_GREET_MORNING);
  if (hour < 13) return tr(STR_TODAY_GREET_NOON);
  if (hour < 18) return tr(STR_TODAY_GREET_AFTERNOON);
  return tr(STR_TODAY_GREET_EVENING);
}

const planner::Row* findRow(const planner::Today& today, const std::string& id) {
  if (id.empty()) return nullptr;
  if (today.hasFocus && today.focus.id == id) return &today.focus;
  for (const auto* list : {&today.taskRows, &today.eventRows})
    for (const auto& row : *list)
      if (row.id == id) return &row;
  return nullptr;
}
}  // namespace

void TodayHomeUi::addTarget(const Rect& rect, const HitKind kind, const int index, const std::string& id,
                            const std::string& key) {
  Target t;
  t.rect = rect;
  t.hit.kind = kind;
  t.hit.index = index;
  t.hit.id = id;
  t.hit.key = key;
  targets_.push_back(std::move(t));
}

void TodayHomeUi::addStop(const Rect& rect, const Hit& hit) {
  Target t;
  t.rect = rect;
  t.hit = hit;
  stops_.push_back(std::move(t));
}

TodayHomeUi::Hit TodayHomeUi::hitAt(const int x, const int y) const {
  // Later targets sit on top (a row's glyph and pills inside the row).
  for (auto it = targets_.rbegin(); it != targets_.rend(); ++it) {
    const Rect& r = it->rect;
    if (x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height) return it->hit;
  }
  return {};
}

bool TodayHomeUi::inFocusSlot(const int x, const int y) const {
  const Rect& r = slotRect_;
  return x >= 0 && x < renderer.getScreenWidth() && y >= r.y && y < r.y + r.height;
}

bool TodayHomeUi::inLowerArea(const int x, const int y) const {
  return x >= 0 && x < renderer.getScreenWidth() && y >= lowerRule_ && y < footerRule_;
}

bool TodayHomeUi::stopInLower(const int index) const {
  if (index < 0 || index >= stopCount()) return false;
  const Rect& r = stops_[index].rect;
  return r.y >= lowerRule_ && r.y < footerRule_;
}

void TodayHomeUi::setLower(const uint8_t lower) {
  lower_ = lower < CrossPointSettings::TODAY_LOWER_COUNT ? lower : CrossPointSettings::TODAY_LOWER_READING;
  apps_.clear();
  if (lower_ != CrossPointSettings::TODAY_LOWER_APPS) {
    apps_.shrink_to_fit();
    return;
  }
  // At most kMax entries; an installed app's icon is at most a key's size (~0.5 KB on the S3).
  apps_.reserve(apps::recent::kMax);
  char id[apps::recent::kIdCap];
  for (size_t i = 0; i < apps::recent::kMax && apps::recent::at(i, id); ++i) {
    const apps::AppInfo* app = apps::registry().find(id);
    if (!app) continue;  // uninstalled since
    RecentApp entry;
    entry.app = *app;
    if (app->installed() && app->hasIcon) appicon::loadIcon(app->id, ui::keys::kAppKey, entry.icon);
    apps_.push_back(std::move(entry));
  }
}

TodayHomeUi::Hit TodayHomeUi::stopHit(const int index) const {
  return index >= 0 && index < stopCount() ? stops_[index].hit : Hit{};
}

bool TodayHomeUi::takePendingCover(PendingCover& out) {
  if (pending_.empty()) return false;
  out = std::move(pending_);
  pending_ = {};
  return true;
}

void TodayHomeUi::layout() {
  const auto& m = UITheme::getInstance().getMetrics();
  const int smallH = lineH(renderer, SMALL_FONT_ID);
  side_ = m.contentSidePadding;
  right_ = renderer.getScreenWidth() - side_;
  dateTop_ = m.topPadding + m.batteryBarHeight + kDateTopGap;
  dateRule_ = dateTop_ + smallH + lineH(renderer, UI_10_FONT_ID) + kDateRuleGap;
  // The lower module hangs from the footer, which keeps clear of the tab bar and its orb.
  const int bottom = renderer.getScreenHeight() - MainTabBarHelper::TAB_BAR_HEIGHT - MainTabBarHelper::ORB_CONTENT_RISE;
  footerRule_ = bottom - kFooterAir - smallH - kFooterGap;
  // All lower modules share the schedule divider, even on an empty day.
  const int contentH = timegrid::height(renderer) + kRowsGap + kMaxRows * plannerui::agendaRowHeight(renderer);
  lowerRule_ = footerRule_ - (kLabelGap + smallH + kGridGap + contentH + kGap);
  slotRect_ = Rect{side_, dateRule_, right_ - side_, lowerRule_ - dateRule_};
}

void TodayHomeUi::draw(const bool sleeping) {
  if constexpr (buttonui::kEnabled) {
    drawButtonHome(sleeping);
    return;
  }
  targets_.clear();
  targets_.reserve(32);
  stops_.clear();
  shown_.clear();
  pending_ = {};
  hasGrid_ = hasTimer_ = false;
  pomoRectCount_ = 0;
  pomo_ = pomodoro::snapshot();
  awakeDraw_ = !sleeping;
  const int w = renderer.getScreenWidth();
  const auto& m = UITheme::getInstance().getMetrics();
  renderer.clearScreen();
  if (sleeping) {
    // The clock would stop while asleep: a notice takes its band.
    const char* note = tr(STR_TODAY_SLEEPING);
    const int tw = renderer.getTextWidth(SMALL_FONT_ID, note);
    renderer.drawText(SMALL_FONT_ID, (w - tw) / 2,
                      chrome::textTop(renderer, SMALL_FONT_ID, m.topPadding, m.batteryBarHeight), note);
  } else {
    GUI.drawHeader(renderer, Rect{0, m.topPadding, w, m.batteryBarHeight}, nullptr);
  }
  const uint32_t now = TimeUtils::getCurrentValidTimestamp();
  layout();
  drawDate(now);
  drawSlot(now);
  drawLower(now);
  drawFooter();
  if (!sleeping && selected_ >= 0 && selected_ < stopCount()) {
    const Rect& r = stops_[selected_].rect;
    renderer.drawRoundedRect(r.x - kRingGap, r.y - kRingGap, r.width + kRingGap * 2, r.height + kRingGap * 2,
                             chrome::kStroke, chrome::kSmallRadius, true);
  }
  MainTabBarHelper::drawBottomBar(renderer, MainTab::Recent);
  drawnMinute_ = now / 60;
  awakeDraw_ = !sleeping;
}

uint8_t TodayHomeUi::dueBands() const {
  if (!awakeDraw_) return 0;
  uint8_t bands = 0;
  // The 番茄钟 minutes run on the device's own clock, trusted or not. A new
  // phase or state is a whole-page update (HomeActivity watches the generation).
  if (pomoRectCount_ > 0) {
    const pomodoro::Snapshot p = pomodoro::snapshot();
    if (p.generation == pomo_.generation && p.remainingMinutes() != drawnPomoMinutes_) bands |= BandPomo;
  }
  const uint32_t now = TimeUtils::getCurrentValidTimestamp();
  if (!now) return bands;
  if (now / 60 != drawnMinute_) bands |= BandClock | (hasTimer_ ? BandTimer : 0);
  if (hasGrid_) {
    const int minutes = localMinutes(now);
    const int startHour = today_.heat.valid ? today_.heat.startHour : 0;
    if (minutes >= 0 && timegrid::quarterOf(minutes, startHour) != drawnQuarter_) bands |= BandGrid;
  }
  return bands;
}

bool TodayHomeUi::drawTick(const uint8_t bands) {
  if (!awakeDraw_) return false;
  if (bands & BandPomo) {
    const pomodoro::Snapshot p = pomodoro::snapshot();
    // Its pills changed too: the whole page.
    if (p.generation != pomo_.generation) return false;
    pomo_ = p;
  }
  const uint32_t now = TimeUtils::getCurrentValidTimestamp();
  if (bands & BandClock) {
    const auto& m = UITheme::getInstance().getMetrics();
    const Rect strip{0, m.topPadding, renderer.getScreenWidth(), m.batteryBarHeight};
    renderer.fillRect(strip.x, strip.y, strip.width, strip.height, false);
    GUI.drawHeader(renderer, strip, nullptr);
  }
  if ((bands & BandTimer) && hasTimer_) {
    renderer.fillRect(timerRect_.x, timerRect_.y, timerRect_.width, timerRect_.height, false);
    drawTimer(now);
  }
  if ((bands & BandGrid) && hasGrid_) {
    renderer.fillRect(gridRect_.x, gridRect_.y, gridRect_.width, gridRect_.height, false);
    drawGrid(now);
  }
  if (bands & BandPomo) {
    for (int i = 0; i < pomoRectCount_; ++i) {
      const Rect& r = pomoRects_[i];
      renderer.fillRect(r.x, r.y, r.width, r.height, false);
      drawPomoDynamic(r);
    }
  }
  drawnMinute_ = now / 60;
  return true;
}

// ---- date block ------------------------------------------------------------

void TodayHomeUi::drawDate(const uint32_t now) {
  const int smallH = lineH(renderer, SMALL_FONT_ID);
  // The calendar date from the trusted clock, else the snapshot's day.
  planner::Date date;
  std::tm local{};
  const bool clock = localTime(now, local);
  if (clock) {
    date.year = local.tm_year + 1900;
    date.month = local.tm_mon + 1;
    date.day = local.tm_mday;
  } else {
    planner::parseDate(today_.day.c_str(), date);
  }
  int textX = side_;
  char line[64];
  if (date.valid()) {
    char day[12];
    snprintf(day, sizeof(day), "%d", date.day);
    const int baseline = dateTop_ + smallH + renderer.getFontAscenderSize(UI_10_FONT_ID) + kNumeralDrop;
    renderer.drawText(kNumeralFont, side_ - kNumeralBearing, baseline - renderer.getFontAscenderSize(kNumeralFont),
                      day);
    textX = side_ - kNumeralBearing + renderer.getTextWidth(kNumeralFont, day) + kNumeralGap;
    snprintf(line, sizeof(line), tr(STR_TODAY_DATE_FMT), monthName(date.month).c_str(),
             weekdayName(planner::weekday(date)));
  } else {
    snprintf(line, sizeof(line), "%s", tr(STR_TODAY_TITLE));
  }

  // Sync state on the right; tapping it refreshes.
  char status[96] = {};
  if (!notice_.empty())
    snprintf(status, sizeof(status), "%s", notice_.c_str());
  else if (plan_ == Plan::Loading)
    snprintf(status, sizeof(status), "%s", tr(STR_TODAY_SYNCING));
  else if (today_.valid && !today_.clock.empty()) {
    // The snapshot's time in this device's zone (the server's clock string is in its own).
    char hhmm[8];
    std::tm at{};
    const char* when = today_.clock.c_str();
    if (clock && today_.ts && localTime(today_.ts, at)) {
      snprintf(hhmm, sizeof(hhmm), "%02d:%02d", at.tm_hour, at.tm_min);
      when = hhmm;
    }
    snprintf(status, sizeof(status), plan_ == Plan::Ready ? tr(STR_TODAY_SYNCED_FMT) : tr(STR_TODAY_OFFLINE_FMT), when);
  }
  int statusW = 0;
  if (status[0]) {
    const auto text = renderer.truncatedText(SMALL_FONT_ID, status, (right_ - side_) / 2);
    statusW = renderer.getTextWidth(SMALL_FONT_ID, text.c_str());
    renderer.drawText(SMALL_FONT_ID, right_ - statusW, dateTop_, text.c_str());
  }
  if (plan_ != Plan::SignedOut) {
    const int tw = std::max(statusW + kGap * 2, chrome::kTouch);
    addTarget(Rect{right_ - tw, dateTop_ - kGap, tw, smallH + kGap * 2}, HitKind::Refresh);
  }
  plannerui::line(renderer, SMALL_FONT_ID, textX, dateTop_, right_ - statusW - kGap * 2 - textX, line);

  // BoBo's greeting and what is left of the day. The server names the time of day in its own zone:
  // with a clock, the local word replaces it (a name after "，" is kept).
  std::string greet;
  if (clock) {
    greet = localGreeting(local.tm_hour);
    const auto comma = today_.valid ? today_.greeting.find("\uff0c") : std::string::npos;
    if (comma != std::string::npos) greet += today_.greeting.substr(comma);
  } else {
    greet = today_.valid && !today_.greeting.empty() ? today_.greeting : localGreeting(-1);
  }
  const char* base = greet.c_str();
  char greeting[160];
  const int left = planner::todayLeft(today_);
  if (plan_ != Plan::SignedOut && today_.valid && left > 0)
    snprintf(greeting, sizeof(greeting), strstr(base, "，") ? tr(STR_TODAY_LEFT_SHORT_FMT) : tr(STR_TODAY_LEFT_FMT),
             base, left);
  else if (plan_ != Plan::SignedOut && planner::todayTotal(today_) > 0)
    snprintf(greeting, sizeof(greeting), tr(STR_TODAY_ALL_DONE_FMT), base);
  else
    snprintf(greeting, sizeof(greeting), "%s", base);
  plannerui::line(renderer, UI_10_FONT_ID, textX, dateTop_ + smallH, right_ - textX, greeting);
  chrome::rule(renderer, side_, dateRule_, right_ - side_);
}

// ---- focus slot ------------------------------------------------------------

int TodayHomeUi::drawSlotLabel(const char* label, const bool aiGlyph) {
  const int smallH = lineH(renderer, SMALL_FONT_ID);
  const int y = slotRect_.y + kSlotPad;
  int x = side_;
  if (aiGlyph) {
    plannerui::glyph(renderer, planner::Glyph::Ai, planner::GlyphState::Todo, x + kLabelGlyphD / 2, y + smallH / 2,
                     kLabelGlyphD);
    x += kLabelGlyphD + kGap + 2;
  }
  chrome::sectionLabel(renderer, x, y, label);
  plannerui::caret(renderer, x + chrome::sectionLabelWidth(renderer, label) + kCaretGap, y + smallH / 2 + 1);
  return y + smallH + kSlotLabelGap;
}

void TodayHomeUi::buildPages(const todayfocus::Signals& signals) {
  pageCount_ = 0;
  auto add = [&](const Page::Kind kind, const int book) {
    if (pageCount_ < kMaxPages) pages_[pageCount_++] = Page{kind, book};
  };
  add(Page::Kind::Focus, 0);
  // The other recent books: all of them when page 0 is not reading the first.
  const int books = std::min<int>(static_cast<int>(books_.size()), kMaxCarouselBooks);
  for (int i = mode_ == Mode::Reading ? 1 : 0; i < books; ++i) add(Page::Kind::Book, i);
  if (plan_ != Plan::SignedOut) {
    if (signals.hasFocus && mode_ != Mode::Task) add(Page::Kind::Task, 0);
    if (signals.hasBrief && mode_ != Mode::Brief) add(Page::Kind::Brief, 0);
  }
  if (pomo_.active()) add(Page::Kind::Pomodoro, 0);
}

void TodayHomeUi::drawSlot(const uint32_t now) {
  const bool signedIn = plan_ != Plan::SignedOut;
  const auto signals = todayfocus::signalsFor(today_, signedIn, !books_.empty(), todayfocus::readRecently(), now,
                                              todayfocus::localHour());
  // Signed out there is no day to show: the book, or the way to one.
  mode_ = signedIn ? todayfocus::resolve(focusChoice_, signals) : Mode::Reading;
  buildPages(signals);
  shownPage_ = carousel_ >= 0 && carousel_ < pageCount_ ? carousel_ : 0;
  // The sleep screen is a still page: no dots to page with.
  const bool dots = pageCount_ >= 2 && awakeDraw_;
  slotBottom_ = slotRect_.y + slotRect_.height - (dots ? kDotsBand + kGap : kSlotPad);
  const Page& page = pages_[shownPage_];
  Hit primary;
  switch (page.kind) {
    case Page::Kind::Focus:
      primary = drawMode(mode_, now);
      break;
    case Page::Kind::Book:
      slotMode_ = Mode::Reading;
      drawReading(drawSlotLabel(page.book == 0 ? tr(STR_TODAY_READING) : tr(STR_HOME3_RECENT_BOOK), false), page.book);
      primary.kind = HitKind::Book;
      primary.index = page.book;
      break;
    case Page::Kind::Task:
      primary = drawMode(Mode::Task, now);
      break;
    case Page::Kind::Brief:
      primary = drawMode(Mode::Brief, now);
      break;
    case Page::Kind::Pomodoro: {
      slotMode_ = mode_;
      const int top = drawSlotLabel(tr(STR_POMO_LABEL), false);
      // Centred under the label: drawn once to measure, then again lower.
      const size_t targets = targets_.size();
      const int slack = (slotBottom_ - drawPomoBlock(top, slotBottom_, true)) / 2;
      if (slack > 0) {
        targets_.resize(targets);
        pomoRectCount_ = 0;
        renderer.fillRect(0, top, renderer.getScreenWidth(), slotBottom_ - top, false);
        drawPomoBlock(top + slack, slotBottom_, true);
      }
      primary.kind = HitKind::PomoOpen;
      break;
    }
  }
  addStop(Rect{slotRect_.x, slotRect_.y + kGap, slotRect_.width, slotRect_.height - kGap * 2}, primary);
  if (dots)
    chrome::pageDots(renderer, Rect{slotRect_.x, slotRect_.y + slotRect_.height - kDotsBand, slotRect_.width, kDotsBand},
                     pageCount_, shownPage_);
}

TodayHomeUi::Hit TodayHomeUi::drawMode(const Mode mode, const uint32_t now) {
  slotMode_ = mode;
  // Content shorter than the slot sits centred under the label (正在读 keeps its
  // cover-anchored layout): drawn once to measure, then again lower.
  const int bottom = slotBottom_;
  auto centred = [&](const int top, auto&& content) {
    const size_t targets = targets_.size(), shown = shown_.size();
    const int slack = (bottom - content(top)) / 2;
    if (slack <= 0) return;
    targets_.resize(targets);
    shown_.resize(shown);
    hasTimer_ = false;
    renderer.fillRect(0, top, renderer.getScreenWidth(), bottom - top, false);
    content(top + slack);
  };
  Hit primary;
  switch (mode) {
    case Mode::Reading: {
      const int top = drawSlotLabel(tr(STR_TODAY_READING), false);
      if (books_.empty()) {
        drawNoBook(top);
        primary.kind = HitKind::OpenShelf;
      } else {
        drawReading(top, 0);
        primary.kind = HitKind::Book;
      }
      break;
    }
    case Mode::Task: {
      const bool doing = today_.hasFocus && today_.focus.status == "doing";
      const int top = drawSlotLabel(doing ? tr(STR_TODAY_FOCUSING) : tr(STR_TODAY_FOCUS), false);
      centred(top, [&](const int y) { return drawTask(y, now); });
      if (today_.hasFocus) {
        primary.kind = HitKind::FocusOpen;
        primary.id = today_.focus.id;
      }
      break;
    }
    case Mode::Brief: {
      const planner::Brief& brief = today_.brief;
      char label[64];
      const bool fresh = brief.valid && (brief.day.empty() || brief.day == today_.day);
      if (fresh) {
        const char* name = brief.kind == planner::Brief::Kind::Morning   ? tr(STR_TODAY_BRIEF_MORNING)
                           : brief.kind == planner::Brief::Kind::Evening ? tr(STR_TODAY_BRIEF_EVENING)
                                                                         : tr(STR_TODAY_BRIEF_DAY);
        std::tm at{};
        if (localTime(planner::parseIsoUtc(brief.generatedAt.c_str()), at))
          snprintf(label, sizeof(label), "%s · %02d:%02d", name, at.tm_hour, at.tm_min);
        else
          snprintf(label, sizeof(label), "%s", name);
      } else {
        snprintf(label, sizeof(label), "%s", tr(STR_TODAY_BRIEF_TODAY));
      }
      centred(drawSlotLabel(label, true), [&](const int y) { return drawBrief(y); });
      if (fresh && brief.kind == planner::Brief::Kind::Evening) primary.kind = HitKind::Journal;
      break;
    }
    case Mode::NextEvent:
      centred(drawSlotLabel(tr(STR_TODAY_NEXT_EVENT), false), [&](const int y) { return drawNextEvent(y, now); });
      primary.kind = HitKind::FocusOpen;
      primary.id = today_.nextEvent.id;
      break;
  }
  return primary;
}

void TodayHomeUi::drawCover(const HomeBook& book, const Rect& rect) {
  const std::string dir = book.bookId.empty() ? std::string() : WeReadStore::bookDirectory(book.bookId.c_str());
  renderer.fillRect(rect.x + rect.width, rect.y + kShadow, kShadow, rect.height, true);
  renderer.fillRect(rect.x + kShadow, rect.y + rect.height, rect.width, kShadow, true);
  const bool exact = drawBookCover(book, dir, rect, /*exactSize=*/true);
  renderer.drawRect(rect.x, rect.y, rect.width, rect.height, true);
  if (!exact && !dir.empty() && pending_.empty() && hasSource(dir))
    pending_ = PendingCover{dir, rect.width, rect.height};
}

// A 微信读书 book: its card cover, else its shelf thumbnail (plannerui::cover). A
// local book: its slot-size thumbnail, else the library grid's (book.coverBmp)
// while the background worker builds the exact one. Before this, a local EPUB's
// cover was only Epub's thumb_[HEIGHT].bmp template, which nothing resolved or
// built any more, so Home drew the default cover (solid lower two thirds).
bool TodayHomeUi::drawBookCover(const HomeBook& book, const std::string& dir, const Rect& rect, const bool exactSize) {
  if (!dir.empty() || book.coverThumb.empty()) return plannerui::cover(renderer, dir, book.coverBmp, book.title, rect);
  const std::string thumb = thumbAt(book.coverThumb, rect.height);
  const bool haveThumb = bobo::storage::exists(thumb.c_str());
  const bool haveGrid = !haveThumb && !book.coverBmp.empty() && bobo::storage::exists(book.coverBmp.c_str());
  plannerui::cover(renderer, dir, haveThumb ? thumb : book.coverBmp, book.title, rect);
  if (!haveThumb && (exactSize || !haveGrid) && pending_.empty())
    pending_ = PendingCover{{}, rect.width, rect.height, book.path, thumb};
  return haveThumb;
}

void TodayHomeUi::drawNoBook(const int top) {
  const int bottom = slotBottom_;
  const int titleH = lineH(renderer, UI_12_FONT_ID);
  renderer.drawText(UI_12_FONT_ID, side_, top, tr(STR_NO_OPEN_BOOK));
  plannerui::wrapped(renderer, SMALL_FONT_ID, side_, top + titleH + kGap, right_ - side_ - chrome::kChevronWidth * 2,
                     tr(STR_START_READING), 2);
  chrome::chevron(renderer, right_, top + titleH / 2);
  addTarget(Rect{side_, top, right_ - side_, std::max(chrome::kTouch, bottom - top)}, HitKind::OpenShelf);
}

void TodayHomeUi::drawReading(const int top, const int index) {
  const HomeBook& book = books_[index];
  const int smallH = lineH(renderer, SMALL_FONT_ID);
  const int coverH = std::max(0, slotBottom_ - kShadow - top);
  const int coverW = coverH * 2 / 3;
  const Rect cover{side_, top, coverW, coverH};
  drawCover(book, cover);
  addTarget(Rect{cover.x, cover.y, coverW + kShadow, coverH + kShadow}, HitKind::Book, index);

  // Beside the cover: title, author, how far.
  const int rx = side_ + coverW + kColumnGap;
  const int rw = right_ - rx;
  int y = top - 2;
  y += plannerui::wrapped(renderer, UI_12_FONT_ID, rx, y, rw, book.title, 2);
  if (!book.author.empty()) {
    plannerui::line(renderer, SMALL_FONT_ID, rx, y + kGap / 2, rw, book.author);
    y += smallH + kGap / 2;
  }
  if (book.progress >= 0) {
    y += kGap * 2 + 2;
    char percent[8];
    snprintf(percent, sizeof(percent), "%d%%", std::clamp(book.progress, 0, 100));
    const int pw = renderer.getTextWidth(SMALL_FONT_ID, percent);
    renderer.drawText(SMALL_FONT_ID, right_ - pw, y + (kTrackH - smallH) / 2, percent);
    const int trackW = std::max(kTrackH, rw - std::max(kTrackRoom, pw + kGap * 2));
    renderer.drawRoundedRect(rx, y, trackW, kTrackH, chrome::kStroke, kTrackH / 2, true);
    const int fill = std::clamp(trackW * book.progress / 100, book.progress > 0 ? kTrackH : 0, trackW);
    if (fill > 0) renderer.fillRoundedRect(rx, y, fill, kTrackH, kTrackH / 2, Color::Black);
    y += kTrackH;
  }
  addTarget(Rect{rx, top, rw, std::max(chrome::kTouch, y - top)}, HitKind::Book, index);

  // At the foot of the cover: continue, and the books waiting.
  const int pillY = top + coverH - kBigPillH - kGap * 2 - kShadow;
  if (pillY < y + kGap) return;
  const char* resume = tr(STR_RESUME);
  const int pillW = std::max(kBigPillMinW, chrome::pillWidth(renderer, UI_10_FONT_ID, resume));
  const Rect pill{rx, pillY, std::min(pillW, rw), kBigPillH};
  chrome::pill(renderer, pill, UI_10_FONT_ID, resume, true);
  addTarget(Rect{pill.x, pill.y - kGap, pill.width, pill.height + kGap * 2}, HitKind::Book, index);
  // The books waiting: under the current book only (the others are pages of their own).
  if (index != 0) return;

  char next[48];
  const int others = static_cast<int>(books_.size()) - 1;
  if (others > 0)
    snprintf(next, sizeof(next), tr(STR_TODAY_UP_NEXT_FMT), others);
  else
    snprintf(next, sizeof(next), "%s", tr(STR_TODAY_SHELF));
  const int textRight = right_ - chrome::kChevronWidth - kGap;
  const int nw = renderer.getTextWidth(SMALL_FONT_ID, next);
  if (textRight - nw < pill.x + pill.width + kGap) return;
  renderer.drawText(SMALL_FONT_ID, textRight - nw, pillY + (kBigPillH - smallH) / 2, next);
  chrome::chevron(renderer, right_, pillY + kBigPillH / 2);
  addTarget(Rect{textRight - nw - kGap, pillY - kGap, right_ - textRight + nw + kGap, kBigPillH + kGap * 2},
            HitKind::OpenShelf);
}

int TodayHomeUi::pillAt(const int x, const int y, const char* label, const bool solid, const HitKind kind,
                        const std::string& id) {
  const int w = chrome::pillWidth(renderer, SMALL_FONT_ID, label);
  chrome::pill(renderer, Rect{x, y, w, kPillH}, SMALL_FONT_ID, label, solid);
  addTarget(Rect{x - kGap / 2, y - kGap, w + kGap, kPillH + kGap * 2}, kind, 0, id);
  return x + w + kGap * 2;
}

int TodayHomeUi::drawTask(const int top, const uint32_t now) {
  const int bottom = slotBottom_;
  const int smallH = lineH(renderer, SMALL_FONT_ID);
  if (!today_.hasFocus)
    return top + plannerui::wrapped(renderer, UI_10_FONT_ID, side_, top, right_ - side_,
                                    today_.valid ? tr(STR_TODAY_FOCUS_EMPTY) : tr(STR_TODAY_OFFLINE), 3);
  const planner::Row& row = today_.focus;
  shown_.push_back(row.id);
  const bool doing = row.status == "doing";
  const int textW = right_ - side_ - (row.important ? plannerui::kLampW : 0);
  int y = top;
  int titleFont = UI_12_FONT_ID;
  if (doing) {
    // Minutes since it started, in thin numerals; ticks by partial refresh.
    timerRect_ = Rect{side_, y, right_ - side_, kNumeralDigitH + kGap / 2};
    hasTimer_ = true;
    drawTimer(now);
    y += timerRect_.height + kGap;
    titleFont = UI_10_FONT_ID;
  }
  const int titleH = lineH(renderer, titleFont);
  if (row.important) plannerui::lamp(renderer, right_, y + titleH / 2);
  const bool hasStep = !row.step.empty() && !doing;
  const std::string meta = row.meta.empty() ? row.when : row.meta;
  // Title, next step, meta, then the pills one gap below: as many title lines as leave room.
  const int below = (hasStep ? smallH + kGap / 2 : 0) + (meta.empty() ? 0 : smallH + kGap / 2) + kGap * 2 + kPillH;
  const int maxLines = std::clamp((bottom - y - below) / titleH, 1, doing ? 2 : 3);
  y += plannerui::wrapped(renderer, titleFont, side_, y, textW, row.title, maxLines);
  if (hasStep) {
    char step[160];
    snprintf(step, sizeof(step), tr(STR_TODAY_STEP_FMT), row.step.c_str());
    plannerui::line(renderer, SMALL_FONT_ID, side_, y + kGap / 2, right_ - side_, step);
    y += smallH + kGap / 2;
  }
  if (!meta.empty() && y + smallH + kGap * 2 + kPillH <= bottom) {
    plannerui::line(renderer, SMALL_FONT_ID, side_, y + kGap / 2, right_ - side_, meta);
    y += smallH + kGap / 2;
  }
  addTarget(Rect{side_, top, right_ - side_, std::max(chrome::kTouch, y - top)}, HitKind::FocusOpen, 0, row.id);

  const int pillY = std::min(y + kGap * 2, bottom - kPillH);
  int x = side_;
  if (doing) {
    x = pillAt(x, pillY, tr(STR_TODAY_DONE), true, HitKind::FocusDone, row.id);
    pillAt(x, pillY, tr(STR_TODAY_PUT_DOWN), false, HitKind::FocusPutDown, row.id);
  } else {
    x = pillAt(x, pillY, tr(STR_TODAY_START_FOCUS), false, HitKind::FocusStart, row.id);
    pillAt(x, pillY, tr(STR_TODAY_DONE), true, HitKind::FocusDone, row.id);
  }
  return pillY + kPillH;
}

void TodayHomeUi::drawTimer(const uint32_t now) {
  if (!hasTimer_) return;
  const Rect& r = timerRect_;
  const int baseline = r.y + kNumeralDigitH;
  if (slotMode_ == Mode::NextEvent) {
    // The wait for the next event, beside its time.
    const int minutes = todayfocus::minutesLeft(today_.nextEvent.minutes, today_.ts, now);
    char wait[48];
    if (minutes > 0)
      snprintf(wait, sizeof(wait), tr(STR_TODAY_EVENT_IN_FMT), minutes);
    else
      snprintf(wait, sizeof(wait), "%s", minutes == 0 ? tr(STR_TODAY_EVENT_NOW) : tr(STR_TODAY_EVENT_STARTED));
    renderer.drawText(SMALL_FONT_ID, r.x, baseline - renderer.getFontAscenderSize(SMALL_FONT_ID), wait);
    return;
  }
  const uint32_t started = today_.focus.startedAt;
  char digits[12];
  if (now && started && now >= started)
    snprintf(digits, sizeof(digits), "%u", static_cast<unsigned>((now - started) / 60));
  else
    snprintf(digits, sizeof(digits), "--");
  renderer.drawText(kNumeralFont, r.x - kNumeralBearing, baseline - renderer.getFontAscenderSize(kNumeralFont), digits);
  const int unitX = r.x - kNumeralBearing + renderer.getTextWidth(kNumeralFont, digits) + kGap;
  renderer.drawText(SMALL_FONT_ID, unitX, baseline - renderer.getFontAscenderSize(SMALL_FONT_ID),
                    tr(STR_TODAY_MINUTES));
}

int TodayHomeUi::drawBrief(const int top) {
  const int bottom = slotBottom_;
  const int bodyH = lineH(renderer, UI_10_FONT_ID);
  const int smallH = lineH(renderer, SMALL_FONT_ID);
  const planner::Brief& brief = today_.brief;
  const bool fresh = brief.valid && (brief.day.empty() || brief.day == today_.day);
  const bool evening = fresh && brief.kind == planner::Brief::Kind::Evening;

  // BoBo's words, else a rule-based line from the day.
  std::string text;
  if (fresh && !brief.text.empty()) {
    text = brief.text;
    // These words are that period's job row (brief:<day>:morning|day|evening): not again below.
    static constexpr const char* kKinds[] = {"morning", "day", "evening"};
    shown_.push_back("brief:" + (brief.day.empty() ? today_.day : brief.day) + ":" +
                     kKinds[static_cast<int>(brief.kind)]);
  } else if (!today_.valid) {
    text = plan_ == Plan::Loading ? tr(STR_TODAY_SYNCING_LONG) : tr(STR_TODAY_OFFLINE);
  } else {
    const int left = planner::todayLeft(today_);
    const std::string* first = today_.hasFocus             ? &today_.focus.title
                               : !today_.taskRows.empty()  ? &today_.taskRows.front().title
                               : !today_.eventRows.empty() ? &today_.eventRows.front().title
                                                           : nullptr;
    char line[200];
    if (left > 0 && first)
      snprintf(line, sizeof(line), tr(STR_TODAY_BRIEF_RULE_FMT), left, first->c_str());
    else
      snprintf(line, sizeof(line), "%s", tr(STR_TODAY_FREE));
    text = line;
  }
  int y = top;
  const auto lines = plannerui::wrapLines(renderer, UI_10_FONT_ID, text, right_ - side_, 3);
  for (const auto& l : lines) {
    renderer.drawText(UI_10_FONT_ID, side_, y, l.c_str());
    y += bodyH + kBriefLeading;
  }
  int end = y - kBriefLeading;
  y = end + kGap;

  // Up to three numbered items: numeral, shape, title, lamp, when.
  const int pillRoom = evening ? kPillH + kGap : 0;
  int n = 0;
  if (fresh) {
    for (const auto& item : brief.items) {
      if (y + kBriefItemH > bottom - pillRoom) break;
      const planner::Row* row = findRow(today_, item.id);
      const int cy = y + kBriefItemH / 2;
      char num[12];
      snprintf(num, sizeof(num), "%d", ++n);
      renderer.drawText(UI_10_FONT_ID, side_, cy - bodyH / 2, num);
      const int gx = side_ + kBriefNumW + kBriefGlyphD / 2;
      const planner::Glyph kind = row ? planner::glyphOf(*row) : planner::Glyph::Human;
      const planner::GlyphState state = row ? planner::stateOf(*row) : planner::GlyphState::Todo;
      plannerui::glyph(renderer, kind, state, gx, cy, kBriefGlyphD);
      int right = right_;
      if (row && row->important && !row->done()) {
        plannerui::lamp(renderer, right, cy);
        right -= plannerui::kLampW;
      }
      const char* when = row ? (!row->time.empty() ? row->time.c_str() : row->when.c_str()) : "";
      if (when[0]) {
        const auto meta = renderer.truncatedText(SMALL_FONT_ID, when, (right_ - side_) / 3);
        const int mw = renderer.getTextWidth(SMALL_FONT_ID, meta.c_str());
        renderer.drawText(SMALL_FONT_ID, right - mw, cy - smallH / 2, meta.c_str());
        right -= mw + kGap * 2;
      }
      const int tx = side_ + kBriefNumW + kBriefGlyphD + kBriefTitleGap;
      plannerui::line(renderer, UI_10_FONT_ID, tx, cy - bodyH / 2, right - tx, item.title);
      if (!item.id.empty()) {
        shown_.push_back(item.id);
        if (row && row->needsReview) {
          // A proposal: the yes / no lives in 事项, never under a stray tap here.
          addTarget(Rect{side_, y, right_ - side_, kBriefItemH}, HitKind::SeeAll);
        } else {
          addTarget(Rect{side_, y, right_ - side_, kBriefItemH}, HitKind::RowOpen, 0, item.id);
          if (state == planner::GlyphState::Todo && kind != planner::Glyph::Event)
            addTarget(Rect{side_ - kGap, y, tx - side_, kBriefItemH}, HitKind::RowCheck, 0, item.id);
        }
      }
      y += kBriefItemH;
      end = y;
    }
  }
  if (evening && end + kGap + kPillH <= bottom) {
    pillAt(side_, end + kGap, tr(STR_TODAY_WRITE_JOURNAL), true, HitKind::Journal, {});
    end += kGap + kPillH;
  }
  return end;
}

int TodayHomeUi::drawNextEvent(const int top, const uint32_t now) {
  const planner::NextEvent& e = today_.nextEvent;
  const int titleH = lineH(renderer, UI_12_FONT_ID);
  const int smallH = lineH(renderer, SMALL_FONT_ID);
  shown_.push_back(e.id);
  // The start time in thin numerals, the wait beside it (ticks each minute).
  const int baseline = top + kNumeralDigitH;
  renderer.drawText(kNumeralFont, side_ - kNumeralBearing, baseline - renderer.getFontAscenderSize(kNumeralFont),
                    e.time.c_str());
  const int waitX = side_ - kNumeralBearing + renderer.getTextWidth(kNumeralFont, e.time.c_str()) + kGap * 2;
  timerRect_ = Rect{waitX, top, right_ - waitX, kNumeralDigitH + kGap / 2};
  hasTimer_ = true;
  drawTimer(now);
  int y = baseline + kGap * 2;
  y += plannerui::wrapped(renderer, UI_12_FONT_ID, side_, y, right_ - side_, e.title, 2);
  if (!e.where.empty()) {
    plannerui::line(renderer, SMALL_FONT_ID, side_, y + kGap / 2, right_ - side_, e.where);
    y += smallH + kGap / 2;
  }
  addTarget(Rect{side_, top, right_ - side_, std::max(titleH, y - top)}, HitKind::FocusOpen, 0, e.id);
  return y;
}

// ---- lower half ------------------------------------------------------------

void TodayHomeUi::drawLower(const uint32_t now) {
  chrome::rule(renderer, side_, lowerRule_, right_ - side_);
  rowsNote_ = RowsNote::None;
  // Every module draws in [lowerRule_, footerRule_).
  switch (lower_) {
    case CrossPointSettings::TODAY_LOWER_APPS:
      drawLowerApps();
      break;
    case CrossPointSettings::TODAY_LOWER_READING:
      drawLowerBooks();
      break;
    case CrossPointSettings::TODAY_LOWER_POMODORO:
      drawLowerPomodoro();
      break;
    default:
      drawSchedule(now);
      break;
  }
}

int TodayHomeUi::lowerLabel(const char* label, const char* link, const HitKind linkKind) {
  const int smallH = lineH(renderer, SMALL_FONT_ID);
  const int labelY = lowerRule_ + kLabelGap;
  const int bandH = smallH + kLabelGap * 2;
  chrome::sectionLabel(renderer, side_, labelY, label);
  Hit stop;
  stop.kind = linkKind;
  if (link) {
    // A link on the right: "应用 >".
    const int lw = renderer.getTextWidth(SMALL_FONT_ID, link);
    const int lx = right_ - chrome::kChevronWidth - kGap - lw;
    renderer.drawText(SMALL_FONT_ID, lx, labelY, link);
    chrome::chevron(renderer, right_, labelY + smallH / 2);
    addTarget(Rect{lx - kGap, lowerRule_, right_ - lx + kGap, bandH}, linkKind);
    addStop(Rect{lx - kGap, labelY - kGap / 2, right_ - lx + kGap, smallH + kGap}, stop);
  } else if (linkKind != HitKind::None) {
    // The label itself opens: "番茄钟 >".
    const int chevronRight = side_ + chrome::sectionLabelWidth(renderer, label) + kCaretGap + chrome::kChevronWidth;
    chrome::chevron(renderer, chevronRight, labelY + smallH / 2);
    addTarget(Rect{side_, lowerRule_, chevronRight + kGap - side_, bandH}, linkKind);
    addStop(Rect{side_, labelY - kGap / 2, chevronRight - side_, smallH + kGap}, stop);
  }
  return labelY + smallH + kGridGap;
}

void TodayHomeUi::drawLowerApps() {
  const int smallH = lineH(renderer, SMALL_FONT_ID);
  const int top = lowerLabel(tr(STR_HOME3_APPS_LABEL), apps_.empty() ? nullptr : tr(STR_TAB_APPS),
                             apps_.empty() ? HitKind::None : HitKind::OpenApps);
  if (apps_.empty()) {
    drawMessage(tr(STR_HOME3_APPS_EMPTY), top + kGap, HitKind::OpenApps, tr(STR_TAB_APPS));
    return;
  }
  // Up to two rows of four round keys, newest first; the keys shrink to fit.
  const int avail = footerRule_ - kGap - top;
  const int cellW = (right_ - side_) / kAppCols;
  const int labelH = appLabelHeight(smallH);
  const int total = static_cast<int>(apps_.size());
  auto keyFor = [&](const int rows) {
    return std::min({ui::keys::kAppKey, cellW - kGap * 2, (avail - (rows - 1) * kAppRowGap) / rows - labelH});
  };
  int rows = std::min(kAppRows, (total + kAppCols - 1) / kAppCols);
  if (rows > 1 && keyFor(rows) < chrome::kTouch) rows = 1;
  const int d = std::max(1, keyFor(rows));
  const int count = std::min(total, rows * kAppCols);
  const int cellH = d + labelH;
  const int used = rows * cellH + (rows - 1) * kAppRowGap;
  const int y0 = top + std::max(0, (avail - used) / 2);
  for (int i = 0; i < count; ++i) {
    const RecentApp& entry = apps_[i];
    const Rect cell{side_ + (i % kAppCols) * cellW, y0 + (i / kAppCols) * (cellH + kAppRowGap), cellW, cellH};
    appicon::drawKey(renderer, entry.app, &entry.icon, cell.x + cellW / 2, cell.y + d / 2, d, cellW - kGap, false);
    addTarget(cell, HitKind::App, 0, entry.app.id);
    Hit stop;
    stop.kind = HitKind::App;
    stop.id = entry.app.id;
    addStop(cell, stop);
  }
}

void TodayHomeUi::drawLowerBooks() {
  const int smallH = lineH(renderer, SMALL_FONT_ID);
  const int top = lowerLabel(tr(STR_HOME3_BOOKS_LABEL), tr(STR_TODAY_SHELF), HitKind::OpenShelf);
  if (books_.empty()) {
    drawMessage(tr(STR_NO_OPEN_BOOK), top + kGap, HitKind::OpenShelf, tr(STR_TODAY_SHELF));
    return;
  }
  // A row of covers, each with its short title and how far.
  const int cellW = (right_ - side_ + kBookGap) / kBookCols;
  const int textH = bookLabelHeight(smallH);
  int coverW = cellW - kBookGap - kShadow;
  int coverH = coverW * 3 / 2;
  const int maxH = footerRule_ - kGap - top - textH - kShadow;
  if (coverH > maxH) {
    coverH = std::max(0, maxH);
    coverW = coverH * 2 / 3;
  }
  // A height-bound cover is narrower than its cell: spread the three over the full width instead of leaving the
  // slack at the right.
  const int pitch = (right_ - side_ - (coverW + kShadow)) / (kBookCols - 1);
  const int count = std::min<int>(static_cast<int>(books_.size()), kBookCols);
  const int y0 = top + std::max(0, (footerRule_ - kGap - top - (coverH + kShadow + textH)) / 2);
  for (int i = 0; i < count; ++i) {
    const HomeBook& book = books_[i];
    const Rect cover{side_ + i * pitch, y0, coverW, coverH};
    const std::string dir = book.bookId.empty() ? std::string() : WeReadStore::bookDirectory(book.bookId.c_str());
    renderer.fillRect(cover.x + cover.width, cover.y + kShadow, kShadow, cover.height, true);
    renderer.fillRect(cover.x + kShadow, cover.y + cover.height, cover.width, kShadow, true);
    drawBookCover(book, dir, cover, /*exactSize=*/false);
    renderer.drawRect(cover.x, cover.y, cover.width, cover.height, true);
    const int ty = cover.y + coverH + kShadow + kGap / 2;
    plannerui::line(renderer, SMALL_FONT_ID, cover.x, ty, coverW + kShadow, book.title);
    if (book.progress >= 0) {
      char percent[8];
      snprintf(percent, sizeof(percent), "%d%%", std::clamp(book.progress, 0, 100));
      renderer.drawText(SMALL_FONT_ID, cover.x, ty + smallH, percent);
    }
    const Rect cell{cover.x, cover.y, coverW + kShadow, ty + smallH * 2 - cover.y};
    addTarget(cell, HitKind::Book, i);
    Hit stop;
    stop.kind = HitKind::Book;
    stop.index = i;
    addStop(cell, stop);
  }
}

void TodayHomeUi::drawLowerPomodoro() {
  const int smallH = lineH(renderer, SMALL_FONT_ID);
  const int top = lowerLabel(tr(STR_POMO_LABEL), nullptr, HitKind::PomoOpen);
  // Today's rounds as tomatoes beside the label.
  drawTomatoes(right_, lowerRule_ + kLabelGap + smallH / 2, pomo_.today);
  // The block sits centred in the panel.
  const int bottom = footerRule_ - kGap;
  const int blockH = pomoBlockHeight(lineH(renderer, UI_10_FONT_ID));
  drawPomoBlock(top + std::max(0, (bottom - top - blockH) / 2), bottom, false);
}

void TodayHomeUi::drawTomatoes(const int right, const int cy, const int count) {
  if (count <= 0) return;
  const int smallH = lineH(renderer, SMALL_FONT_ID);
  const int shown = std::min(count, kMaxTomatoes);
  int x = right;
  if (count > shown) {
    char more[12];
    snprintf(more, sizeof(more), "+%d", count - shown);
    const int mw = renderer.getTextWidth(SMALL_FONT_ID, more);
    renderer.drawText(SMALL_FONT_ID, right - mw, cy - smallH / 2, more);
    x -= mw + kTomatoGap;
  }
  for (int i = 0; i < shown; ++i) {
    x -= kTomatoD;
    chrome::fillCircle(renderer, x, cy - kTomatoD / 2, kTomatoD);
    x -= kTomatoGap;
  }
}

int TodayHomeUi::drawPomoBlock(const int top, const int bottom, const bool inSlot) {
  const pomodoro::Snapshot& p = pomo_;
  const int dynH = lineH(renderer, UI_10_FONT_ID) + kGap + kNumeralDigitH + kPomoTrackGap + kTrackH + kGap / 2;
  const Rect dyn{side_, top, right_ - side_, dynH};
  if (pomoRectCount_ < static_cast<int>(pomoRects_.size())) pomoRects_[pomoRectCount_++] = dyn;
  drawPomoDynamic(dyn);

  // 开始专注 25 分钟 | 暂停 结束 | 继续 结束. The lower panel's pills are button stops
  // (the slot page's stop is the slot itself, which opens the app).
  const int pillY = std::min(top + dynH + kGap * 2, bottom - kPillH);
  int x = side_;
  auto pill = [&](const char* label, const bool solid, const HitKind kind) {
    x = pillAt(x, pillY, label, solid, kind, {});
    if (!inSlot) addStop(targets_.back().rect, targets_.back().hit);
  };
  if (p.running()) {
    pill(tr(STR_POMO_PAUSE), false, HitKind::PomoPause);
    pill(tr(STR_POMO_STOP), false, HitKind::PomoStop);
  } else if (p.paused()) {
    pill(tr(STR_POMO_RESUME), true, HitKind::PomoResume);
    pill(tr(STR_POMO_STOP), false, HitKind::PomoStop);
  } else {
    char start[48];
    snprintf(start, sizeof(start), p.focus() ? tr(STR_POMO_START_FOCUS_FMT) : tr(STR_POMO_START_BREAK_FMT),
             static_cast<unsigned>(p.length / 60));
    pill(start, true, HitKind::PomoStart);
    // A break is due: 结束 goes back to a focus round instead.
    if (!p.focus()) pill(tr(STR_POMO_STOP), false, HitKind::PomoStop);
  }
  return pillY + kPillH;
}

void TodayHomeUi::drawPomoDynamic(const Rect& r) {
  const pomodoro::Snapshot& p = pomo_;
  const int bodyH = lineH(renderer, UI_10_FONT_ID);
  const unsigned minutes = p.remainingMinutes();
  const bool focus = p.focus();
  char state[96];
  if (p.running()) {
    std::tm at{};
    if (!awakeDraw_ && localTime(p.endEpoch, at)) {
      // The sleep screen stands still: when it ends, not how long is left.
      char ends[32];
      snprintf(ends, sizeof(ends), tr(STR_POMO_ENDS_AT_FMT), at.tm_hour, at.tm_min);
      snprintf(state, sizeof(state), "%s · %s", focus ? tr(STR_POMO_PHASE_FOCUS) : tr(STR_POMO_PHASE_SHORT), ends);
    } else {
      snprintf(state, sizeof(state), focus ? tr(STR_POMO_FOCUS_LEFT_FMT) : tr(STR_POMO_BREAK_LEFT_FMT), minutes);
    }
  } else if (p.paused()) {
    snprintf(state, sizeof(state), tr(STR_POMO_PAUSED_LEFT_FMT), minutes);
  } else {
    snprintf(state, sizeof(state), "%s", focus ? tr(STR_POMO_IDLE) : tr(STR_POMO_BREAK_DUE));
  }
  plannerui::line(renderer, UI_10_FONT_ID, r.x, r.y, r.width, state);

  // The minutes left in thin numerals, the round on the right of their baseline.
  const int baseline = r.y + bodyH + kGap + kNumeralDigitH;
  char digits[12];
  snprintf(digits, sizeof(digits), "%u", minutes);
  renderer.drawText(kNumeralFont, r.x - kNumeralBearing, baseline - renderer.getFontAscenderSize(kNumeralFont), digits);
  const int unitX = r.x - kNumeralBearing + renderer.getTextWidth(kNumeralFont, digits) + kGap;
  const int smallTop = baseline - renderer.getFontAscenderSize(SMALL_FONT_ID);
  renderer.drawText(SMALL_FONT_ID, unitX, smallTop, tr(STR_TODAY_MINUTES));
  const unsigned per = std::max<unsigned>(1, p.roundsPerCycle);
  const unsigned round = focus ? std::min<unsigned>(p.rounds + 1u, per) : std::max<unsigned>(1, p.rounds);
  char rounds[32];
  snprintf(rounds, sizeof(rounds), tr(STR_POMO_ROUND_FMT), round, per);
  const int rw = renderer.getTextWidth(SMALL_FONT_ID, rounds);
  renderer.drawText(SMALL_FONT_ID, r.x + r.width - rw, smallTop, rounds);

  // How much of the phase has run.
  const uint32_t length = std::max<uint32_t>(1, p.length);
  const int percent = p.active() ? static_cast<int>((length - std::min(p.remaining, length)) * 100 / length) : 0;
  chrome::progressTrack(renderer, Rect{r.x, baseline + kPomoTrackGap, r.width, kTrackH}, percent);
  drawnPomoMinutes_ = minutes;
}

void TodayHomeUi::drawSchedule(const uint32_t now) {
  const int smallH = lineH(renderer, SMALL_FONT_ID);
  const int labelY = lowerRule_ + kLabelGap;
  chrome::sectionLabel(renderer, side_, labelY, tr(STR_TODAY_TITLE));

  // Focus time and progress: "专注 3小时05分 · 完成 3/7".
  char stats[96] = {};
  if (plan_ != Plan::SignedOut && today_.valid) {
    const int total = planner::todayTotal(today_);
    const int done = today_.focusStats.valid ? today_.focusStats.done : today_.done;
    const int minutes = today_.focusStats.valid ? today_.focusStats.minutes : 0;
    if (minutes > 0) {
      char time[32];
      formatDuration(time, sizeof(time), minutes);
      snprintf(stats, sizeof(stats), tr(STR_TODAY_STATS_FMT), time, done, std::max(total, done));
    } else if (done > 0) {
      snprintf(stats, sizeof(stats), tr(STR_TODAY_DONE_OF_FMT), done, std::max(total, done));
    } else if (today_.focusStats.valid) {
      snprintf(stats, sizeof(stats), "%s", tr(STR_TODAY_NO_FOCUS));
    }
    addTarget(Rect{side_, lowerRule_, right_ - side_, smallH + kLabelGap * 2}, HitKind::SeeAll);
  }
  if (stats[0]) {
    const int sw = renderer.getTextWidth(SMALL_FONT_ID, stats);
    renderer.drawText(SMALL_FONT_ID, right_ - sw, labelY, stats);
  }
  gridY_ = labelY + smallH + kGridGap;
  drawGrid(now);
  drawRows(gridY_ + timegrid::height(renderer) + kRowsGap);
}

void TodayHomeUi::drawGrid(const uint32_t now) {
  // The snapshot's levels count only on its own planner day.
  const int startHour = today_.heat.valid ? today_.heat.startHour : 0;
  bool current = today_.valid;
  std::tm day{};
  if (current && now && localTime(now - static_cast<uint32_t>(startHour) * 3600, day)) {
    planner::Date d;
    d.year = day.tm_year + 1900;
    d.month = day.tm_mon + 1;
    d.day = day.tm_mday;
    current = planner::formatDate(d) == today_.day;
  }
  timegrid::Cells cells;
  hasGrid_ = timegrid::build(today_.heat, current, localMinutes(now), cells);
  if (!hasGrid_) return;
  gridRect_ = timegrid::draw(renderer, cells, side_, gridY_, right_ - side_);
  drawnQuarter_ = cells.now;
}

int TodayHomeUi::drawMessage(const char* text, const int y, const HitKind action, const char* actionLabel) {
  const int width = right_ - side_;
  int textW = width;
  int pillW = 0;
  if (actionLabel) {
    pillW = chrome::pillWidth(renderer, SMALL_FONT_ID, actionLabel);
    textW = width - pillW - kGap * 2;
  }
  const int used = plannerui::wrapped(renderer, UI_10_FONT_ID, side_, y, textW, text, 3);
  const int height = std::max(used, actionLabel ? kPillH : 0);
  if (actionLabel) {
    const Rect pill{right_ - pillW, y + (height - kPillH) / 2, pillW, kPillH};
    chrome::pill(renderer, pill, SMALL_FONT_ID, actionLabel, true);
    const Rect hit{pill.x - kGap, pill.y - kGap, pill.width + kGap * 2, pill.height + kGap * 2};
    addTarget(hit, action);
    Hit stop;
    stop.kind = action;
    addStop(pill, stop);
  } else if (action != HitKind::None) {
    addTarget(Rect{side_, y, width, height}, action);
  }
  return y + height;
}

void TodayHomeUi::drawRows(int y) {
  const int rowH = plannerui::agendaRowHeight(renderer);
  const int smallH = lineH(renderer, SMALL_FONT_ID);
  if (plan_ == Plan::SignedOut) {
    drawMessage(tr(STR_TODAY_SIGN_IN), y + kGap, HitKind::SignIn, tr(STR_CLOUD_SIGN_IN));
    return;
  }
  if (!today_.valid) {
    const bool loading = plan_ == Plan::Loading;
    const char* text = loading                  ? tr(STR_TODAY_SYNCING_LONG)
                       : plan_ == Plan::Offline ? tr(STR_TODAY_OFFLINE)
                                                : tr(STR_PLANNER_FAILED);
    drawMessage(text, y + kGap, loading ? HitKind::None : HitKind::Refresh, loading ? nullptr : tr(STR_RETRY));
    return;
  }
  const int fit = std::max(0, (footerRule_ - kGap - y) / rowH);
  const auto entries = planner::todayAgenda(today_, shown_, static_cast<size_t>(std::min(kMaxRows, fit)));
  if (entries.empty()) {
    // "明天 · 报名雅思考试 等 2 件": the cloud's `more` counts the others.
    auto upcomingLine = [](char* out, const size_t size, const planner::Upcoming& u) {
      if (u.more > 0)
        snprintf(out, size, tr(STR_TODAY_UPCOMING_TOTAL_FMT), u.day.c_str(), u.title.c_str(), u.more + 1);
      else
        snprintf(out, size, "%s · %s", u.day.c_str(), u.title.c_str());
    };
    if (!planner::todayHasOpen(today_)) {
      // A free day: say so kindly, with what comes next.
      rowsNote_ = RowsNote::FreeDay;
      y = drawMessage(tr(STR_TODAY_FREE), y + kGap, HitKind::SeeAll, nullptr) + kGap / 2;
      const int top = y;
      for (const auto& u : today_.upcoming) {
        if (y + smallH > footerRule_ - kGap) break;
        char line[160];
        upcomingLine(line, sizeof(line), u);
        plannerui::line(renderer, SMALL_FONT_ID, side_, y, right_ - side_, line);
        y += smallH;
      }
      if (y > top) addTarget(Rect{side_, top, right_ - side_, y - top}, HitKind::SeeAll);
      return;
    }
    // Everything still open today is in the focus slot above (the jobs left
    // would be rows): the next useful thing instead, tomorrow, else a quiet line.
    if (!today_.upcoming.empty()) {
      rowsNote_ = RowsNote::Upcoming;
      char line[160];
      upcomingLine(line, sizeof(line), today_.upcoming.front());
      const int bodyH = lineH(renderer, UI_10_FONT_ID);
      const int h = std::max(bodyH + kGap * 2, chrome::kTouch * 3 / 4);
      const int textW = right_ - side_ - chrome::kChevronWidth - kGap * 2;
      plannerui::line(renderer, UI_10_FONT_ID, side_, y + (h - bodyH) / 2, textW, line);
      chrome::chevron(renderer, right_, y + h / 2);
      const Rect hit{side_, y, right_ - side_, h};
      addTarget(hit, HitKind::SeeAll);
      Hit stop;
      stop.kind = HitKind::SeeAll;
      addStop(hit, stop);
    } else {
      rowsNote_ = RowsNote::AllAbove;
      plannerui::line(renderer, SMALL_FONT_ID, side_, y + kGap, right_ - side_, tr(STR_TODAY_ALL_ABOVE));
      addTarget(Rect{side_, y, right_ - side_, smallH + kGap * 2}, HitKind::SeeAll);
    }
    return;
  }
  const char* review = tr(STR_TODAY_REVIEW_META);
  for (const auto& entry : entries) {
    Hit stop;
    if (entry.ask) {
      // A2-2: BoBo asks about a capsule. An event row (BoBo 胶囊请求您的回答 over the
      // question) that opens the item's conversation, where the answer is given.
      const planner::Ask& ask = *entry.ask;
      plannerui::AgendaLine line;
      line.time = ask.time.c_str();
      line.title = tr(STR_TODAY_ASK_TITLE);
      line.meta = ask.question.empty() ? ask.title.c_str() : ask.question.c_str();
      line.glyph = planner::Glyph::Event;
      // More than one question: the first one's pill counts them all and opens 待你回复.
      char all[32] = "";
      const bool counted = &ask == &today_.asks.front() && planner::showsAskCount(today_);
      if (counted) {
        snprintf(all, sizeof(all), tr(STR_TODAY_ASKS_ALL_FMT), today_.askCount);
        line.pills[0] = all;
      }
      const auto hit = plannerui::agendaRow(renderer, line, side_, y, right_ - side_);
      stop.kind = HitKind::ThreadOpen;
      stop.id = ask.id;
      addTarget(hit.row, stop.kind, 0, ask.id);
      if (counted && hit.pillCount > 0) addTarget(hit.pills[0], HitKind::AskInbox);  // on top of the row
      addStop(hit.row, stop);
    } else if (entry.card) {
      // A due reminder card: a ◇ row whose pills are its first two choices.
      const planner::Card& card = *entry.card;
      std::string meta = card.when;
      if (!card.step.empty()) meta += (meta.empty() ? "" : " · ") + card.step;
      plannerui::AgendaLine line;
      line.title = card.title.c_str();
      line.meta = meta.c_str();
      line.glyph = planner::Glyph::Mixed;
      line.important = card.star >= 4;
      const int options = std::min<int>(2, card.options.size());
      for (int i = 0; i < options; ++i) line.pills[i] = card.options[i].label.c_str();
      const auto hit = plannerui::agendaRow(renderer, line, side_, y, right_ - side_);
      for (int i = 0; i < options; ++i) addTarget(hit.pills[i], HitKind::CardOption, i, card.id, card.options[i].key);
      if (options) {
        stop.kind = HitKind::CardOption;
        stop.id = card.id;
        stop.key = card.options[0].key;
      }
      addStop(hit.row, stop);
    } else {
      const planner::Row& row = *entry.row;
      std::string meta = plannerui::metaOf(row);
      if (row.needsReview) meta = meta.empty() ? std::string(review) : meta + " · " + review;
      auto rowLine = plannerui::lineOf(row, meta);
      // BoBo waits for the user's answer on it (A2-2): 待你回答, and the row opens the conversation.
      const bool awaiting = !row.needsReview && planner::awaitsAnswer(row);
      if (awaiting) rowLine.pills[0] = tr(STR_TASK_AWAITING);
      const auto hit = plannerui::agendaRow(renderer, rowLine, side_, y, right_ - side_);
      if (row.needsReview) {
        // A proposal: any tap goes to 事项, where the explicit 好 / 不用 lives.
        stop.kind = HitKind::SeeAll;
        addTarget(hit.row, stop.kind);
      } else if (row.job) {
        // BoBo's own job (早报 / 晚报): its words when delivered.
        stop.kind = HitKind::JobOpen;
        stop.id = row.id;
        addTarget(hit.row, stop.kind, 0, row.id);
      } else if (!row.id.empty()) {
        // BoBo waits for the user's answer on it (A2-2): the row opens the conversation.
        const HitKind open = row.turn == "me" ? HitKind::ThreadOpen : HitKind::RowOpen;
        addTarget(hit.row, open, 0, row.id);
        if (!row.event && !row.done()) addTarget(hit.glyph, HitKind::RowCheck, 0, row.id);
        stop.kind = open;
        stop.id = row.id;
      }
      addStop(hit.row, stop);
    }
    y += rowH;
  }
}

void TodayHomeUi::drawFooter() {
  const int smallH = lineH(renderer, SMALL_FONT_ID);
  chrome::rule(renderer, side_, footerRule_, right_ - side_);
  const int y = footerRule_ + kFooterGap;
  const int cy = y + smallH / 2;
  const int bottom = y + smallH + kFooterGap;

  // Right: everything of the day, in 事项.
  int leftLimit = right_;
  if (plan_ != Plan::SignedOut && today_.valid) {
    char all[48];
    snprintf(all, sizeof(all), tr(STR_TODAY_ALL_FMT), planner::todayTotal(today_));
    const int aw = renderer.getTextWidth(SMALL_FONT_ID, all);
    const int ax = right_ - chrome::kChevronWidth - kGap - aw;
    renderer.drawText(SMALL_FONT_ID, ax, y, all);
    chrome::chevron(renderer, right_, cy);
    const Rect hit{ax - kGap, footerRule_, right_ - ax + kGap, bottom - footerRule_};
    addTarget(hit, HitKind::SeeAll);
    Hit stop;
    stop.kind = HitKind::SeeAll;
    addStop(Rect{ax - kGap, y - kGap / 2, right_ - ax + kGap, smallH + kGap}, stop);
    leftLimit = ax - kGap * 3;
  }

  // Left: today's 闪念 and the recordings still waiting for upload.
  plannerui::capsuleGlyph(renderer, side_, cy);
  char text[96];
  const int captured = today_.valid ? today_.capsulesToday : -1;
  if (captured > 0)
    snprintf(text, sizeof(text), tr(STR_TODAY_CAPSULES_FMT), captured);
  else
    snprintf(text, sizeof(text), "%s", tr(STR_TODAY_CAPSULE_HINT));
  if (pendingUploads_ > 0) {
    const size_t used = strlen(text);
    snprintf(text + used, sizeof(text) - used, tr(STR_TODAY_PENDING_UPLOADS_FMT), pendingUploads_);
  }
  const int tx = side_ + kCapsuleTextX;
  const int maxW = std::max(0, leftLimit - tx - chrome::kChevronWidth - kGap * 2);
  const auto shown = renderer.truncatedText(SMALL_FONT_ID, text, maxW);
  renderer.drawText(SMALL_FONT_ID, tx, y, shown.c_str());
  const int chevronRight = tx + renderer.getTextWidth(SMALL_FONT_ID, shown.c_str()) + kGap * 2 + chrome::kChevronWidth;
  chrome::chevron(renderer, chevronRight, cy);
  addTarget(Rect{side_, footerRule_, chevronRight + kGap - side_, bottom - footerRule_}, HitKind::Capsules);
  Hit stop;
  stop.kind = HitKind::Capsules;
  stops_.insert(stops_.end() - (plan_ != Plan::SignedOut && today_.valid ? 1 : 0),
                Target{Rect{side_, y - kGap / 2, chevronRight - side_, smallH + kGap}, stop});
}
