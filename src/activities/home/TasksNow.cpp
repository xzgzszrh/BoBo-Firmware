// 事项's first layer, 现在: one thing on a card with its keys, the few things
// after it, and what BoBo wants settled. Everything here reads the device's
// own table (planner/PlannerTable.h); a tap changes it at once.
#include <GfxRenderer.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>
#include <ctime>

#include "TasksActivity.h"
#include "components/PlannerUi.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include "planner/Agenda.h"
#include "planner/PlannerTable.h"
#include "util/TimeUtils.h"

namespace chrome = ui::chrome;

namespace {
constexpr int kLabelH = ui::pick(26, 32);
constexpr int kPad = ui::pick(16, 20);
constexpr int kCardH = ui::pick(190, 238);
constexpr int kKeyH = ui::pick(46, 58);
constexpr int kKeyGap = ui::pick(10, 12);
constexpr int kDoneKeyW = ui::pick(132, 165);
constexpr int kRowH = ui::pick(50, 62);
constexpr int kCheckD = ui::pick(30, 38);
constexpr int kUndoH = ui::pick(30, 38);
constexpr int kAskH = ui::pick(96, 120);
constexpr int kAskPillH = ui::pick(34, 42);
constexpr int kGap = ui::pick(12, 15);
constexpr int kTextGap = ui::pick(8, 10);
constexpr size_t kNextRows = 3;
constexpr size_t kQueueMax = 12;
constexpr size_t kEventsShown = 2;

std::string clockOf(const uint32_t at) {
  std::tm t{};
  if (!TimeUtils::getLocalDateTime(at, t)) return {};
  char text[8];
  snprintf(text, sizeof(text), "%02d:%02d", t.tm_hour, t.tm_min);
  return text;
}

// The right-hand note of a thing: how long until an event, a task's deadline today.
std::string whenOf(const planner::Item& item, const std::string& today) {
  const uint32_t now = planner::clockNow();
  const uint32_t at = item.event ? item.start : item.due;
  if (!at || !now) return item.event ? item.time : std::string();
  char text[48];
  if (item.event) {
    const int minutes = at > now ? static_cast<int>((at - now) / 60) : 0;
    if (minutes < 60)
      snprintf(text, sizeof(text), tr(STR_NOW_IN_MIN_FMT), std::max(1, minutes));
    else
      snprintf(text, sizeof(text), tr(STR_NOW_IN_HOUR_FMT), minutes / 60);
    return text;
  }
  // Another day's deadline: the cloud's words for it.
  if (planner::dayKeyAt(at) != today) return item.when;
  if (item.dueAllDay) return tr(STR_TASKS_TODAY);
  snprintf(text, sizeof(text), I18N.get(at < now ? StrId::STR_NOW_WAS_FMT : StrId::STR_NOW_BY_FMT), clockOf(at).c_str());
  return text;
}

const char* sourceOf(const planner::Item& item) {
  if (item.from == "voice") return tr(STR_NOW_FROM_CAPSULE);
  if (item.from == "bobo") return tr(STR_NOW_FROM_BOBO);
  if (item.from == "self" || item.from.empty()) return tr(STR_NOW_FROM_SELF);
  return tr(STR_NOW_FROM_NOTE);
}

int daysBetween(const std::string& from, const std::string& to) {
  planner::Date a, b;
  if (!planner::parseDate(from.c_str(), a) || !planner::parseDate(to.c_str(), b)) return 0;
  int days = 0;
  while (planner::compare(a, b) < 0 && days < 999) {
    a = planner::addDays(a, 1);
    ++days;
  }
  return days;
}

int sectionRow(const GfxRenderer& renderer, const int x, const int right, const int y, const char* label,
               const char* value) {
  chrome::sectionLabel(renderer, x, y, label);
  if (value && value[0]) renderer.drawText(SMALL_FONT_ID, right - renderer.getTextWidth(SMALL_FONT_ID, value), y, value);
  return y + kLabelH;
}
}  // namespace

