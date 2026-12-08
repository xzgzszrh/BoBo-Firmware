#include "PomodoroActivity.h"

#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <I18n.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>

#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include "util/TimeUtils.h"

namespace chrome = ui::chrome;
using pomodoro::Phase;

namespace {

#ifdef DIGITS_DATE_FONT_ID
constexpr int kNumeralFont = DIGITS_DATE_FONT_ID;
constexpr int kNumeralDigitH = ui::pick(37, 46);
#else
constexpr int kNumeralFont = UI_12_FONT_ID;
constexpr int kNumeralDigitH = ui::pick(17, 21);
#endif

constexpr int kTopGap = ui::pick(12, 15);
constexpr int kDial = ui::pick(320, 480);
constexpr int kDialGap = ui::pick(18, 22);
// 60 radial ticks: the time left long and bold, the time run short and thin.
constexpr int kTicks = 60;
constexpr int kTickLong = ui::pick(16, 20);
constexpr int kTickShort = ui::pick(7, 9);
constexpr int kTickBold = ui::pick(3, 4);
constexpr int kTickThin = ui::pick(1, 2);
constexpr int kPillH = ui::pick(40, 50);
constexpr int kPillGap = ui::pick(12, 15);
constexpr int kSectionGap = ui::pick(20, 25);
constexpr int kTomatoD = ui::pick(12, 14);
constexpr int kTomatoGap = ui::pick(6, 8);
constexpr int kMaxTomatoes = 12;
constexpr int kGap = ui::pick(6, 8);
constexpr int kRingGap = ui::pick(4, 5);
// Settings rows: label | value | [-] [+], or label | 开/关.
constexpr int kRowH = ui::pick(64, 80);
constexpr int kStepD = ui::pick(44, 56);
constexpr int kStepGap = ui::pick(10, 12);
constexpr int kValueW = ui::pick(96, 120);
constexpr int kSettingRows = 6;
constexpr float kPi = 3.14159265f;

int lineH(const GfxRenderer& r, const int font) { return r.getLineHeight(font); }

const char* phaseName(const Phase phase) {
  switch (phase) {
    case Phase::ShortBreak:
      return tr(STR_POMO_PHASE_SHORT);
    case Phase::LongBreak:
      return tr(STR_POMO_PHASE_LONG);
    default:
      return tr(STR_POMO_PHASE_FOCUS);
  }
}

// Steppers: the focus length moves by 1 below 5 minutes and by 5 above, the long break by 5.
uint8_t stepped(const uint8_t value, const int direction, const int step, const uint8_t lo, const uint8_t hi) {
  int v = value + direction * step;
  if (step == 5 && direction > 0 && value < 5) v = value + 1;
  if (step == 5 && direction < 0 && value <= 5) v = value - 1;
  return static_cast<uint8_t>(std::clamp(v, static_cast<int>(lo), static_cast<int>(hi)));
}

}  // namespace

PomodoroActivity::PomodoroActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("Pomodoro", renderer, mappedInput) {}

void PomodoroActivity::onEnter() {
  Activity::onEnter();
  targets_.reserve(16);
  screen_ = Screen::Main;
  selected_ = 0;
  requestUpdate();
}

void PomodoroActivity::onExit() {
  if (screen_ == Screen::Settings) leaveSettings();
  targets_.clear();
  targets_.shrink_to_fit();
  Activity::onExit();
}

void PomodoroActivity::addTarget(const Rect& rect, const Action action, const int row) {
  Target t;
  t.rect = rect;
  t.action = action;
  t.row = row;
  targets_.push_back(t);
}

void PomodoroActivity::leaveSettings() {
  if (editDirty_) pomodoro::setSettings(edit_);
  editDirty_ = false;
  screen_ = Screen::Main;
  selected_ = 0;
}

