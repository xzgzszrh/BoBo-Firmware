#include "MomentsActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>
#include <variant>

#include "MappedInputManager.h"
#include "MomentActivity.h"
#include "MomentsUi.h"
#include "activities/ai/CapsulePhotoActivity.h"
#include "camera/CameraUi.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "components/WeReadTypography.h"
#include "fontIds.h"

namespace {

using Button = MappedInputManager::Button;
using SwipeDir = MappedInputManager::SwipeDir;
namespace chrome = ui::chrome;

constexpr int kSide = ui::px(24);
constexpr int kShootHeight = ui::px(64);
constexpr int kRowHeight = ui::px(100);
constexpr int kPagesBand = ui::px(36);
constexpr int kTextGap = ui::px(16);

bool hit(const Rect& r, const int x, const int y) {
  return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}

void centered(const GfxRenderer& renderer, const int fontId, const int cx, const int y, const char* text) {
  renderer.drawText(fontId, cx - renderer.getTextWidth(fontId, text) / 2, y, text);
}

}  // namespace

MomentsActivity::Layout MomentsActivity::layout() const {
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  Layout l;
  const int top = m.topPadding + m.headerHeight + ui::px(16);
  l.shoot = Rect{kSide, top, w - 2 * kSide, kShootHeight};
  l.listTop = top + kShootHeight + ui::px(16);
  l.pagesY = h - kPagesBand;
  l.rows = std::max(1, (l.pagesY - l.listTop) / kRowHeight);
  return l;
}

int MomentsActivity::pageCount() const {
  const int rows = layout().rows;
  return std::max(1, (static_cast<int>(ids_.size()) + rows - 1) / rows);
}

void MomentsActivity::onEnter() {
  Activity::onEnter();
  reload();
}

void MomentsActivity::reload() {
  ids_ = moments::list();
  page_ = std::clamp(page_, 0, pageCount() - 1);
  loadPage();
  requestUpdate();
}

void MomentsActivity::loadPage() {
  rows_.clear();
  const int rows = layout().rows;
  const size_t first = static_cast<size_t>(page_) * rows;
  for (size_t i = first; i < ids_.size() && i < first + rows; ++i) {
    moments::Moment m;
    if (moments::load(ids_[i], m)) rows_.push_back(std::move(m));
  }
  mark_ = moments::ui::queueMark();
}

void MomentsActivity::shoot() {
  const std::string id = moments::newId();
  auto page = makeUniqueNoThrow<CapsulePhotoActivity>(renderer, mappedInput,
                                                      CapsulePhotoActivity::Folder{moments::dir(id)});
  if (!page) return;
  startActivityForResult(std::move(page), [this, id](const ActivityResult& result) {
    if (result.isCancelled || !std::holds_alternative<FilePathResult>(result.data)) {
      moments::remove(id);  // nothing kept (a save that failed may have left the folder)
      return;
    }
    moments::created(id);
    page_ = 0;
    reload();
    open(id);
  });
}

void MomentsActivity::open(const std::string& id) {
  auto page = makeUniqueNoThrow<MomentActivity>(renderer, mappedInput, id);
  if (!page) return;
  startActivityForResult(std::move(page), [this](const ActivityResult&) { reload(); });
}

void MomentsActivity::loop() {
  if (mappedInput.wasReleased(Button::Back)) {
    finish();
    return;
  }
  int x = 0;
  int y = 0;
  if (mappedInput.wasScreenTapped(x, y)) {
    const Layout l = layout();
    if (hit(l.shoot, x, y)) {
      shoot();
    } else if (y >= l.listTop && x >= kSide && x < renderer.getScreenWidth() - kSide) {
      const int row = (y - l.listTop) / kRowHeight;
      if (row < static_cast<int>(rows_.size())) open(rows_[row].id);
    }
    return;
  }
  const SwipeDir swipe = mappedInput.wasSwipe();
  if (swipe == SwipeDir::Up && page_ + 1 < pageCount()) {
    ++page_;
    loadPage();
    requestUpdate();
    return;
  }
  if (swipe == SwipeDir::Down && page_ > 0) {
    --page_;
    loadPage();
    requestUpdate();
    return;
  }
  // The queue moved on: a moment that waited for it may be in the journal now.
  const int mark = moments::ui::queueMark();
  if (mark == mark_) return;
  mark_ = mark;
  if (std::any_of(rows_.begin(), rows_.end(), [](const moments::Moment& m) { return m.state == moments::State::Sending; })) {
    loadPage();
    requestUpdate();
  }
}