void TasksActivity::buildNow() {
  now_ = NowView{};
  const std::string today = planner::dayKey();
  const uint32_t now = planner::clockNow();
  std::vector<planner::Item> events, late;
  planner::forEachItem([&](const planner::Item& item) {
    if (item.status == "done") {
      ++now_.doneToday;  // the table carries only today's
      return true;
    }
    if (!item.open()) return true;
    if (item.needsReview) {
      now_.ask.push_back(item);
      return true;
    }
    if (item.event) {
      if (item.start >= now && planner::dayKeyAt(item.start) == today) events.push_back(item);
      return true;
    }
    if (!item.today) return true;
    // Left over from an earlier day: BoBo asks what to do with it instead of piling it onto today.
    if (!today.empty() && !item.planned.empty() && item.planned < today) {
      late.push_back(item);
      return true;
    }
    ++now_.left;
    if (now_.queue.size() == kQueueMax) return true;
    if (item.status == "doing")
      now_.queue.insert(now_.queue.begin(), item);
    else
      now_.queue.push_back(item);
    return true;
  });
  now_.asks = static_cast<int>(now_.ask.size() + late.size());
  now_.ask.insert(now_.ask.end(), late.begin(), late.end());
  if (now_.ask.size() > 1) now_.ask.resize(1);  // one question at a time
  std::sort(events.begin(), events.end(),
            [](const planner::Item& a, const planner::Item& b) { return a.start < b.start; });
  if (events.size() > kEventsShown) events.resize(kEventsShown);
  if (pick_ >= now_.queue.size()) pick_ = 0;
  now_.next = std::move(events);
  for (size_t i = 0; i < now_.queue.size() && now_.next.size() < kNextRows; ++i)
    if (i != pick_) now_.next.push_back(now_.queue[i]);
}

void TasksActivity::actNow(const Target& target) {
  const planner::Item* card = now_.queue.empty() ? nullptr : &now_.queue[pick_];
  auto done = [this](const planner::Item& item) {
    undoId_ = item.id;
    undoTitle_ = item.title;
    planner::act(item.id, "done");
  };
  switch (target.kind) {
    case Kind::NowDone:
      if (card) done(*card);
      break;
    case Kind::NowFocus:
      if (!card) break;
      planner::act(card->id, card->status == "doing" ? "putDown" : "doing");
      pick_ = 0;  // the thing in progress leads the queue
      break;
    case Kind::NowSwap:
      if (!now_.queue.empty()) pick_ = (pick_ + 1) % now_.queue.size();
      buildNow();
      break;
    case Kind::NowUndo:
      planner::act(undoId_, "reopen");
      undoId_.clear();
      break;
    case Kind::NowCheck:
      if (target.index >= 0 && target.index < static_cast<int>(now_.next.size())) done(now_.next[target.index]);
      break;
    case Kind::NowOpen: {
      const planner::Item* item = target.index < 0 ? card
                                  : target.index < static_cast<int>(now_.next.size()) ? &now_.next[target.index]
                                                                                       : nullptr;
      if (item) openRow(*item);
      break;
    }
    case Kind::NowAsk: {
      if (now_.ask.empty()) break;
      const planner::Item& item = now_.ask.front();
      static constexpr const char* kReview[] = {"accept", "dismiss"};
      static constexpr const char* kLate[] = {"today", "someday", "drop"};
      if (item.needsReview && target.index < 2)
        planner::act(item.id, kReview[target.index]);
      else if (!item.needsReview && target.index < 3)
        planner::act(item.id, kLate[target.index]);
      break;
    }
    default:
      break;
  }
}