void PomodoroActivity::stepSetting(const int row, const int direction) {
  switch (row) {
    case 0:
      edit_.focusMinutes = stepped(edit_.focusMinutes, direction, 5, pomodoro::kMinFocus, pomodoro::kMaxFocus);
      break;
    case 1:
      edit_.shortMinutes = stepped(edit_.shortMinutes, direction, 1, pomodoro::kMinShort, pomodoro::kMaxShort);
      break;
    case 2:
      edit_.longMinutes = stepped(edit_.longMinutes, direction, 5, pomodoro::kMinLong, pomodoro::kMaxLong);
      break;
    case 3:
      edit_.longEvery = stepped(edit_.longEvery, direction, 1, pomodoro::kMinEvery, pomodoro::kMaxEvery);
      break;
    case 4:
      edit_.autoStart = !edit_.autoStart;
      break;
    case 5:
      edit_.haptic = !edit_.haptic;
      break;
    default:
      return;
  }
  editDirty_ = true;
}

void PomodoroActivity::act(const Target& target) {
  switch (target.action) {
    case Action::Start:
      pomodoro::start();
      break;
    case Action::Pause:
      pomodoro::pause();
      break;
    case Action::Resume:
      pomodoro::resume();
      break;
    case Action::Stop:
      pomodoro::stop();
      break;
    case Action::Skip:
      pomodoro::skip();
      break;
    case Action::OpenSettings:
      edit_ = pomodoro::settings();
      editDirty_ = false;
      screen_ = Screen::Settings;
      selected_ = 0;
      break;
    case Action::Dec:
      stepSetting(target.row, -1);
      break;
    case Action::Inc:
    case Action::Toggle:
      stepSetting(target.row, 1);
      break;
    case Action::None:
      return;
  }
  redrawQueued_ = true;
  requestUpdate();
}

void PomodoroActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (screen_ == Screen::Settings) {
      leaveSettings();
      redrawQueued_ = true;
      requestUpdate();
    } else {
      finish();
    }
    return;
  }

  // A new state or minute (the timer runs on without this screen): redraw.
  if (!redrawQueued_) {
    const pomodoro::Snapshot p = pomodoro::snapshot();
    if (p.generation != drawnGen_ || (screen_ == Screen::Main && p.remainingMinutes() != drawnMinutes_)) {
      redrawQueued_ = true;
      requestUpdate();
    }
  }

  int x = 0, y = 0;
  if (mappedInput.wasScreenTapped(x, y)) {
    // Later targets sit on top.
    for (auto it = targets_.rbegin(); it != targets_.rend(); ++it) {
      const Rect& r = it->rect;
      if (x < r.x || x >= r.x + r.width || y < r.y || y >= r.y + r.height) continue;
      haptic_feedback::touchAction();
      const Target target = *it;
      act(target);
      break;
    }
    return;
  }

  const int count = static_cast<int>(targets_.size());
  if (count == 0) return;
  using Button = MappedInputManager::Button;
  if (screen_ == Screen::Settings) {
    // Side keys pick the row, the front ones change it, Confirm flips a toggle.
    const int row = targets_[std::clamp(selected_, 0, count - 1)].row;
    auto rowStart = [&](const int r) {
      for (int i = 0; i < count; ++i)
        if (targets_[i].row == r) return i;
      return 0;
    };
    const bool up = mappedInput.wasReleased(Button::Up);
    const bool down = !up && mappedInput.wasReleased(Button::Down);
    if (up || down) {
      selected_ = rowStart((row + (down ? 1 : kSettingRows - 1)) % kSettingRows);
      requestUpdate();
    } else if (mappedInput.wasReleased(Button::Left)) {
      stepSetting(row, -1);
      requestUpdate();
    } else if (mappedInput.wasReleased(Button::Right) || mappedInput.wasReleased(Button::Confirm)) {
      stepSetting(row, 1);
      requestUpdate();
    }
    return;
  }
  if (mappedInput.wasReleased(Button::Up) || mappedInput.wasReleased(Button::Left)) {
    selected_ = (selected_ + count - 1) % count;
    requestUpdate();
  } else if (mappedInput.wasReleased(Button::Down) || mappedInput.wasReleased(Button::Right)) {
    selected_ = (selected_ + 1) % count;
    requestUpdate();
  } else if (mappedInput.wasReleased(Button::Confirm)) {
    const Target target = targets_[std::clamp(selected_, 0, count - 1)];
    act(target);
  }
}

