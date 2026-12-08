#include "CapsuleDetailActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>
#include <Memory.h>
#include <bobo/input.h>

#include <algorithm>
#include <cstdio>
#include <variant>

#include "activities/ai/CapsulePhotoActivity.h"
#include "camera/CameraUi.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "components/WeReadTypography.h"
#include "fontIds.h"

namespace {
namespace chrome = ui::chrome;
constexpr int kSide = ui::px(24);
constexpr int kMaxPhotos = 4;  // per capsule, the cloud's limit
constexpr int kRowFromBottom = ui::px(120);
constexpr int kPillHeight = ui::px(44);
}  // namespace

void CapsuleDetailActivity::onEnter() {
  Activity::onEnter();
  requestUpdate();
}

// 补一张照片, right-aligned in the photo row near the bottom.
Rect CapsuleDetailActivity::addRect() const {
  const int w = renderer.getScreenWidth();
  const int pillW = chrome::pillWidth(renderer, UI_10_FONT_ID, tr(STR_CAM_ADD)) + ui::px(28);
  return Rect{w - kSide - pillW, renderer.getScreenHeight() - kRowFromBottom, pillW, kPillHeight};
}

void CapsuleDetailActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return;
  }
  int x = 0;
  int y = 0;
  if (!mappedInput.wasScreenTapped(x, y) || added_ || photos_ >= kMaxPhotos) return;
  const Rect add = addRect();
  if (x < add.x || x >= add.x + add.width || y < add.y || y >= add.y + add.height) return;
  auto page = makeUniqueNoThrow<CapsulePhotoActivity>(renderer, mappedInput, capsuleId_);
  if (!page) return;
  startActivityForResult(std::move(page), [this](const ActivityResult& result) {
    if (!result.isCancelled && std::holds_alternative<FilePathResult>(result.data)) added_ = true;
  });
}

void CapsuleDetailActivity::render(RenderLock&&) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int top = m.topPadding + m.headerHeight + ui::px(16);
  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, m.topPadding, w, m.headerHeight}, title_.c_str(), nullptr, true);
  int y = top;
  if (!meta_.empty()) {
    const auto meta = wrapReadingText(renderer, SMALL_FONT_ID, meta_, w - 2 * kSide, 2);
    for (const auto& line : meta) {
      renderer.drawText(SMALL_FONT_ID, kSide, y, line.c_str());
      y += renderer.getLineHeight(SMALL_FONT_ID) + ui::px(4);
    }
    y += ui::px(12);
  }
  // The text down to the photo row; a longer one ends in "…".
  const Rect add = addRect();
  const int lineH = renderer.getLineHeight(UI_12_FONT_ID) + ui::px(6);
  const int rows = std::max(1, (add.y - ui::px(24) - y) / lineH);
  auto lines = wrapReadingText(renderer, UI_12_FONT_ID, text_, w - 2 * kSide, rows + 1);
  if (static_cast<int>(lines.size()) > rows) {
    lines.resize(rows);
    lines.back() += "…";
  }
  for (const auto& line : lines) {
    renderer.drawText(UI_12_FONT_ID, kSide, y, line.c_str());
    y += lineH;
  }
  // Photos: the count, and the way to add one.
  chrome::rule(renderer, kSide, add.y - ui::px(16), w - 2 * kSide);
  const int glyphY = add.y + add.height / 2;
  camera::ui::drawGlyph(renderer, kSide + ui::px(16), glyphY, 1.0f, true);
  char count[48];
  snprintf(count, sizeof(count), tr(STR_CAM_PHOTOS_FMT), photos_);
  renderer.drawText(UI_10_FONT_ID, kSide + ui::px(40), chrome::textTop(renderer, UI_10_FONT_ID, add.y, add.height),
                    count);
  int noteY = add.y + add.height + ui::px(10);
  if (added_ || photos_ >= kMaxPhotos) {
    renderer.drawText(SMALL_FONT_ID, kSide, noteY, added_ ? tr(STR_CAM_QUEUED) : tr(STR_CAM_FULL));
    noteY += renderer.getLineHeight(SMALL_FONT_ID) + ui::px(4);
  } else {
    chrome::pill(renderer, add, UI_10_FONT_ID, tr(STR_CAM_ADD), true);
  }
  // A capsule recording on this page adds to this capsule.
  renderer.drawText(SMALL_FONT_ID, kSide, noteY,
                    bobo::input::caps().aiKey ? tr(STR_CAPSULE_APPEND_HINT) : tr(STR_CAPSULE_APPEND_HINT_NO_KEY));
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
