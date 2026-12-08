#include "PodcastActivity.h"

#include <I18n.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>

#include "activities/Activity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "media/PodcastWorker.h"
#include "network/BoBoCloud.h"

namespace media::podcast {
namespace {
enum class Action { Item, Toggle, Rewind, Forward, Previous, Next, Reload };
struct Choice {
  Action action;
  unsigned row = 0;
};
class Browser final : public Activity {
 public:
  Browser(GfxRenderer& r, MappedInputManager& i) : Activity("PodcastBrowser", r, i) {}
  void onEnter() override {
    Activity::onEnter();
    RenderLock guard;
    readPage(true);
  }
  void onExit() override {
    closeSession(session_);
    session_ = nullptr;
    Activity::onExit();
  }
  bool preventAutoSleep() override { return pending_; }
  void loop() override {
    RenderLock lock(RenderLock::Mode::Try);
    if (!lock.ownsLock()) return;
    using B = MappedInputManager::Button;
    if (mappedInput.wasReleased(B::Back)) {
      if (pending_ || id_.empty()) {
        finish();
        return;
      }
      if (kindOf(id_) == Kind::Episode)
        id_ = show_;
      else {
        id_.clear();
        show_.clear();
      }
      readPage();
      return;
    }
    if (pending_) {
      if (!poll(*session_, view_)) return;
      pending_ = false;
      if (view_.generation != bobocloud::accountGeneration() || view_.status == Status::Changed) {
        readPage();
        return;
      }
      buildChoices();
      invalidate();
      return;
    }
    if (view_.generation != bobocloud::accountGeneration()) {
      readPage();
      return;
    }
    if (!presented_ || !count_) return;
    int x = 0, y = 0;
    if (mappedInput.wasScreenTapped(x, y)) {
      const int offset = y - top();
      if (offset >= 0 && offset < count_ * height()) activate(choices_[offset / height()]);
    } else if (mappedInput.wasReleased(B::Confirm))
      activate(choices_[selected_]);
    else if (mappedInput.wasReleased(B::Up) || mappedInput.wasReleased(B::Left))
      select(-1);
    else if (mappedInput.wasReleased(B::Down) || mappedInput.wasReleased(B::Right))
      select(1);
  }
  void render(RenderLock&&) override {
    const auto& m = UITheme::getInstance().getMetrics();
    const int w = renderer.getScreenWidth(), side = m.contentSidePadding;
    renderer.clearScreen();
    GUI.drawHeader(renderer, Rect{0, m.topPadding, w, m.headerHeight}, tr(STR_PODCAST_CATALOG));
    auto line = [&](int y, const char* s, bool black = true) {
      const auto clipped = renderer.truncatedText(UI_10_FONT_ID, s, w - side * 3);
      renderer.drawText(UI_10_FONT_ID, side + side / 4, y, clipped.c_str(), black);
    };
    // Never paint private values from an old account when a covered screen is revealed.
    const bool current = !pending_ && view_.generation == bobocloud::accountGeneration();
    if (current) {
      line(top() - height(), id_.empty() ? tr(STR_PODCAST_ROOT) : view_.page.parent.title.c_str());
      for (int i = 0; i < count_; ++i) {
        const int y = top() + height() * i;
        if (i == selected_) renderer.fillRect(side, y, w - 2 * side, height(), true);
        line(y + (height() - renderer.getLineHeight(UI_10_FONT_ID)) / 2, label(choices_[i]).c_str(), i != selected_);
      }
    }
    line(top() + height() * 8, current ? note().c_str() : tr(STR_PODCAST_READING));
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    presented_ = current;
  }

