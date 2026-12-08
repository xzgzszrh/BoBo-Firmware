#include "PlannerItemActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>
#include <bobo/input.h>

#include <cstdio>
#include <cstring>
#include <iterator>

#include "components/UITheme.h"
#include "components/UiAppHelpers.h"
#include "components/UiDensity.h"
#include "planner/PlannerTable.h"

namespace fui = freeink::ui;

namespace {
struct Op {
  const char* key;
  StrId label;
};
constexpr Op kOps[] = {
    {"done", StrId::STR_ITEM_DONE},         {"doing", StrId::STR_ITEM_DOING},     {"today", StrId::STR_ITEM_TODAY},
    {"tomorrow", StrId::STR_ITEM_TOMORROW}, {"someday", StrId::STR_ITEM_SOMEDAY}, {"drop", StrId::STR_ITEM_DROP},
    {"reopen", StrId::STR_ITEM_REOPEN},
};
enum OpIndex { OpDone, OpDoing, OpToday, OpTomorrow, OpSomeday, OpDrop, OpReopen };
constexpr int kInfo = -1;
constexpr int kRetry = -2;
constexpr int kStepBase = 100;
constexpr int kOpBase = 200;
}  // namespace

void PlannerItemActivity::onEnter() {
  UiListActivity::onEnter();
  feed_.load("items/" + id_);
  rebuild();
}

void PlannerItemActivity::onExit() {
  feed_.release(renderer);
  UiListActivity::onExit();
}

const char* PlannerItemActivity::headerTitle() const { return tr(STR_TAB_TASKS); }

void PlannerItemActivity::onBackButton() {
  ActivityResult result;
  result.isCancelled = !changed_;
  setResult(std::move(result));
  finish();
}

void PlannerItemActivity::rebuild() {
  RenderLock lock;
  rows_.clear();
  const JsonVariantConst item = feed_.data();
  // Without the cloud's page the device's table still knows the thing and what can be done with it.
  planner::Item local;
  const bool known = planner::findItem(id_, local);
  if (!feed_.hasData() && !known) {
    const bool failed = feed_.state() == PlannerFeed::State::Failed;
    rows_.add(failed ? feed_.error() : std::string(tr(STR_LOADING))).ref = failed ? kRetry : kInfo;
    rows_.bind();
    requestUpdate();
    return;
  }
  planner::Row row = local;
  if (feed_.hasData()) {
    planner::parseRow(item, row);
    planner::overlay(row);  // taps still queued are newer than the page
  }
  title_ = row.title;
  std::string meta = row.when;
  const char* status = item["statusLabel"] | "";
  if (status[0]) meta += (meta.empty() ? "" : " · ") + std::string(status);
  rows_.add(row.title, meta).ref = kInfo;
  const char* location = item["location"] | "";
  if (location[0]) rows_.add(location).ref = kInfo;

  // Steps: the next small one first in reading order, each tickable.
  JsonArrayConst steps = item["stepList"].as<JsonArrayConst>();
  int index = 0;
  for (JsonVariantConst step : steps) {
    auto& e = rows_.add(step["text"] | "");
    e.heading = tr(STR_ITEM_STEPS);
    e.toggle = true;
    e.checked = (step["done"] | false) != planner::stepToggled(id_, index);
    e.ref = kStepBase + index++;
  }
  if (steps.size() == 0) {
    const char* first = item["firstStep"] | local.firstStep.c_str();
    if (first[0]) {
      auto& e = rows_.add(first);
      e.heading = tr(STR_ITEM_NEXT_STEP);
      e.ref = kInfo;
    }
  }
  const char* notes = item["notes"] | "";
  if (notes[0]) {
    auto& e = rows_.add(notes);
    e.heading = tr(STR_ITEM_NOTES);
    e.ref = kInfo;
  }

  if (!row.event) {
    static constexpr int kTodo[] = {OpDone, OpDoing, OpToday, OpTomorrow, OpSomeday, OpDrop};
    static constexpr int kDoing[] = {OpDone, OpTomorrow, OpSomeday, OpDrop};
    static constexpr int kDone[] = {OpReopen};
    static constexpr int kParked[] = {OpToday, OpTomorrow, OpReopen};
    const int* ops = kTodo;
    size_t count = std::size(kTodo);
    if (row.status == "doing") {
      ops = kDoing;
      count = std::size(kDoing);
    } else if (row.status == "done") {
      ops = kDone;
      count = std::size(kDone);
    } else if (row.status == "someday" || row.status == "dropped") {
      ops = kParked;
      count = std::size(kParked);
    }
    for (size_t i = 0; i < count; ++i) {
      auto& e = rows_.add(I18N.get(kOps[ops[i]].label));
      e.heading = tr(STR_ITEM_ACTIONS);
      e.value = ">";
      e.ref = kOpBase + ops[i];
    }
  }
  // Units with the capsule key: what was said here goes to this item (CapsuleRecordActivity, 追加到：…).
  // SiFli (no AI key): KEY2 / Up held 0.5 s is the AI key's hold (<bobo/input_frame.h> boardKeyMapSifliGyd7n6).
  if (mappedInput.hasTouch())
    rows_.add(bobo::input::caps().aiKey ? tr(STR_CAPSULE_APPEND_HINT) : tr(STR_CAPSULE_APPEND_HINT_NO_KEY)).ref = kInfo;
  rows_.bind();
  requestUpdate();
}

void PlannerItemActivity::run(const char* op, const int index) {
  // The device's table takes it now; the cloud hears of it with the next sync (planner/PlannerTable.h).
  planner::act(id_, op, index);
  changed_ = true;
  // A step is ticked in place; anything else shows in the list behind.
  if (strcmp(op, "step") != 0) onBackButton();
}

void PlannerItemActivity::loop() {
  if (feed_.poll()) rebuild();
  UiListActivity::loop();
}

void PlannerItemActivity::activateIndex(const int index) {
  app.clearTapFlash();
  if (index < 0 || index >= rows_.count()) return;
  const int ref = rows_.entries[index].ref;
  if (ref == kRetry) {
    feed_.load("items/" + id_);
    rebuild();
  } else if (ref >= kOpBase) {
    run(kOps[ref - kOpBase].key);
  } else if (ref >= kStepBase) {
    {
      RenderLock lock;
      rows_.entries[index].checked = !rows_.entries[index].checked;
      rows_.items[index].toggleChecked = rows_.entries[index].checked;
    }
    run("step", ref - kStepBase);
  }
}

void PlannerItemActivity::buildScreen(UiScreen& screen) {
  const auto& m = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(m.topPadding + m.headerHeight), 0,
                                                static_cast<int16_t>(m.buttonHintsHeight), 0});
  fui::ListProps props;
  props.items = rows_.items.data();
  props.count = static_cast<uint16_t>(rows_.count());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  props.valueInset = ui::pick(8, 10);
  props.labelText = screen.theme().titleText;
  props.labelText.maxLines = 6;
  props.subtitleText = screen.theme().smallText;
  props.subtitleText.maxLines = 2;
  props.headerText = screen.theme().smallText;
  props.headerText.bold = true;
  props.rowPaddingY = ui::pick(8, 10);
  props.separatorPaint = fui::Paint::solid(fui::Color::Black);
  props.rowStyles = fui::selectedPlainListRowStyles();
  syncListViewport(screen, props);
  // Steps tick like a to-do list, whatever the theme's switch style.
  props.toggleCheckbox = true;
  if (mappedInput.hasTouch()) {
    props.selectedIndex = -1;
    activeNav().followPending = false;
  }
  screen.list(props);
}