void TasksActivity::drawNowLayer(const int top, const int bottom) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int side = m.contentSidePadding;
  const int right = renderer.getScreenWidth() - side;
  const int width = right - side;
  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  const int bodyH = renderer.getLineHeight(UI_10_FONT_ID);
  const std::string today = planner::dayKey();
  char text[160];
  int y = top;
  if (!notice_.empty()) {
    plannerui::line(renderer, SMALL_FONT_ID, side, y, width, notice_);
    y += smallH + kTextGap;
  }

  snprintf(text, sizeof(text), tr(STR_NOW_DONE_TODAY_FMT), now_.doneToday);
  std::string value = text;
  if (planner::pendingOps()) value += tr(STR_NOW_PENDING);
  y = sectionRow(renderer, side, right, y, tr(STR_TASKS_LAYER_NOW), value.c_str());

  // The one thing: where it came from, the thing, how to start, and the keys.
  const Rect card{side, y, width, kCardH};
  renderer.drawRoundedRect(card.x, card.y, card.width, card.height, chrome::kStroke, chrome::kCardRadius, true);
  const int ix = card.x + kPad;
  const int iw = card.width - kPad * 2;
  if (now_.queue.empty()) {
    const char* line = !planner::accountBound()  ? tr(STR_PLANNER_NOT_BOUND)
                       : !planner::tableValid()   ? tr(STR_NOW_NO_TABLE)
                                                  : tr(STR_NOW_EMPTY);
    const int ty = card.y + kCardH / 2 - bodyH;
    plannerui::line(renderer, UI_10_FONT_ID, ix, ty, iw, line);
    plannerui::wrapped(renderer, SMALL_FONT_ID, ix, ty + bodyH + kTextGap, iw, tr(STR_TASKS_EMPTY_HINT), 2);
  } else {
    const planner::Item& item = now_.queue[pick_];
    const bool doing = item.status == "doing";
    int cy = card.y + kPad - 2;
    plannerui::glyph(renderer, planner::glyphOf(item), planner::stateOf(item), ix + plannerui::kInlineGlyphD / 2,
                     cy + smallH / 2, plannerui::kInlineGlyphD);
    renderer.drawText(SMALL_FONT_ID, ix + plannerui::kInlineGlyphD + kTextGap, cy, sourceOf(item));
    const std::string when = whenOf(item, today);
    if (!when.empty())
      renderer.drawText(SMALL_FONT_ID, card.x + card.width - kPad - renderer.getTextWidth(SMALL_FONT_ID, when.c_str()),
                        cy, when.c_str());
    cy += smallH + kTextGap;
    cy += plannerui::wrapped(renderer, UI_12_FONT_ID, ix, cy, iw, item.title, 2) + kTextGap / 2;
    std::string hint;
    if (doing) {
      const uint32_t now = planner::clockNow();
      if (item.startedAt && now >= item.startedAt)
        snprintf(text, sizeof(text), tr(STR_TASKS_FOCUSING_FMT), static_cast<int>((now - item.startedAt) / 60));
      else
        snprintf(text, sizeof(text), "%s", tr(STR_TODAY_FOCUSING));
      hint = text;
    } else if (!item.firstStep.empty() || !item.step.empty()) {
      snprintf(text, sizeof(text), tr(STR_NOW_FIRST_STEP_FMT),
               item.firstStep.empty() ? item.step.c_str() : item.firstStep.c_str());
      hint = text;
    }
    const int ky = card.y + card.height - kPad - kKeyH;
    if (!hint.empty() && cy + smallH <= ky - kTextGap / 2) plannerui::line(renderer, SMALL_FONT_ID, ix, cy, iw, hint);
    // The title opens the thing; the keys below sit on top of that target.
    addTarget(Rect{card.x, card.y, card.width, ky - card.y}, Kind::NowOpen, -1);

    int kx = ix;
    const Rect doneKey{kx, ky, kDoneKeyW, kKeyH};
    chrome::pill(renderer, doneKey, UI_10_FONT_ID, tr(STR_TODAY_DONE), true);
    addTarget(doneKey, Kind::NowDone);
    kx += kDoneKeyW + kKeyGap;
    const char* focus = doing ? tr(STR_TODAY_PUT_DOWN) : tr(STR_NOW_FOCUS);
    const Rect focusKey{kx, ky, chrome::pillWidth(renderer, UI_10_FONT_ID, focus), kKeyH};
    chrome::pill(renderer, focusKey, UI_10_FONT_ID, focus, false);
    addTarget(focusKey, Kind::NowFocus);
    kx += focusKey.width + kKeyGap;
    if (now_.queue.size() > 1 && !doing) {
      const char* swap = tr(STR_NOW_SWAP);
      const Rect swapKey{kx, ky, std::min(chrome::pillWidth(renderer, UI_10_FONT_ID, swap), ix + iw - kx), kKeyH};
      chrome::pill(renderer, swapKey, UI_10_FONT_ID, swap, false);
      addTarget(swapKey, Kind::NowSwap);
    }
  }
  y += kCardH;

  // Quiet confirmation with a way back.
  if (!undoId_.empty()) {
    const char* undo = tr(STR_NOW_UNDO);
    const int pw = chrome::pillWidth(renderer, SMALL_FONT_ID, undo);
    snprintf(text, sizeof(text), tr(STR_NOW_DONE_FMT), undoTitle_.c_str());
    plannerui::line(renderer, SMALL_FONT_ID, side, y + kTextGap + (kUndoH - smallH) / 2, width - pw - kGap, text);
    const Rect pill{right - pw, y + kTextGap, pw, kUndoH};
    chrome::pill(renderer, pill, SMALL_FONT_ID, undo, false);
    const int grow = std::max(0, (chrome::kTouch - kUndoH) / 2);
    addTarget(Rect{pill.x - grow, pill.y - grow, pill.width + grow, pill.height + grow * 2}, Kind::NowUndo);
    y += kTextGap + kUndoH;
  }
  y += kGap;

  // What BoBo wants settled keeps its place; the rows above it take what is left.
  const bool ask = !now_.ask.empty();
  const int askNeed = ask ? kGap + kLabelH + kAskH : 0;
  const int rows = std::min<int>(static_cast<int>(now_.next.size()), std::max(0, (bottom - y - kLabelH - askNeed) / kRowH));
  if (rows > 0) {
    const int more = now_.left - (now_.queue.empty() ? 0 : 1);
    snprintf(text, sizeof(text), tr(STR_NOW_LEFT_FMT), more);
    y = sectionRow(renderer, side, right, y, tr(STR_TASKS_UPCOMING), more > 0 ? text : "");
    chrome::card(renderer, Rect{side, y, width, rows * kRowH});
    for (int i = 0; i < rows; ++i) {
      const planner::Item& item = now_.next[i];
      const int ry = y + i * kRowH;
      const int cy = ry + kRowH / 2;
      if (i) chrome::rule(renderer, side + kPad, ry, width - kPad * 2);
      addTarget(Rect{side, ry, width, kRowH}, Kind::NowOpen, i);
      std::string title = item.title;
      if (item.event) {
        plannerui::glyph(renderer, planner::Glyph::Event, planner::GlyphState::Todo, side + kPad + kCheckD / 2, cy,
                         plannerui::kGlyphD);
        const std::string clock = item.start ? clockOf(item.start) : item.time;
        if (!clock.empty()) title = clock + " " + title;
      } else {
        // The round key: done, straight from the list.
        plannerui::checkCircle(renderer, side + kPad, cy - kCheckD / 2, kCheckD, false);
        addTarget(Rect{side, ry, kPad * 2 + kCheckD, kRowH}, Kind::NowCheck, i, false);
      }
      const std::string when = whenOf(item, today);
      const int ww = when.empty() ? 0 : renderer.getTextWidth(SMALL_FONT_ID, when.c_str()) + kTextGap;
      const int tx = side + kPad + kCheckD + kGap;
      plannerui::line(renderer, UI_10_FONT_ID, tx, cy - bodyH / 2, right - kPad - ww - tx, title);
      if (ww) renderer.drawText(SMALL_FONT_ID, right - kPad - ww + kTextGap, cy - smallH / 2, when.c_str());
    }
    y += rows * kRowH + kGap;
  }

  if (!ask || y + kLabelH + kAskH > bottom) return;
  const planner::Item& item = now_.ask.front();
  snprintf(text, sizeof(text), "%d", now_.asks);
  y = sectionRow(renderer, side, right, y, tr(STR_NOW_ASK), now_.asks > 1 ? text : "");
  chrome::card(renderer, Rect{side, y, width, kAskH});
  plannerui::glyph(renderer, planner::Glyph::Ai, planner::GlyphState::Todo, side + kPad + plannerui::kInlineGlyphD / 2,
                   y + kPad - 2 + bodyH / 2, plannerui::kInlineGlyphD);
  const int qx = side + kPad + plannerui::kInlineGlyphD + kTextGap;
  const char* labels[3] = {nullptr, nullptr, nullptr};
  int count = 0;
  if (item.needsReview) {
    snprintf(text, sizeof(text), tr(STR_NOW_ASK_NEW_FMT), item.title.c_str());
    labels[0] = tr(STR_TASKS_ACCEPT);
    labels[1] = tr(STR_TASKS_DISMISS);
    count = 2;
  } else {
    snprintf(text, sizeof(text), tr(STR_NOW_ASK_LATE_FMT), item.title.c_str(), std::max(1, daysBetween(item.planned, today)));
    labels[0] = tr(STR_NOW_DO_TODAY);
    labels[1] = tr(STR_NOW_SOMEDAY);
    labels[2] = tr(STR_NOW_DROP);
    count = 3;
  }
  plannerui::line(renderer, UI_10_FONT_ID, qx, y + kPad - 2, right - kPad - qx, text);
  int px = side + kPad;
  const int py = y + kAskH - kPad + 2 - kAskPillH;
  const int grow = std::max(0, (chrome::kTouch - kAskPillH) / 2);
  for (int i = 0; i < count; ++i) {
    const Rect pill{px, py, chrome::pillWidth(renderer, SMALL_FONT_ID, labels[i]), kAskPillH};
    chrome::pill(renderer, pill, SMALL_FONT_ID, labels[i], i == 0);
    addTarget(Rect{pill.x, pill.y - grow, pill.width + kKeyGap, pill.height + grow * 2}, Kind::NowAsk, i);
    px += pill.width + kKeyGap;
  }
}