namespace {

// The dial: 60 ticks for the time left, the minutes in thin numerals and the
// state under them (lockState replaces the app's own line).
void drawDialFace(const GfxRenderer& renderer, const int cx, const int cy, const int d, const pomodoro::Snapshot& p,
                  const char* lockState) {
  const int r = d / 2;
  const uint32_t length = std::max<uint32_t>(1, p.length);
  // Ticks still to run, from 12 o'clock clockwise after the ones already run.
  const int left = p.active() ? static_cast<int>((std::min(p.remaining, length) * kTicks + length - 1) / length)
                              : kTicks;
  for (int i = 0; i < kTicks; ++i) {
    const float a = -kPi / 2 + 2 * kPi * static_cast<float>(i) / kTicks;
    const bool remaining = i >= kTicks - left;
    const int inner = r - (remaining ? kTickLong : kTickShort);
    const float c = std::cos(a), s = std::sin(a);
    renderer.drawLine(cx + static_cast<int>(std::lround(c * inner)), cy + static_cast<int>(std::lround(s * inner)),
                      cx + static_cast<int>(std::lround(c * r)), cy + static_cast<int>(std::lround(s * r)),
                      remaining ? kTickBold : kTickThin, true);
  }

  // The minutes left in thin numerals, 分钟 under them, then the state.
  const int bodyH = lineH(renderer, UI_10_FONT_ID);
  char digits[12];
  snprintf(digits, sizeof(digits), "%u", static_cast<unsigned>(p.remainingMinutes()));
  const int baseline = cy + kNumeralDigitH / 2 - bodyH / 2;
  const int dw = renderer.getTextWidth(kNumeralFont, digits);
  renderer.drawText(kNumeralFont, cx - dw / 2, baseline - renderer.getFontAscenderSize(kNumeralFont), digits);
  const char* unit = tr(STR_TODAY_MINUTES);
  renderer.drawText(UI_10_FONT_ID, cx - renderer.getTextWidth(UI_10_FONT_ID, unit) / 2, baseline + kGap, unit);

  char state[64] = {};
  std::tm at{};
  if (lockState)
    snprintf(state, sizeof(state), "%s", lockState);
  else if (p.running() && p.endEpoch && TimeUtils::getLocalDateTime(p.endEpoch, at))
    snprintf(state, sizeof(state), tr(STR_POMO_ENDS_AT_FMT), at.tm_hour, at.tm_min);
  else if (p.paused())
    snprintf(state, sizeof(state), "%s", tr(STR_POMO_PAUSED));
  else if (!p.active())
    snprintf(state, sizeof(state), "%s", p.focus() ? tr(STR_POMO_IDLE) : tr(STR_POMO_BREAK_DUE));
  if (state[0]) {
    const auto text = renderer.truncatedText(SMALL_FONT_ID, state, d - kTickLong * 4);
    renderer.drawText(SMALL_FONT_ID, cx - renderer.getTextWidth(SMALL_FONT_ID, text.c_str()) / 2,
                      baseline + kGap + bodyH + kGap / 2, text.c_str());
  }
}

}  // namespace

void PomodoroActivity::drawDial(const int cx, const int cy, const int d, const pomodoro::Snapshot& p) {
  drawDialFace(renderer, cx, cy, d, p, nullptr);
}

