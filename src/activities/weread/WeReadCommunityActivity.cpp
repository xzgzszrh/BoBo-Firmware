#include "WeReadCommunityActivity.h"

#include <I18n.h>
#include <Memory.h>

#include "CrossPointSettings.h"
#include "WifiConfirmActivity.h"
#include "components/HeaderBackTapTarget.h"
#include "components/UITheme.h"
#include "components/UiDensity.h"
#include "components/WeReadTypography.h"
#include "fontIds.h"

namespace {
constexpr int kSide = ui::pick(24, 30);
constexpr int kLineGap = ui::pick(5, 6);
// Thoughts opened over the reading page: a sheet inset from the top edge with
// its own title bar instead of the screen header.
constexpr int kSheetTop = ui::pick(48, 60);
constexpr int kSheetBarHeight = ui::pick(64, 80);
constexpr int kFooterHeight = ui::pick(64, 80);
constexpr int kHighlightRowHeight = ui::pick(144, 180);
constexpr int kRefreshTapWidth = ui::pick(90, 112);
// Quote lines shown above the thoughts: more on tall screens.
int quoteLineLimit(int screenHeight) { return screenHeight > 750 ? 4 : 2; }

void multiline(GfxRenderer& renderer, int font, int x, int y, int width, const char* text, int lines,
               bool bold = false) {
  const auto style = bold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
  const auto wrapped = wrapReadingText(renderer, font, text, width, lines, style);
  const int height = renderer.getLineHeight(font) + kLineGap;
  for (size_t i = 0; i < wrapped.size(); ++i)
    renderer.drawText(font, x, y + i * height, wrapped[i].c_str(), true, style);
}
}  // namespace
WeReadCommunityActivity::WeReadCommunityActivity(GfxRenderer& renderer, MappedInputManager& input, std::string id,
                                                 uint32_t chapter, const WeReadCommunity::Highlight* selected)
    : Activity("WeReadCommunity", renderer, input), bookId_(std::move(id)), chapter_(chapter) {
  if (selected) {
    selected_ = *selected;
    detail_ = direct_ = true;
  }
}
void WeReadCommunityActivity::onEnter() {
  Activity::onEnter();
  if (direct_) {
    backdropBytes_ = renderer.getRegionByteSize(0, 0, renderer.getScreenWidth(), renderer.getScreenHeight());
    backdrop_ = HalMemory::allocatePsram(backdropBytes_);
    if (backdrop_)
      renderer.copyRegionToBuffer(0, 0, renderer.getScreenWidth(), renderer.getScreenHeight(), backdrop_.get(),
                                  backdropBytes_);
    loadThoughts();
  } else {
    const bool cached = WeReadCommunity::loadHighlights(bookId_.c_str(), chapter_, highlights_);
    if (!cached || SETTINGS.wereadNetworkMode == CrossPointSettings::WEREAD_NETWORK_ONLINE)
      request(WeReadBackground::Job::Highlights);
  }
  requestUpdate();
}
void WeReadCommunityActivity::onExit() {
  if (active_) WeReadBackground::instance().cancel(generation_);
  HeaderBackTapTarget::clear();
  Activity::onExit();
}
void WeReadCommunityActivity::request(WeReadBackground::Job job, bool approved) {
  if (active_ || pending_) return;
  if (!approved && SETTINGS.wereadNetworkMode != CrossPointSettings::WEREAD_NETWORK_ONLINE) {
    auto confirm = makeUniqueNoThrow<WifiConfirmActivity>(renderer, mappedInput);
    if (confirm)
      startActivityForResult(std::move(confirm), [this, job](const ActivityResult& result) {
        if (!result.isCancelled)
          request(job, true);
        else {
          status_ = tr(STR_COMM_OFFLINE_MISSING);
          requestUpdate();
        }
      });
    return;
  }
  job_ = job;
  approved_ = approved;
  pending_ = true;
  status_ = tr(STR_LOADING);
  requestUpdate();
}
void WeReadCommunityActivity::poll() {
  auto& worker = WeReadBackground::instance();
  if (active_ && generation_ != worker.generation()) active_ = false;
  if (active_ && !worker.busy() && worker.ready()) {
    const bool ok = worker.takeResult();
    active_ = false;
    if (ok) {
      if (job_ == WeReadBackground::Job::Highlights)
        WeReadCommunity::loadHighlights(bookId_.c_str(), chapter_, highlights_);
      else {
        WeReadCommunity::ThoughtPage page;
        if (WeReadCommunity::loadThoughts(bookId_.c_str(), selected_, requestCursor_, page))
          adoptThoughts(std::move(page));
      }
      status_ = nullptr;
    } else
      status_ = WeReadSkill::failureText();
    requestUpdate();
  }
  if (pending_ && !worker.busy()) {
    WeReadBackground::CommunityRequest req;
    req.chapter = job_ == WeReadBackground::Job::Thoughts ? selected_.chapterUid : chapter_;
    req.range = selected_.range;
    req.cursor = requestCursor_;
    req.syncKey = requestSyncKey_;
    active_ = worker.startCommunity(job_, bookId_, req, approved_);
    if (active_)
      generation_ = worker.generation();
    else
      status_ = WeReadSkill::failureText();
    pending_ = false;
    requestUpdate();
  }
}
void WeReadCommunityActivity::wrapThought() { linesDirty_ = true; }
void WeReadCommunityActivity::adoptThoughts(WeReadCommunity::ThoughtPage&& page) {
  if (requestCursor_ > displayedCursor_) {
    if (previousCount_ == previousCursors_.size()) {
      std::move(previousCursors_.begin() + 1, previousCursors_.end(), previousCursors_.begin());
      --previousCount_;
    }
    previousCursors_[previousCount_++] = displayedCursor_;
  } else if (requestCursor_ < displayedCursor_ && previousCount_ > 0) {
    --previousCount_;
  }
  displayedCursor_ = requestCursor_;
  thoughts_ = std::move(page);
  thoughtIndex_ = textPage_ = 0;
  wrapThought();
}
void WeReadCommunityActivity::loadThoughts() {
  requestCursor_ = displayedCursor_ = 0;
  previousCount_ = 0;
  requestSyncKey_ = 0;
  thoughtIndex_ = textPage_ = 0;
  thoughts_ = {};
  const bool cached = WeReadCommunity::loadThoughts(bookId_.c_str(), selected_, 0, thoughts_);
  wrapThought();
  if (!cached || SETTINGS.wereadNetworkMode == CrossPointSettings::WEREAD_NETWORK_ONLINE)
    request(WeReadBackground::Job::Thoughts);
}
void WeReadCommunityActivity::select(size_t index) {
  if (index >= highlights_.items.size()) return;
  if (active_) WeReadBackground::instance().cancel(generation_);
  active_ = pending_ = false;
  selected_ = highlights_.items[index];
  detail_ = true;
  status_ = nullptr;
  loadThoughts();
  requestUpdate();
}
void WeReadCommunityActivity::next(int direction) {
  if (!detail_) {
    const int page = static_cast<int>(listPage_) + direction;
    const int pages = std::max(1, (static_cast<int>(highlights_.items.size()) + rows_ - 1) / rows_);
    listPage_ = std::clamp(page, 0, pages - 1);
    requestUpdate();
    return;
  }
  const size_t textPages = std::max(size_t(1), (thoughtLines_.size() + rows_ - 1) / rows_);
  if (direction > 0 && textPage_ + 1 < textPages)
    ++textPage_;
  else if (direction < 0 && textPage_ > 0)
    --textPage_;
  else if (direction > 0 && thoughtIndex_ + 1 < thoughts_.items.size()) {
    ++thoughtIndex_;
    textPage_ = 0;
    wrapThought();
  } else if (direction < 0 && thoughtIndex_ > 0) {
    --thoughtIndex_;
    textPage_ = 0;
    wrapThought();
  } else if (direction < 0 && previousCount_ > 0 && !active_ && !pending_) {
    requestCursor_ = previousCursors_[previousCount_ - 1];
    requestSyncKey_ = 0;
    WeReadCommunity::ThoughtPage cached;
    if (WeReadCommunity::loadThoughts(bookId_.c_str(), selected_, requestCursor_, cached)) {
      adoptThoughts(std::move(cached));
      if (!thoughts_.items.empty()) thoughtIndex_ = thoughts_.items.size() - 1;
    } else
      request(WeReadBackground::Job::Thoughts);
  } else if (direction > 0 && thoughts_.hasMore && !active_ && !pending_) {
    requestCursor_ = thoughts_.next;
    requestSyncKey_ = thoughts_.syncKey;
    WeReadCommunity::ThoughtPage cached;
    if (WeReadCommunity::loadThoughts(bookId_.c_str(), selected_, requestCursor_, cached)) {
      adoptThoughts(std::move(cached));
    } else
      request(WeReadBackground::Job::Thoughts);
  }
  requestUpdate();
}
void WeReadCommunityActivity::loop() {
  int queuedX = 0, queuedY = 0;
  const bool tapped = mappedInput.wasScreenTapped(queuedX, queuedY);
  if (!tapped)
    poll();
  else
    MappedInputManager::injectTap(queuedX, queuedY);
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (detail_ && !direct_) {
      detail_ = false;
      status_ = nullptr;
      requestUpdate();
    } else
      finish();
    return;
  }
  int x = 0, y = 0;
  if (mappedInput.wasScreenTapped(x, y)) {
    const int w = renderer.getScreenWidth(), h = renderer.getScreenHeight();
    if (detail_ && direct_ && (y < kSheetTop || y >= sheetBottom_)) {
      finish();
      return;
    }
    if (y >= footerY_ && y < sheetBottom_) {
      if (detail_ && x > w / 3 && x < w * 2 / 3) {
        setResult(HighlightLocationResult{selected_.chapterUid, selected_.start, selected_.text});
        finish();
      } else
        next(x < w / 2 ? -1 : 1);
      return;
    }
    const auto& m = UITheme::getInstance().getMetrics();
    const int refreshBottom = direct_ ? kSheetTop + kSheetBarHeight : m.topPadding + m.headerHeight;
    if (x > w - kRefreshTapWidth && y < refreshBottom) {
      requestSyncKey_ = 0;
      request(detail_ ? WeReadBackground::Job::Thoughts : WeReadBackground::Job::Highlights);
      return;
    }
    if (!detail_ && y >= listTop_) {
      const size_t index = listPage_ * rows_ + (y - listTop_) / kHighlightRowHeight;
      // My notes: a mark leads back to its place in the book.
      if (chapter_ == WeReadCommunity::kMyNotes && index < highlights_.items.size()) {
        const auto& mark = highlights_.items[index];
        setResult(HighlightLocationResult{mark.chapterUid, mark.start, mark.text});
        finish();
        return;
      }
      select(index);
    }
    if (detail_ && thoughts_.items.empty() && y > h / 2) request(WeReadBackground::Job::Thoughts);
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Down) ||
      mappedInput.wasReleased(MappedInputManager::Button::Right))
    next(1);
  if (mappedInput.wasReleased(MappedInputManager::Button::Up) ||
      mappedInput.wasReleased(MappedInputManager::Button::Left))
    next(-1);
}
void WeReadCommunityActivity::render(RenderLock&&) {
  const int w = renderer.getScreenWidth(), h = renderer.getScreenHeight();
  const int side = kSide, quoteIndent = ui::pick(14, 18);
  if (linesDirty_) {
    thoughtLines_.clear();
    if (thoughtIndex_ < thoughts_.items.size())
      thoughtLines_ = wrapReadingText(renderer, UI_10_FONT_ID, thoughts_.items[thoughtIndex_].text,
                                      w - side * 2 - ui::pick(16, 20), 160);
    linesDirty_ = false;
  }
  const int bodyLineH = renderer.getLineHeight(UI_10_FONT_ID) + kLineGap;
  sheetBottom_ = h;
  if (detail_ && direct_) {
    const int quoteRows = std::max(1, static_cast<int>(wrapReadingText(renderer, UI_10_FONT_ID, selected_.text,
                                                                       w - side * 2 - quoteIndent, quoteLineLimit(h))
                                                           .size()));
    sheetBottom_ = std::min(h, kSheetTop + kSheetBarHeight + quoteRows * bodyLineH + ui::pick(16, 20) +
                                   ui::pick(32, 40) + ui::pick(18, 22) + ui::pick(32, 40) +
                                   std::clamp(static_cast<int>(thoughtLines_.size()), 2, 12) * bodyLineH +
                                   ui::pick(28, 36) + kFooterHeight);
  }
  const int footer = sheetBottom_ - kFooterHeight;
  footerY_ = footer;
  int top = 0;
  const auto& m = UITheme::getInstance().getMetrics();
  int refreshY = m.topPadding + m.batteryBarHeight +
                 (m.headerHeight - m.batteryBarHeight - renderer.getLineHeight(SMALL_FONT_ID)) / 2;
  if (detail_ && direct_ && backdrop_) {
    renderer.copyBufferToRegion(0, 0, w, h, backdrop_.get(), backdropBytes_);
    top = kSheetTop;
    renderer.fillRoundedRect(ui::pick(8, 10), top, w - ui::pick(16, 20), sheetBottom_ - top, ui::pick(8, 10),
                             Color::White);
    renderer.drawRoundedRect(ui::pick(8, 10), top, w - ui::pick(16, 20), sheetBottom_ - top, ui::pick(1, 2),
                             ui::pick(8, 10), true);
    renderer.drawText(UI_10_FONT_ID, side, top + (kSheetBarHeight - renderer.getLineHeight(UI_10_FONT_ID)) / 2, "<");
    renderer.drawText(UI_12_FONT_ID, side + ui::pick(36, 46),
                      top + (kSheetBarHeight - renderer.getLineHeight(UI_12_FONT_ID)) / 2, tr(STR_COMM_THOUGHTS), true,
                      EpdFontFamily::BOLD);
    HeaderBackTapTarget::set(ui::pick(8, 10), top, ui::pick(70, 88), kSheetBarHeight);
    refreshY = top + (kSheetBarHeight - renderer.getLineHeight(SMALL_FONT_ID)) / 2;
    top += kSheetBarHeight;
  } else {
    renderer.clearScreen();
    GUI.drawHeader(renderer, Rect{0, m.topPadding, w, m.headerHeight},
                   detail_                                 ? tr(STR_COMM_THOUGHTS)
                   : chapter_ == WeReadCommunity::kMyNotes ? tr(STR_COMM_MY_NOTES)
                                                           : tr(STR_COMM_HIGHLIGHTS),
                   nullptr, true);
    top = m.topPadding + m.headerHeight + 12;
    listTop_ = top;
  }
  const char* refresh = tr(STR_COMM_REFRESH);
  renderer.drawText(SMALL_FONT_ID, w - side - renderer.getTextWidth(SMALL_FONT_ID, refresh), refreshY, refresh);
  if (!detail_) {
    // Highlight rows per page follow the screen height.
    rows_ = std::max(1, (footer - top) / kHighlightRowHeight);
    for (int row = 0; row < rows_; ++row) {
      const size_t i = listPage_ * rows_ + row;
      if (i >= highlights_.items.size()) break;
      const auto& mark = highlights_.items[i];
      const int y = top + row * kHighlightRowHeight;
      const auto preview = WeReadCommunity::boundedText(mark.text.c_str(), 320);
      multiline(renderer, UI_10_FONT_ID, side, y + ui::pick(4, 6), w - side * 2, preview.c_str(), 3);
      renderer.drawText(SMALL_FONT_ID, side, y + ui::pick(86, 108),
                        renderer.truncatedText(SMALL_FONT_ID, mark.chapter.c_str(), w - ui::pick(160, 200)).c_str());
      if (chapter_ != WeReadCommunity::kMyNotes) {
        char heat[48];
        snprintf(heat, sizeof(heat), tr(STR_COMM_PEOPLE_FMT), static_cast<unsigned>(mark.readers));
        renderer.drawText(SMALL_FONT_ID, side, y + ui::pick(111, 140), heat);
      }
      renderer.drawLine(side, y + kHighlightRowHeight - ui::pick(4, 6), w - side,
                        y + kHighlightRowHeight - ui::pick(4, 6), ui::pick(1, 2), true);
    }
    if (highlights_.items.empty())
      multiline(renderer, UI_10_FONT_ID, side, top + ui::pick(100, 126), w - side * 2,
                status_                                 ? status_
                : chapter_ == WeReadCommunity::kMyNotes ? tr(STR_COMM_MY_EMPTY)
                                                        : tr(STR_COMM_NO_HIGHLIGHTS),
                3);
  } else {
    const int quoteLines = std::max(1, static_cast<int>(wrapReadingText(renderer, UI_10_FONT_ID, selected_.text,
                                                                        w - side * 2 - quoteIndent, quoteLineLimit(h))
                                                            .size()));
    const int lineH = bodyLineH;
    renderer.fillRect(side, top + 4, 2, quoteLines * lineH, true);
    multiline(renderer, UI_10_FONT_ID, side + quoteIndent, top + 4, w - side * 2 - quoteIndent, selected_.text.c_str(),
              quoteLines);
    top += quoteLines * lineH + ui::pick(16, 20);
    char heat[64];
    snprintf(heat, sizeof(heat), tr(STR_COMM_PEOPLE_FMT), static_cast<unsigned>(selected_.readers));
    renderer.drawText(SMALL_FONT_ID, side, top, heat);
    top += ui::pick(32, 40);
    renderer.drawLine(side, top, w - side, top, ui::pick(1, 2), true);
    top += ui::pick(18, 22);
    if (thoughtIndex_ < thoughts_.items.size()) {
      const auto& thought = thoughts_.items[thoughtIndex_];
      renderer.drawText(
          UI_10_FONT_ID, side, top,
          renderer
              .truncatedText(UI_10_FONT_ID, thought.author.empty() ? tr(STR_WR_READER) : thought.author.c_str(),
                             w - side * 2, EpdFontFamily::BOLD)
              .c_str(),
          true, EpdFontFamily::BOLD);
      top += ui::pick(32, 40);
      rows_ = std::max(1, (footer - top - ui::pick(28, 36)) / lineH);
      for (int row = 0; row < rows_ && textPage_ * rows_ + row < thoughtLines_.size(); ++row)
        renderer.drawText(UI_10_FONT_ID, side, top + row * lineH, thoughtLines_[textPage_ * rows_ + row].c_str());
      char count[64];
      snprintf(count, sizeof(count), "%u / %u", static_cast<unsigned>(displayedCursor_ + thoughtIndex_ + 1),
               static_cast<unsigned>(thoughts_.total));
      renderer.drawText(SMALL_FONT_ID, side, footer - ui::pick(24, 30), count);
    } else
      multiline(renderer, UI_10_FONT_ID, side, top + ui::pick(28, 36), w - side * 2,
                status_ ? status_ : tr(STR_COMM_NO_THOUGHTS), 3);
  }
  renderer.drawLine(side, footer, w - side, footer, ui::pick(1, 2), true);
  const bool moreText = detail_ && (textPage_ + 1) * rows_ < thoughtLines_.size();
  const char* controls[3] = {detail_ && textPage_ > 0 ? tr(STR_COMM_PREVIOUS_PAGE) : tr(STR_COMM_PREVIOUS),
                             detail_                                 ? tr(STR_COMM_ORIGINAL)
                             : chapter_ == WeReadCommunity::kMyNotes ? ""
                                                                     : tr(STR_COMM_TOP20),
                             moreText ? tr(STR_COMM_NEXT_PAGE) : tr(STR_COMM_NEXT)};
  const int controlY = footer + (kFooterHeight - renderer.getLineHeight(SMALL_FONT_ID)) / 2;
  for (int i = 0; i < 3; ++i) {
    const int width = w / 3, tw = renderer.getTextWidth(SMALL_FONT_ID, controls[i]);
    renderer.drawText(SMALL_FONT_ID, i * width + (width - tw) / 2, controlY, controls[i]);
  }
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
