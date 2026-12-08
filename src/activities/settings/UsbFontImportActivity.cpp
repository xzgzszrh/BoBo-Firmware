#include "UsbFontImportActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>
#include <bobo/time.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "fonts/SystemFont.h"

namespace {
constexpr uint32_t kPaintIntervalMs = 1000;

// Percent of the session when font.begin announced its size, else of the file being received.
int percentOf(const fontusb::Progress& p) {
  const uint64_t done = p.total ? p.done : p.fileDone;
  const uint64_t total = p.total ? p.total : p.fileSize;
  if (!total) return -1;
  return static_cast<int>(std::min<uint64_t>(100, done * 100 / total));
}
}  // namespace

void UsbFontImportActivity::onEnter() {
  Activity::onEnter();
  {
    RenderLock lock(*this);
    shown_ = fontusb::progress();
  }
  lastPaintMs_ = bobo::time::millis();
  requestUpdate();
}

void UsbFontImportActivity::onExit() {
  fontusb::cancel(session_);  // nothing when the session already ended
  Activity::onExit();
}

void UsbFontImportActivity::loop() {
  const fontusb::Progress now = fontusb::progress();
  if (now.session != session_) {
    finish();  // committed, aborted by the host, timed out or cancelled
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    fontusb::cancel(session_);
    finish();
    return;
  }
  const bool fileChanged = strcmp(now.file, shown_.file) != 0 || strcmp(now.family, shown_.family) != 0;
  const bool moved = percentOf(now) != percentOf(shown_);
  const uint32_t ms = bobo::time::millis();
  if (!fileChanged && !(moved && ms - lastPaintMs_ >= kPaintIntervalMs)) return;
  {
    RenderLock lock(*this);
    shown_ = now;
  }
  lastPaintMs_ = ms;
  requestUpdate();
}

void UsbFontImportActivity::render(RenderLock&&) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int width = renderer.getScreenWidth();
  const int height = renderer.getScreenHeight();
  const int side = metrics.contentSidePadding;
  const int textWidth = width - 2 * side;
  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, width, metrics.headerHeight}, tr(STR_FONTUSB_TITLE));

  const int lineH = renderer.getLineHeight(UI_10_FONT_ID);
  const int titleH = renderer.getLineHeight(UI_12_FONT_ID);
  const int centerY = (height - lineH) / 2;
  renderer.drawCenteredText(UI_12_FONT_ID, centerY - lineH - titleH - 3 * metrics.verticalSpacing,
                            renderer.truncatedText(UI_12_FONT_ID, shown_.family, textWidth).c_str(), true,
                            EpdFontFamily::BOLD);
  const char* file = shown_.file[0] ? shown_.file : tr(STR_FONTUSB_WAITING);
  renderer.drawCenteredText(UI_10_FONT_ID, centerY - lineH - metrics.verticalSpacing,
                            renderer.truncatedText(UI_10_FONT_ID, file, textWidth).c_str());
  const int percent = percentOf(shown_);
  if (percent >= 0) {
    GUI.drawProgressBar(renderer, Rect{side, centerY, textWidth, metrics.progressBarHeight},
                        static_cast<size_t>(percent), 100);
    const uint32_t done = shown_.total ? shown_.done : shown_.fileDone;
    const uint32_t total = shown_.total ? shown_.total : shown_.fileSize;
    char line[64];
    snprintf(line, sizeof(line), "%d%%  ·  %s / %s", percent, sysfont::sizeText(std::min(done, total)).c_str(),
             sysfont::sizeText(total).c_str());
    renderer.drawCenteredText(UI_10_FONT_ID, centerY + metrics.progressBarHeight + metrics.verticalSpacing, line);
  }
  renderer.drawCenteredText(
      SMALL_FONT_ID,
      height - metrics.buttonHintsHeight - renderer.getLineHeight(SMALL_FONT_ID) - 2 * metrics.verticalSpacing,
      renderer.truncatedText(SMALL_FONT_ID, tr(STR_FONTUSB_KEEP_CABLE), textWidth).c_str());
  const auto labels = mappedInput.mapLabels(tr(STR_CANCEL), "", "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer(firstFrame_ ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
  firstFrame_ = false;
}