 private:
  int height() const {
    const auto& m = UITheme::getInstance().getMetrics();
    return std::max(1, (renderer.getScreenHeight() - m.topPadding - m.headerHeight) / 11);
  }
  int top() const {
    const auto& m = UITheme::getInstance().getMetrics();
    return m.topPadding + m.headerHeight + height();
  }
  unsigned& offset() { return id_.empty() ? rootOffset_ : showOffset_; }
  bool editable() const { return view_.status == Status::Ok || view_.status == Status::Full; }
  void invalidate() {
    presented_ = false;
    requestUpdate();
  }
  void select(int step) {
    selected_ = (selected_ + count_ + step) % count_;
    invalidate();
  }
  void readPage(bool refresh = false, bool edit = false, uint32_t absolute = 0) {
    // A write carries the generation of the visible row, never one sampled after the tap.
    const auto generation = edit ? view_.generation : bobocloud::accountGeneration();
    if (!session_) session_ = openSession();
    pending_ = session_ && submit(*session_, {id_, offset(), generation, refresh, edit, absolute});
    view_ = {};
    view_.generation = generation;
    selected_ = count_ = 0;
    if (!pending_) buildChoices();
    invalidate();
  }
  void buildChoices() {
    count_ = 0;
    auto add = [&](Action a, unsigned i = 0) { choices_[count_++] = {a, i}; };
    const auto kind = kindOf(id_);
    if (editable() && (kind == Kind::Show || kind == Kind::Radio)) add(Action::Toggle);
    if (editable() && kind == Kind::Episode) {
      add(Action::Rewind);
      add(Action::Forward);
    }
    for (unsigned i = 0; i < view_.page.count; ++i) add(Action::Item, i);
    if (kind == Kind::None || kind == Kind::Show) {
      if (offset()) add(Action::Previous);
      if (view_.page.more) add(Action::Next);
    }
    if (id_.empty() || !count_ || view_.status == Status::StateError) add(Action::Reload);
  }
  std::string label(Choice c) const {
    const auto value = view_.page.parent.value;
    switch (c.action) {
      case Action::Item: {
        const auto& r = view_.page.rows[c.row];
        const auto kind = kindOf(r.id);
        if (kind == Kind::Show || kind == Kind::Radio) {
          std::string label = kind == Kind::Show ? (r.value ? tr(STR_PODCAST_SUBSCRIBED) : tr(STR_PODCAST_SHOW))
                                                 : (r.value ? tr(STR_PODCAST_FAVORITE) : tr(STR_PODCAST_RADIO));
          label.append(" · ").append(r.title);
          return label;
        }
        if (!r.value) return r.title;
        char seconds[32];
        snprintf(seconds, sizeof(seconds), tr(STR_PODCAST_SECONDS_FMT), static_cast<unsigned>(r.value));
        return r.title + " · " + seconds;
      }
      case Action::Toggle:
        if (kindOf(id_) == Kind::Radio) return value ? tr(STR_PODCAST_UNFAVORITE) : tr(STR_PODCAST_FAVORITE_RADIO);
        return value ? tr(STR_PODCAST_UNSUBSCRIBE) : tr(STR_PODCAST_SUBSCRIBE);
      case Action::Rewind:
        return tr(STR_PODCAST_MARK_BACK);
      case Action::Forward:
        return tr(STR_PODCAST_MARK_FORWARD);
      case Action::Previous:
        return tr(STR_CLOUD_PREV);
      case Action::Next:
        return tr(STR_CLOUD_NEXT);
      case Action::Reload:
        return tr(STR_PODCAST_RELOAD);
    }
    return {};
  }
  std::string note() const {
    switch (view_.status) {
      case Status::Busy:
        return tr(STR_PODCAST_BUSY);
      case Status::NoCatalog:
        return tr(STR_PODCAST_NO_CATALOG);
      case Status::NotFound:
        return tr(STR_PODCAST_REMOVED);
      case Status::Guest:
        return kindOf(id_) == Kind::Episode || kindOf(id_) == Kind::Radio ? tr(STR_PODCAST_GUEST_MEDIA)
                                                                          : tr(STR_PODCAST_GUEST);
      case Status::StateError:
        return tr(STR_PODCAST_STATE_ERROR);
      case Status::Full:
        return tr(STR_PODCAST_FULL);
      default:
        break;
    }
    if (kindOf(id_) == Kind::Episode) {
      char mark[96];
      snprintf(mark, sizeof(mark), tr(STR_PODCAST_MARK_FMT), static_cast<unsigned>(view_.page.parent.value));
      return mark;
    }
    if (kindOf(id_) == Kind::Radio) return tr(STR_PODCAST_RADIO_NOTE);
    if (!view_.page.count) return id_.empty() ? tr(STR_PODCAST_EMPTY) : tr(STR_PODCAST_NO_EPISODES);
    return tr(STR_PODCAST_LOCAL);
  }
  void activate(Choice c) {
    const auto value = view_.page.parent.value;
    switch (c.action) {
      case Action::Item:
        id_ = view_.page.rows[c.row].id;
        if (kindOf(id_) == Kind::Show) {
          show_ = id_;
          showOffset_ = 0;
        }
        break;
      case Action::Previous:
        offset() -= kPageSize;
        break;
      case Action::Next:
        offset() += kPageSize;
        break;
      case Action::Toggle:
        readPage(false, true, !value);
        return;
      case Action::Rewind:
        readPage(false, true, value > 30 ? value - 30 : 0);
        return;
      case Action::Forward:
        readPage(false, true, std::min(value, UINT32_MAX - 30) + 30);
        return;
      case Action::Reload:
        if (id_.empty() || kindOf(id_) == Kind::Show) offset() = 0;
        readPage(true);
        return;
    }
    readPage();
  }
  Session* session_ = nullptr;
  Reply view_;
  std::string id_, show_;
  unsigned rootOffset_ = 0, showOffset_ = 0;
  Choice choices_[kPageSize + 3]{};
  int selected_ = 0, count_ = 0;
  bool presented_ = false, pending_ = false;
};
}  // namespace
bool openBrowser(GfxRenderer& renderer, MappedInputManager& input) {
  auto page = makeUniqueNoThrow<Browser>(renderer, input);
  if (!page) return false;
  activityManager.pushActivity(std::move(page));
  return true;
}
}  // namespace media::podcast
