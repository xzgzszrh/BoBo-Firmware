#include "SecretaryActivities.h"

#include <GfxRenderer.h>
#include <I18n.h>
#include <Memory.h>
#include <bobo/input.h>

#include <algorithm>
#include <cstdio>
#include <utility>

#include "activities/RenderLock.h"
#include "ai/CapsuleQueue.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UiAppHelpers.h"
#include "planner/PlannerTable.h"

namespace fui = freeink::ui;
using agent::secretary::Enqueue;
using agent::secretary::State;

namespace {
constexpr size_t kShownMessages = 12;
constexpr size_t kMaxTyped = 300;  // characters the keyboard takes for a reply

const char* stateLine(const agent::secretary::Reply& r) {
  switch (r.state) {
    case State::Pending:
      return tr(STR_SEC_PENDING);
    case State::Conflict:
      return tr(STR_SEC_CONFLICT);
    default:
      return tr(STR_SEC_REFUSED);
  }
}

std::string replyText(const agent::secretary::Reply& r, const agent::secretary::Thread* thread) {
  std::string out;
  if (r.choice[0] && thread) {
    for (const auto& m : thread->messages)
      if (m.id == r.expected)
        for (const auto& c : m.choices)
          if (c.first == r.choice) out = c.second;
  }
  if (!r.text.empty()) out += out.empty() ? r.text : " · " + r.text;
  return out;
}
}  // namespace

// ---- one conversation ------------------------------------------------------------

SecretaryThreadActivity::SecretaryThreadActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                                 std::string itemId, std::string title)
    : UiListActivity("SecretaryThread", renderer, mappedInput), itemId_(std::move(itemId)), title_(std::move(title)) {}

SecretaryThreadActivity::SecretaryThreadActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                                 std::string itemId, std::string title, agent::secretary::Thread seed)
    : UiListActivity("SecretaryThread", renderer, mappedInput),
      itemId_(std::move(itemId)),
      title_(std::move(title)),
      seed_(std::move(seed)) {}

void SecretaryThreadActivity::onEnter() {
  UiListActivity::onEnter();
  rebuildRows();
}

void SecretaryThreadActivity::loop() {
  const bool refreshing = agent::secretary::refreshing(itemId_);
  // The capsule queue moved (a voice addition saved or sent): its line changes.
  if (agent::secretary::revision() != shownRevision_ || refreshing != shownRefreshing_ ||
      voice::capsule::scans() != shownScans_) {
    rebuildRows();
    return;
  }
  UiListActivity::loop();
}

