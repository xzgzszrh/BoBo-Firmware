#include "PlannerTextActivity.h"

#include <I18n.h>

#include <algorithm>
#include <cstring>

#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "components/WeReadTypography.h"
#include "fontIds.h"

namespace {
constexpr int kSide = ui::px(24);
// Bottom band: tap the left half for the previous page, the right half for the next.
constexpr int kPagerHeight = ui::px(64);
constexpr int kMaxLines = 1024;

const char* materialMark(const char* kind) {
  if (!strcmp(kind, "done")) return tr(STR_JOURNAL_MARK_DONE);
  if (!strcmp(kind, "created")) return tr(STR_JOURNAL_MARK_NEW);
  if (!strcmp(kind, "memory")) return tr(STR_JOURNAL_MARK_MEMORY);
  return tr(STR_JOURNAL_MARK_THOUGHT);
}
}  // namespace

void PlannerTextActivity::onEnter() {
  Activity::onEnter();
  if (!path_.empty()) {
    text_ = tr(STR_LOADING);
    feed_.load(path_);
  }
  requestUpdate();
}

void PlannerTextActivity::onExit() {
  feed_.release(renderer);
  Activity::onExit();
}

void PlannerTextActivity::compose() {
  const JsonVariantConst data = feed_.data();
  std::string text;
  if (kind_ == Kind::JournalDay) {
    const char* diary = data["diary"] | "";
    const char* status = data["status"] | "";
    text += std::string(tr(STR_JOURNAL_DIARY)) + "\n";
    if (diary[0])
      text += diary;
    else
      text += !strcmp(status, "queued") ? tr(STR_JOURNAL_QUEUED) : tr(STR_JOURNAL_NOT_WRITTEN);
    text += "\n\n";
    JsonArrayConst material = data["material"].as<JsonArrayConst>();
    if (material.size()) {
      text += std::string(tr(STR_JOURNAL_TIMELINE)) + "\n";
      for (JsonVariantConst m : material) {
        text += std::string(m["time"] | "") + "  " + materialMark(m["kind"] | "") + "  " + (m["text"] | "") + "\n";
      }
      text += "\n";
    }
    const char* note = data["note"] | "";
    if (note[0]) text += std::string(tr(STR_JOURNAL_NOTE)) + "\n" + note + "\n";
  } else if (kind_ == Kind::MemoryFile) {
    JsonVariantConst file = data["file"];
    const char* title = file["title"] | "";
    if (title[0]) title_ = title;
    std::string meta = file["folder"] | "";
    const char* updated = file["updated"] | "";
    if (updated[0]) meta += (meta.empty() ? "" : " · ") + std::string(updated);
    if (!meta.empty()) text += meta + "\n\n";
    const char* body = file["body"] | "";
    text += body[0] ? body : tr(STR_MEMORY_EMPTY_NOTE);
    std::string tags;
    for (const char* tag : file["tags"].as<JsonArrayConst>()) tags += std::string("#") + (tag ? tag : "") + " ";
    if (!tags.empty()) text += "\n\n" + tags;
  }
  RenderLock lock;
  text_ = std::move(text);
  width_ = 0;  // re-wrap
  page_ = 0;
}

void PlannerTextActivity::loop() {
  if (feed_.poll()) {
    if (feed_.state() == PlannerFeed::State::Ready) {
      compose();
    } else {
      RenderLock lock;
      text_ = feed_.error();
      width_ = 0;
    }
    requestUpdate();
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return;
  }
  int x = 0, y = 0, step = 0;
  if (mappedInput.wasScreenTapped(x, y) && y >= renderer.getScreenHeight() - kPagerHeight)
    step = x < renderer.getScreenWidth() / 2 ? -1 : 1;
  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Up || swipe == MappedInputManager::SwipeDir::Left) step = 1;
  if (swipe == MappedInputManager::SwipeDir::Down || swipe == MappedInputManager::SwipeDir::Right) step = -1;
  if (mappedInput.wasReleased(MappedInputManager::Button::Down) ||
      mappedInput.wasReleased(MappedInputManager::Button::Right))
    step = 1;
  if (mappedInput.wasReleased(MappedInputManager::Button::Up) ||
      mappedInput.wasReleased(MappedInputManager::Button::Left))
    step = -1;
  if (step) {
    const int pages = std::max(1, (static_cast<int>(lines_.size()) + rows_ - 1) / rows_);
    const int next = std::clamp(page_ + step, 0, pages - 1);
    if (next != page_) {
      page_ = next;
      requestUpdate();
    }
  }
}

void PlannerTextActivity::render(RenderLock&&) {
  const int w = renderer.getScreenWidth(), h = renderer.getScreenHeight();
  const auto& m = UITheme::getInstance().getMetrics();
  if (width_ != w) {
    width_ = w;
    lines_ = wrapReadingText(renderer, UI_10_FONT_ID, text_, w - kSide * 2, kMaxLines);
  }
  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, m.topPadding, w, m.headerHeight}, title_.c_str(), nullptr, true);
  const int top = m.topPadding + m.headerHeight + ui::px(16);
  const int lineH = renderer.getLineHeight(UI_10_FONT_ID) + ui::px(6);
  rows_ = std::max(1, (h - top - kPagerHeight) / lineH);
  const int pages = std::max(1, (static_cast<int>(lines_.size()) + rows_ - 1) / rows_);
  page_ = std::min(page_, pages - 1);
  for (int i = 0; i < rows_ && page_ * rows_ + i < static_cast<int>(lines_.size()); ++i)
    renderer.drawText(UI_10_FONT_ID, kSide, top + i * lineH, lines_[page_ * rows_ + i].c_str());
  if (pages > 1) {
    ui::chrome::pageDots(renderer, Rect{0, h - kPagerHeight, w, kPagerHeight}, std::min(pages, 12),
                         std::min(page_, 11));
  }
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