void PomodoroActivity::drawLockScreen(const GfxRenderer& renderer) {
  const pomodoro::Snapshot p = pomodoro::snapshot();
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  const int side = UITheme::getInstance().getMetrics().contentSidePadding;
  const int dial = std::min(kDial, w - side * 2);
  const int smallH = lineH(renderer, SMALL_FONT_ID);
  const int titleH = lineH(renderer, UI_12_FONT_ID);
  const int blockH = smallH + kGap * 2 + titleH + kDialGap * 2 + dial + smallH + kGap + kTomatoD;
  int y = std::max(0, (h - blockH) / 2);

  const char* label = tr(STR_POMO_APP_NAME);
  chrome::sectionLabel(renderer, (w - chrome::sectionLabelWidth(renderer, label)) / 2, y, label);
  y += smallH + kGap * 2;

  // 专注 · 第 2/4 轮, as in the app.
  const unsigned per = std::max<unsigned>(1, p.roundsPerCycle);
  const unsigned round = p.focus() ? std::min<unsigned>(p.rounds + 1u, per) : std::max<unsigned>(1, p.rounds);
  char rounds[32];
  snprintf(rounds, sizeof(rounds), tr(STR_POMO_ROUND_FMT), round, per);
  char title[96];
  snprintf(title, sizeof(title), "%s · %s", phaseName(p.timed), rounds);
  const int tw = renderer.getTextWidth(UI_12_FONT_ID, title, EpdFontFamily::BOLD);
  renderer.drawText(UI_12_FONT_ID, (w - tw) / 2, y, title, true, EpdFontFamily::BOLD);
  y += titleH + kDialGap;

  // 专注中 · 18:25 结束 while it runs; paused and idle keep the app's own line.
  char state[64] = {};
  if (p.running()) {
    const char* doing = p.focus() ? tr(STR_POSTER_POMO_FOCUSING) : tr(STR_POSTER_POMO_RESTING);
    std::tm at{};
    char ends[32] = {};
    if (p.endEpoch && TimeUtils::getLocalDateTime(p.endEpoch, at))
      snprintf(ends, sizeof(ends), tr(STR_POMO_ENDS_AT_FMT), at.tm_hour, at.tm_min);
    if (ends[0])
      snprintf(state, sizeof(state), "%s · %s", doing, ends);
    else
      snprintf(state, sizeof(state), "%s", doing);
  }
  drawDialFace(renderer, w / 2, y + dial / 2, dial, p, state[0] ? state : nullptr);
  y += dial + kDialGap;

  char today[48];
  if (p.today > 0)
    snprintf(today, sizeof(today), tr(STR_POMO_TODAY_FMT), static_cast<unsigned>(p.today));
  else
    snprintf(today, sizeof(today), "%s", tr(STR_POMO_TODAY_NONE));
  renderer.drawText(SMALL_FONT_ID, (w - renderer.getTextWidth(SMALL_FONT_ID, today)) / 2, y, today);
  y += smallH + kGap;
  const int shown = std::min<int>(p.today, kMaxTomatoes);
  if (shown > 0) {
    int x = (w - (shown * kTomatoD + (shown - 1) * kTomatoGap)) / 2;
    for (int i = 0; i < shown; ++i, x += kTomatoD + kTomatoGap) chrome::fillCircle(renderer, x, y, kTomatoD);
  }
}

int PomodoroActivity::pillRow(const int y, const char* const* labels, const bool* solid, const Action* actions,
                              const int count) {
  const int w = renderer.getScreenWidth();
  int widths[3] = {};
  int total = 0;
  for (int i = 0; i < count; ++i) {
    widths[i] = std::max(chrome::kTouch * 2, chrome::pillWidth(renderer, UI_10_FONT_ID, labels[i]));
    total += widths[i] + (i ? kPillGap : 0);
  }
  int x = (w - total) / 2;
  for (int i = 0; i < count; ++i) {
    const Rect pill{x, y, widths[i], kPillH};
    chrome::pill(renderer, pill, UI_10_FONT_ID, labels[i], solid[i]);
    addTarget(Rect{pill.x - kPillGap / 2, pill.y - kGap, pill.width + kPillGap, pill.height + kGap * 2}, actions[i]);
    x += widths[i] + kPillGap;
  }
  return y + kPillH;
}