void SecretaryThreadActivity::rebuildRows() {
  // Read before the render lock: the cached thread and the replies are on the card.
  shownRevision_ = agent::secretary::revision();
  shownRefreshing_ = agent::secretary::refreshing(itemId_);
  shownScans_ = voice::capsule::scans();
  const bool owner = agent::secretary::hasOwner();
  // Voice additions made here (长按胶囊键): still on the card, or sent and BoBo not heard from yet.
  const int appends = owner ? voice::capsule::pendingAppends(itemId_.c_str()) : 0;
  const bool following = owner && agent::secretary::followingUp(itemId_);
  bool cached = owner && agent::secretary::cachedThread(itemId_, thread_);
  hasLocal_ = owner && agent::secretary::localReply(itemId_, local_);
  // Opened from Today's question: the question itself until the cached thread has it (Today's
  // snapshot then knows best whose turn it is).
  const bool seeded = owner && !seed_.messages.empty() &&
                      (!cached || thread_.messages.empty() || thread_.messages.back().id < seed_.messages.back().id);
  if (seeded) {
    thread_ = seed_;
    cached = true;
  }
  // The table is fresher than the cache about whose turn it is; never answer an old question.
  planner::Item item;
  std::string turn = cached ? thread_.turn : "";
  if (planner::findItem(itemId_, item)) {
    if (!seeded) turn = item.turn;
    if (title_.empty()) title_ = item.title;
  }
  if (cached && title_.empty()) title_ = thread_.title;
  agent::secretary::Thread view = thread_;
  view.turn = turn;
  question_ = cached ? view.question() : 0;

  RenderLock lock;
  closeRouting();
  rows_.clear();
  const auto add = [&](Action action, std::string label, std::string subtitle = "", std::string value = "",
                       const char* heading = nullptr, int arg = 0, bool enabled = true) {
    rows_.push_back({action, std::move(label), std::move(subtitle), std::move(value), heading, arg, enabled});
  };
  if (!owner) {
    add(Action::Info, tr(STR_AI_CONSENT_NEEDS_ACCOUNT));
  } else if (!cached) {
    add(Action::Info, tr(STR_SEC_NO_THREAD));
  } else {
    const auto& msgs = thread_.messages;
    for (size_t i = msgs.size() > kShownMessages ? msgs.size() - kShownMessages : 0; i < msgs.size(); ++i)
      add(Action::Info, msgs[i].fromBoBo ? tr(STR_SEC_BOBO) : tr(STR_AI_YOU), msgs[i].text, msgs[i].time);
  }
  if (hasLocal_) {
    const bool pending = local_.state == State::Pending;
    add(pending ? Action::Info : Action::Dismiss, stateLine(local_), replyText(local_, cached ? &thread_ : nullptr),
        pending ? tr(STR_SEC_PENDING_HINT) : tr(STR_SEC_DISCARD), nullptr);
  }
  if (appends > 0) {
    char line[96];
    snprintf(line, sizeof(line), tr(STR_SEC_APPEND_PENDING_FMT), appends);
    add(Action::Info, line);
  } else if (following) {
    add(Action::Info, tr(STR_SEC_APPEND_SENT));
  }
  if (!notice_.empty()) add(Action::Info, notice_);
  int firstAnswer = -1;
  if (question_ && !(hasLocal_ && local_.state == State::Pending)) {
    const auto& ask = thread_.messages.back();
    const char* group = tr(STR_SEC_ANSWER_GROUP);
    firstAnswer = static_cast<int>(rows_.size());
    int i = 0;
    for (const auto& c : ask.choices) add(Action::Choice, c.second, "", "", i == 0 ? group : nullptr, i++);
    add(Action::Write, tr(STR_SEC_WRITE), "", "", ask.choices.empty() ? group : nullptr);
  }
  // A capsule recording on this page goes to this item's conversation (units with the capsule key; SiFli, no
  // AI key: KEY2 / Up held 0.5 s is the AI key's hold).
  if (owner && mappedInput.hasTouch())
    add(Action::Info, bobo::input::caps().aiKey ? tr(STR_SEC_VOICE_HINT) : tr(STR_SEC_VOICE_HINT_NO_KEY));
  add(Action::Refresh, tr(STR_SEC_REFRESH), shownRefreshing_ ? tr(STR_SEC_REFRESHING) : "", "", nullptr, 0,
      owner && !shownRefreshing_);

  items_.assign(rows_.size(), fui::ListItem{});
  for (size_t i = 0; i < rows_.size(); ++i) {
    const Row& row = rows_[i];
    auto& it = items_[i];
    it.label = row.label.c_str();
    it.subtitle = row.subtitle.empty() ? nullptr : row.subtitle.c_str();
    it.value = row.value.empty() ? nullptr : row.value.c_str();
    it.sectionHeading = row.heading;
    it.actionValue = static_cast<int16_t>(i);
    it.enabled = row.enabled;
  }
  // Button boards: a new question puts the cursor on its first answer (the messages stay above it).
  if (!mappedInput.hasTouch() && firstAnswer >= 0 && question_ != focusedQuestion_) {
    focusedQuestion_ = question_;
    moveSelectionTo(firstAnswer);
  }
  requestUpdate();
}

void SecretaryThreadActivity::answer(const std::string& choice, const std::string& text) {
  const Enqueue result = agent::secretary::reply(itemId_, question_, choice, text);
  notice_ = result == Enqueue::Ok || result == Enqueue::Empty ? "" : tr(STR_SEC_NOT_SAVED);
  rebuildRows();
}

void SecretaryThreadActivity::activateIndex(const int index) {
  app.clearTapFlash();
  if (index < 0 || index >= listCount() || !rows_[index].enabled) return;
  const Row& row = rows_[index];
  switch (row.action) {
    case Action::Info:
      return;
    case Action::Choice: {
      if (!question_ || thread_.messages.empty()) return;
      const auto& choices = thread_.messages.back().choices;
      if (row.arg < 0 || static_cast<size_t>(row.arg) >= choices.size()) return;
      answer(choices[row.arg].first, "");
      return;
    }
    case Action::Write: {
      auto keyboard =
          makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, tr(STR_SEC_WRITE), "", kMaxTyped);
      if (!keyboard) return;
      startActivityForResult(std::move(keyboard), [this](const ActivityResult& result) {
        if (!result.isCancelled && std::holds_alternative<KeyboardResult>(result.data))
          answer("", std::get<KeyboardResult>(result.data).text);
        else
          rebuildRows();
      });
      return;
    }
    case Action::Dismiss:
      if (hasLocal_) agent::secretary::dismiss(local_.opId);
      rebuildRows();
      return;
    case Action::Refresh:
      // The user asked: this one request may wait for Wi-Fi.
      agent::secretary::refreshThread(itemId_);
      rebuildRows();
      return;
  }
}

void SecretaryThreadActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));
  fui::ListProps props;
  props.items = items_.data();
  props.count = static_cast<uint16_t>(items_.size());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  props.valueInset = ui::pick(8, 10);
  props.labelText = screen.theme().titleText;
  props.labelText.bold = true;
  props.labelText.maxLines = 2;
  props.subtitleText = screen.theme().smallText;
  props.subtitleText.maxLines = 6;
  props.valueText = screen.theme().smallText;
  props.headerText = screen.theme().smallText;
  props.headerText.bold = true;
  props.rowPaddingY = ui::pick(8, 10);
  props.rowStyles = fui::selectedPlainListRowStyles();
  syncListViewport(screen, props);
  if (mappedInput.hasTouch()) {
    props.selectedIndex = -1;
    activeNav().followPending = false;
  }
  props.separatorPaint = fui::Paint::none();
  fui::list(screen.frame(), screen.contentRect(), props);
}

// ---- 待你回复 --------------------------------------------------------------------

SecretaryInboxActivity::SecretaryInboxActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiListActivity("SecretaryInbox", renderer, mappedInput) {}

const char* SecretaryInboxActivity::headerTitle() const { return tr(STR_SEC_WAITING); }

void SecretaryInboxActivity::onEnter() {
  UiListActivity::onEnter();
  rebuildRows();
}

void SecretaryInboxActivity::loop() {
  if (agent::secretary::revision() != shownRevision_ || planner::tableRevision() != shownTable_) {
    rebuildRows();
    return;
  }
  UiListActivity::loop();
}

void SecretaryInboxActivity::rebuildRows() {
  shownRevision_ = agent::secretary::revision();
  shownTable_ = planner::tableRevision();
  const bool owner = agent::secretary::hasOwner();
  const auto waiting = owner ? agent::secretary::waiting() : std::vector<agent::secretary::WaitingRow>{};
  const bool table = planner::tableValid();

  RenderLock lock;
  closeRouting();
  rows_.clear();
  if (!owner) {
    rows_.push_back({"", tr(STR_AI_CONSENT_NEEDS_ACCOUNT), ""});
  } else {
    for (const auto& w : waiting) {
      const std::string sub = w.hasLocal ? stateLine(w.local) : w.row.summary;
      rows_.push_back({w.row.id, w.row.title, sub});
    }
    // Empty and never synced is not "nothing waiting": say so and offer the explicit sync.
    if (waiting.empty()) rows_.push_back({"", table ? tr(STR_SEC_NONE) : tr(STR_SEC_TABLE_EMPTY), ""});
    if (!table) rows_.push_back({"", tr(STR_SEC_SYNC_NOW), "", true});
  }
  items_.assign(rows_.size(), fui::ListItem{});
  for (size_t i = 0; i < rows_.size(); ++i) {
    auto& it = items_[i];
    it.label = rows_[i].label.c_str();
    it.subtitle = rows_[i].subtitle.empty() ? nullptr : rows_[i].subtitle.c_str();
    it.actionValue = static_cast<int16_t>(i);
    it.enabled = !rows_[i].id.empty() || rows_[i].sync;
  }
  requestUpdate();
}

void SecretaryInboxActivity::activateIndex(const int index) {
  app.clearTapFlash();
  if (index < 0 || index >= listCount()) return;
  const Row& row = rows_[index];
  if (row.sync) {
    planner::requestSync();  // the user asked
    return;
  }
  if (row.id.empty()) return;
  auto page = makeUniqueNoThrow<SecretaryThreadActivity>(renderer, mappedInput, row.id, row.label);
  if (!page) return;
  startActivityForResult(std::move(page), [this](const ActivityResult&) { rebuildRows(); });
}

void SecretaryInboxActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));
  fui::ListProps props;
  props.items = items_.data();
  props.count = static_cast<uint16_t>(items_.size());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  props.labelText = screen.theme().titleText;
  props.labelText.bold = true;
  props.labelText.maxLines = 2;
  props.subtitleText = screen.theme().smallText;
  props.subtitleText.maxLines = 2;
  props.rowPaddingY = ui::pick(8, 10);
  props.rowStyles = fui::selectedPlainListRowStyles();
  syncListViewport(screen, props);
  if (mappedInput.hasTouch()) {
    props.selectedIndex = -1;
    activeNav().followPending = false;
  }
  props.separatorPaint = fui::Paint::none();
  fui::list(screen.frame(), screen.contentRect(), props);
}