void MomentsActivity::render(RenderLock&&) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const Layout l = layout();
  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, w, metrics.headerHeight}, tr(STR_MOMENT_APP), nullptr, true);

  // 拍一张: the camera and the label, white on a black capsule.
  chrome::fillCapsule(renderer, l.shoot);
  const char* shoot = tr(STR_MOMENT_SHOOT);
  const int glyphW = ui::px(26);
  const int gap = ui::px(12);
  const int labelW = renderer.getTextWidth(UI_12_FONT_ID, shoot);
  const int startX = l.shoot.x + (l.shoot.width - glyphW - gap - labelW) / 2;
  camera::ui::drawGlyph(renderer, startX + glyphW / 2, l.shoot.y + l.shoot.height / 2, 1.0f, false);
  renderer.drawText(UI_12_FONT_ID, startX + glyphW + gap,
                    chrome::textTop(renderer, UI_12_FONT_ID, l.shoot.y, l.shoot.height), shoot, false);

  if (ids_.empty()) {
    const int y = l.listTop + ui::px(72);
    centered(renderer, UI_12_FONT_ID, w / 2, y, tr(STR_MOMENT_EMPTY));
    int lineY = y + renderer.getLineHeight(UI_12_FONT_ID) + ui::px(12);
    for (const auto& line : wrapReadingText(renderer, SMALL_FONT_ID, tr(STR_MOMENT_EMPTY_HINT), w - 2 * kSide, 3)) {
      centered(renderer, SMALL_FONT_ID, w / 2, lineY, line.c_str());
      lineY += renderer.getLineHeight(SMALL_FONT_ID) + ui::px(4);
    }
  }

  for (size_t i = 0; i < rows_.size(); ++i) {
    const moments::Moment& m = rows_[i];
    const int y = l.listTop + static_cast<int>(i) * kRowHeight;
    const Rect thumb{kSide, y + (kRowHeight - moments::kThumbHeight) / 2, moments::kThumbWidth,
                     moments::kThumbHeight};
    if (!moments::ui::drawBmpFile(renderer, moments::thumbPath(m.id), thumb)) {
      renderer.drawRect(thumb.x, thumb.y, thumb.width, thumb.height, chrome::kHairline, true);
      camera::ui::drawGlyph(renderer, thumb.x + thumb.width / 2, thumb.y + thumb.height / 2, 1.0f, true);
    }
    const int textX = thumb.x + thumb.width + kTextGap;
    const int textW = w - kSide - textX;
    char line[96];
    int textY = y + ui::px(12);
    moments::ui::formatWhen(m.startedAt, line, sizeof(line));
    renderer.drawText(UI_12_FONT_ID, textX, textY, line);
    textY += renderer.getLineHeight(UI_12_FONT_ID) + ui::px(4);
    // "旁白 0:12 · 2 张照片"
    char narration[48];
    if (m.narration.empty())
      snprintf(narration, sizeof(narration), "%s", tr(STR_MOMENT_NO_NARRATION));
    else
      moments::ui::formatNarration(m.narrationMs, narration, sizeof(narration));
    char photos[32];
    snprintf(photos, sizeof(photos), tr(STR_CAM_PHOTOS_FMT), m.photos);
    snprintf(line, sizeof(line), "%s · %s", narration, photos);
    renderer.drawText(SMALL_FONT_ID, textX, textY, renderer.truncatedText(SMALL_FONT_ID, line, textW).c_str());
    textY += renderer.getLineHeight(SMALL_FONT_ID) + ui::px(2);
    if (const char* state = moments::ui::stateText(m.state)) renderer.drawText(SMALL_FONT_ID, textX, textY, state);
    if (i + 1 < rows_.size()) chrome::rule(renderer, kSide, y + kRowHeight - 1, w - 2 * kSide);
  }

  const int pages = pageCount();
  if (pages > 1) {
    char text[16];
    snprintf(text, sizeof(text), "%d / %d", page_ + 1, pages);
    centered(renderer, SMALL_FONT_ID, w / 2, chrome::textTop(renderer, SMALL_FONT_ID, l.pagesY, kPagesBand), text);
  }
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