void PomodoroActivity::drawMain(const pomodoro::Snapshot& p) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  GUI.drawHeader(renderer, Rect{0, m.topPadding, w, m.headerHeight}, tr(STR_POMO_APP_NAME), nullptr, true);
  int y = m.topPadding + m.headerHeight + kTopGap;

  // 专注 · 第 2/4 轮
  const unsigned per = std::max<unsigned>(1, p.roundsPerCycle);
  const unsigned round = p.focus() ? std::min<unsigned>(p.rounds + 1u, per) : std::max<unsigned>(1, p.rounds);
  char rounds[32];
  snprintf(rounds, sizeof(rounds), tr(STR_POMO_ROUND_FMT), round, per);
  char title[96];
  snprintf(title, sizeof(title), "%s · %s", phaseName(p.timed), rounds);
  const int tw = renderer.getTextWidth(UI_12_FONT_ID, title, EpdFontFamily::BOLD);
  renderer.drawText(UI_12_FONT_ID, (w - tw) / 2, y, title, true, EpdFontFamily::BOLD);
  y += lineH(renderer, UI_12_FONT_ID) + kDialGap;

  const int dial = std::min(kDial, w - m.contentSidePadding * 2);
  drawDial(w / 2, y + dial / 2, dial, p);
  y += dial + kDialGap;

  // 开始专注 25 分钟 (跳过 when a break is due) | 暂停 结束 跳过 | 继续 结束 跳过
  if (p.running() || p.paused()) {
    const char* labels[] = {p.running() ? tr(STR_POMO_PAUSE) : tr(STR_POMO_RESUME), tr(STR_POMO_STOP),
                            tr(STR_POMO_SKIP)};
    const bool solid[] = {p.paused(), false, false};
    const Action actions[] = {p.running() ? Action::Pause : Action::Resume, Action::Stop, Action::Skip};
    y = pillRow(y, labels, solid, actions, 3);
  } else {
    char start[48];
    snprintf(start, sizeof(start), p.focus() ? tr(STR_POMO_START_FOCUS_FMT) : tr(STR_POMO_START_BREAK_FMT),
             static_cast<unsigned>(p.length / 60));
    const char* labels[] = {start, tr(STR_POMO_SKIP)};
    const bool solid[] = {true, false};
    const Action actions[] = {Action::Start, Action::Skip};
    y = pillRow(y, labels, solid, actions, p.focus() ? 1 : 2);
  }
  y += kSectionGap;

  // Today's rounds: the count and a tomato for each.
  char today[48];
  if (p.today > 0)
    snprintf(today, sizeof(today), tr(STR_POMO_TODAY_FMT), static_cast<unsigned>(p.today));
  else
    snprintf(today, sizeof(today), "%s", tr(STR_POMO_TODAY_NONE));
  renderer.drawText(SMALL_FONT_ID, (w - renderer.getTextWidth(SMALL_FONT_ID, today)) / 2, y, today);
  y += lineH(renderer, SMALL_FONT_ID) + kGap;
  const int shown = std::min<int>(p.today, kMaxTomatoes);
  if (shown > 0) {
    int x = (w - (shown * kTomatoD + (shown - 1) * kTomatoGap)) / 2;
    for (int i = 0; i < shown; ++i, x += kTomatoD + kTomatoGap) chrome::fillCircle(renderer, x, y, kTomatoD);
  }
  y += kTomatoD + kSectionGap;

  // 设置 >
  const char* settings = tr(STR_POMO_SETTINGS);
  const int sw = chrome::pillWidth(renderer, SMALL_FONT_ID, settings);
  const Rect link{(w - sw) / 2, y, sw, chrome::kTouch * 3 / 4};
  chrome::pill(renderer, link, SMALL_FONT_ID, settings, false, chrome::kHairline);
  addTarget(Rect{link.x - kGap, link.y - kGap, link.width + kGap * 2, link.height + kGap * 2}, Action::OpenSettings);
}

void PomodoroActivity::drawSettings() {
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int side = m.contentSidePadding;
  GUI.drawHeader(renderer, Rect{0, m.topPadding, w, m.headerHeight}, tr(STR_POMO_SETTINGS), nullptr, true);
  int y = m.topPadding + m.headerHeight + kTopGap;
  const int bodyH = lineH(renderer, UI_10_FONT_ID);
  const StrId names[kSettingRows] = {StrId::STR_POMO_SET_FOCUS,  StrId::STR_POMO_PHASE_SHORT,
                                     StrId::STR_POMO_PHASE_LONG, StrId::STR_POMO_SET_EVERY,
                                     StrId::STR_POMO_SET_AUTO,   StrId::STR_POMO_SET_HAPTIC};
  const uint8_t minutes[4] = {edit_.focusMinutes, edit_.shortMinutes, edit_.longMinutes, edit_.longEvery};
  for (int row = 0; row < kSettingRows; ++row, y += kRowH) {
    const int cy = y + kRowH / 2;
    const int controlsW = row < 4 ? kStepD * 2 + kStepGap + kValueW : kStepD * 2;
    const auto label = renderer.truncatedText(UI_10_FONT_ID, I18N.get(names[row]), w - side * 2 - controlsW - kGap);
    renderer.drawText(UI_10_FONT_ID, side, cy - bodyH / 2, label.c_str());
    if (row < 4) {
      // value  [-] [+]
      char value[32];
      snprintf(value, sizeof(value), row == 3 ? tr(STR_POMO_EVERY_FMT) : tr(STR_POMO_MIN_FMT),
               static_cast<unsigned>(minutes[row]));
      const int plusX = w - side - kStepD;
      const int minusX = plusX - kStepGap - kStepD;
      const int vw = renderer.getTextWidth(UI_10_FONT_ID, value);
      renderer.drawText(UI_10_FONT_ID, minusX - kGap - vw, cy - bodyH / 2, value);
      for (int k = 0; k < 2; ++k) {
        const int x = k == 0 ? minusX : plusX;
        chrome::strokeCircle(renderer, x, cy - kStepD / 2, kStepD);
        const int arm = kStepD / 5;
        renderer.fillRect(x + kStepD / 2 - arm, cy - 1, arm * 2, chrome::kStroke, true);
        if (k == 1) renderer.fillRect(x + kStepD / 2 - 1, cy - arm, chrome::kStroke, arm * 2, true);
        addTarget(Rect{x - kStepGap / 2, y, kStepD + kStepGap, kRowH}, k == 0 ? Action::Dec : Action::Inc, row);
      }
    } else {
      // 开 / 关 as a pill: black when on.
      const bool on = row == 4 ? edit_.autoStart : edit_.haptic;
      const char* state = on ? tr(STR_STATE_ON) : tr(STR_STATE_OFF);
      const int pw = std::max(kStepD * 2, chrome::pillWidth(renderer, SMALL_FONT_ID, state));
      const Rect pill{w - side - pw, cy - kStepD / 2, pw, kStepD};
      chrome::pill(renderer, pill, SMALL_FONT_ID, state, on);
      addTarget(Rect{side, y, w - side * 2, kRowH}, Action::Toggle, row);
    }
    chrome::rule(renderer, side, y + kRowH - chrome::kHairline, w - side * 2);
  }
}

void PomodoroActivity::render(RenderLock&&) {
  redrawQueued_ = false;
  const pomodoro::Snapshot p = pomodoro::snapshot();
  targets_.clear();
  renderer.clearScreen();
  if (screen_ == Screen::Settings)
    drawSettings();
  else
    drawMain(p);
  drawnGen_ = p.generation;
  drawnMinutes_ = p.remainingMinutes();

  if (!mappedInput.hasTouch() && !targets_.empty()) {
    selected_ = std::clamp(selected_, 0, static_cast<int>(targets_.size()) - 1);
    Rect r = targets_[selected_].rect;
    if (screen_ == Screen::Settings) {
      // The whole row of the selected setting.
      const int row = targets_[selected_].row;
      for (const Target& t : targets_)
        if (t.row == row) r = Rect{UITheme::getInstance().getMetrics().contentSidePadding, t.rect.y,
                                   renderer.getScreenWidth() - UITheme::getInstance().getMetrics().contentSidePadding * 2,
                                   t.rect.height};
    }
    renderer.drawRoundedRect(r.x - kRingGap, r.y - kRingGap, r.width + kRingGap * 2, r.height + kRingGap * 2,
                             chrome::kStroke, chrome::kSmallRadius, true);
    const auto labels = screen_ == Screen::Settings
                            ? mappedInput.mapLabels(tr(STR_BACK), tr(STR_SELECT), tr(STR_DIR_LEFT), tr(STR_DIR_RIGHT))
                            : mappedInput.mapLabels(tr(STR_BACK), tr(STR_SELECT), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
