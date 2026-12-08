#include "FontDetailActivity.h"

#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <Logging.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <utility>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "SdCardFontSystem.h"
#include "activities/util/ConfirmationActivity.h"
#include "components/UITheme.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include "fonts/FontDownloadTask.h"
#include "fonts/SystemFont.h"
#include <bobo/time.h>
namespace fui = freeink::ui;

namespace {
constexpr uint32_t kPaintIntervalMs = 1000;
// A background style download gets this long to stop before this one gives up.
constexpr uint32_t kStartWaitMs = 20000;

std::string mb(const uint32_t bytes) {
  char buf[16];
  snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
  return buf;
}
}  // namespace

FontDetailActivity::FontDetailActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, FontDetailInfo info,
                                       FontDetailOutcome* outcome)
    : UiListActivity("FontDetail", renderer, mappedInput),
      info_(std::move(info)),
      outcome_(outcome),
      installer_(sdFontSystem.registry()) {}

void FontDetailActivity::onEnter() {
  UiListActivity::onEnter();
  rebuildInfo();
  rebuildActions();
  loadPreview();
  requestUpdate();
}

void FontDetailActivity::onExit() {
  // Leaving mid-transfer (a gesture) stops it; the installed copy stays as it was.
  if (ticket_) fontdl::cancel(ticket_);
  ticket_ = 0;
  unloadPreview();
  UiListActivity::onExit();
}

bool FontDetailActivity::isActiveFont() const { return info_.family == SETTINGS.sdFontFamilyName; }

const char* FontDetailActivity::headerTitle() const {
  return info_.displayName.empty() ? info_.family.c_str() : info_.displayName.c_str();
}

void FontDetailActivity::loadPreview() {
  if (!info_.installed) return;
#if CROSSPOINT_VECTOR_FONTS
  RenderLock lock;  // the render task may be drawing with the previous preview face
  // The reading size (capped so three lines fit the sample box).
  const uint8_t pt = std::min<uint8_t>(SETTINGS.fontPointSize, ui::pick(16, 20));
  previewFontId_ = sdFontSystem.loadPreview(info_.family.c_str(), pt, renderer);
#endif
}

void FontDetailActivity::unloadPreview() {
#if CROSSPOINT_VECTOR_FONTS
  if (previewFontId_ == 0) return;
  RenderLock lock;
  sdFontSystem.unloadPreview(renderer);
  previewFontId_ = 0;
#endif
}

void FontDetailActivity::rebuildActions() {
  actionCount_ = 0;
  if (!info_.installed) {
    actions_[actionCount_++] = Action::DownloadUse;
  } else {
    if (!isActiveFont()) actions_[actionCount_++] = Action::Use;
    if (info_.hasUpdate) actions_[actionCount_++] = Action::Update;
    // The system font stays: without it the device asks for it again.
    if (!info_.system) actions_[actionCount_++] = Action::Delete;
  }
  rowItems_.assign(static_cast<size_t>(actionCount_), fui::ListItem{});
  for (int i = 0; i < actionCount_; ++i) {
    auto& item = rowItems_[static_cast<size_t>(i)];
    switch (actions_[i]) {
      case Action::DownloadUse:
        item.label = failure_ != Failure::None ? tr(STR_RETRY) : tr(STR_FONT3_DOWNLOAD_USE);
        break;
      case Action::Use:
        item.label = tr(STR_FONT3_USE);
        break;
      case Action::Update:
        item.label = tr(STR_FONT3_UPDATE);
        break;
      case Action::Delete:
        item.label = tr(STR_FONT3_DELETE);
        break;
    }
    item.actionValue = static_cast<int16_t>(i);
  }
  if (nav.selected >= actionCount_) nav.selected = 0;
}

void FontDetailActivity::rebuildInfo() {
  infoText_.clear();
  if (failure_ != Failure::None && failure_ != Failure::Cancelled) {
    char buf[128];
    infoText_.append(tr(STR_FONT3_FAILED)).append(": ");
    infoText_.append(FontDownloadJob::failureText(failure_, buf, sizeof(buf), info_.totalSize));
    infoText_.append("\n");
  }
  if (info_.system) infoText_.append(tr(STR_FONT3_SYSTEM)).append(" · ");
  if (!info_.description.empty()) infoText_.append(info_.description);
  if (info_.system || !info_.description.empty()) infoText_.append("\n");
  if (!info_.license.empty()) infoText_.append(tr(STR_FONT3_LICENSE)).append("  ").append(info_.license).append("\n");
  char files[64];
  snprintf(files, sizeof(files), tr(STR_FONT3_FILES_FMT), static_cast<int>(info_.files.size()),
           mb(info_.totalSize).c_str());
  infoText_.append(tr(STR_FONT3_FILES)).append("  ").append(files).append("\n");
  infoText_.append(tr(STR_FONT3_COVERAGE))
      .append("  ")
      .append(info_.cjk ? tr(STR_FONT3_COVERAGE_CJK) : tr(STR_FONT3_COVERAGE_LATIN));
  if (info_.hanziKnown && info_.hanzi > 0) {
    // "6,763 个汉字 · GB2312 100% · 通用规范 97.3%"
    char line[96];
    snprintf(line, sizeof(line), tr(STR_FONT3_HANZI_FMT), static_cast<unsigned>(info_.hanzi),
             static_cast<unsigned>(info_.gb2312Permille / 10), static_cast<unsigned>(info_.gb2312Permille % 10),
             static_cast<unsigned>(info_.tongyongPermille / 10), static_cast<unsigned>(info_.tongyongPermille % 10));
    infoText_.append("\n").append(line);
  }
}

void FontDetailActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));
  screen.insetContent(fui::Insets{0, static_cast<int16_t>(metrics.contentSidePadding), 0,
                                  static_cast<int16_t>(metrics.contentSidePadding)});

  const auto style = screen.theme().smallText;
  const int16_t lh = screen.target().lineHeight(style.font);
  fui::TextAreaProps info;
  info.text = infoText_.c_str();
  info.style = style;
  info.showCaret = false;
  // Failure + description (up to two lines) + license + files + coverage (two).
  screen.textArea(info, static_cast<int16_t>(lh * 8));

  // Sample box: drawn with the font itself in drawFooter() (after the app
  // paints), so here it only reserves and frames the band.
  const int16_t sampleH = static_cast<int16_t>(ui::pick(110, 140));
  sampleRect_ = screen.takeTop(sampleH, static_cast<int16_t>(metrics.verticalSpacing));
  screen.target().stroke(sampleRect_, fui::Paint::solid(fui::Color::Black), 1, 6);

  fui::ListProps props;
  props.items = rowItems_.data();
  props.count = static_cast<uint16_t>(rowItems_.size());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  syncListViewport(screen, props);
  screen.list(props);
}

void FontDetailActivity::drawFooter() {
  const int pad = ui::pick(10, 12);
  const int x = sampleRect_.x + pad;
  const int width = sampleRect_.width - 2 * pad;
  if (previewFontId_ != 0) {
    const int lineH = renderer.getLineHeight(previewFontId_);
    const int lines = std::max(1, (sampleRect_.height - pad) / std::max(1, lineH));
    const auto wrapped = renderer.wrappedText(previewFontId_, tr(STR_FONT3_SAMPLE), width, lines);
    int y = sampleRect_.y + pad / 2;
    for (const auto& line : wrapped) {
      renderer.drawText(previewFontId_, x, y, line.c_str(), true);
      y += lineH;
    }
  } else {
    const int y = sampleRect_.y + (sampleRect_.height - renderer.getLineHeight(UI_10_FONT_ID)) / 2;
    renderer.drawText(UI_10_FONT_ID, x, y, tr(STR_FONT3_SAMPLE_PENDING), true);
  }
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_SELECT), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

void FontDetailActivity::activateIndex(const int index) {
  if (index < 0 || index >= actionCount_) return;
  app.clearTapFlash();
  runAction(actions_[index]);
}

void FontDetailActivity::runAction(const Action action) {
  switch (action) {
    case Action::DownloadUse:
      download(/*useAfter=*/true);
      break;
    case Action::Update:
      download(/*useAfter=*/false);
      break;
    case Action::Use:
      useFont();
      break;
    case Action::Delete: {
      startActivityForResult(
          std::make_unique<ConfirmationActivity>(renderer, mappedInput, tr(STR_FONT3_DELETE_ASK), headerTitle()),
          [this](const ActivityResult& result) {
            if (!result.isCancelled) deleteFont();
            requestUpdate();
          });
      break;
    }
  }
}

void FontDetailActivity::useFont() {
  snprintf(SETTINGS.sdFontFamilyName, sizeof(SETTINGS.sdFontFamilyName), "%s", info_.family.c_str());
  SETTINGS.saveToFile();
  if (outcome_) outcome_->selected = true;
  finish();  // back to the library, which leaves to its caller
}

void FontDetailActivity::deleteFont() {
  unloadPreview();
  {
    RenderLock lock;  // the reader/Latin faces may stream these files
    sdFontSystem.releaseFamily(info_.family.c_str(), renderer);
  }
  if (installer_.deleteFamily(info_.family.c_str()) != FontInstaller::Error::OK) {
    failure_ = Failure::SdCard;
  } else {
    failure_ = Failure::None;
    info_.installed = false;
    info_.hasUpdate = false;
    if (outcome_) outcome_->changed = true;
  }
  installer_.refreshRegistry();
  {
    RenderLock lock(*this);
    rebuildInfo();
    rebuildActions();
  }
}

bool FontDetailActivity::handleCustomInput() {
  if (startPending_) {
    startPending_ = false;
    startTransfer();
    return true;
  }
  if (ticket_ == 0) return false;
  pollTransfer();
  return true;
}

void FontDetailActivity::pollTransfer() {
  const fontdl::Status status = fontdl::status(ticket_);
  if (status.phase == fontdl::Phase::Done) {
    Failure failure = Failure::None;
    if (fontdl::collect(ticket_, failure)) finishDownload(failure);
    return;
  }
  if (status.phase == fontdl::Phase::Idle) {
    finishDownload(Failure::Cancelled);  // cancelled, and already ended by fontdl::tick()
    return;
  }
  if (status.phase == fontdl::Phase::Committing && !installing_) {
    {
      RenderLock lock(*this);
      installing_ = true;
    }
    requestUpdate();
    return;
  }
  bytesDone_ = status.done;
  int x = 0;
  int y = 0;
  const bool tapped = mappedInput.wasScreenTapped(x, y);
  bool repaint = false;
  if (cancelPrompt_) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Confirm) ||
        (tapped && stopRect_.contains(static_cast<int16_t>(x), static_cast<int16_t>(y)))) {
      fontdl::cancel(ticket_);
    } else if (mappedInput.wasPressed(MappedInputManager::Button::Back) ||
               (tapped && keepRect_.contains(static_cast<int16_t>(x), static_cast<int16_t>(y)))) {
      cancelPrompt_ = false;
      repaint = true;
    }
  } else if (!installing_ && (mappedInput.wasPressed(MappedInputManager::Button::Back) || tapped)) {
    cancelPrompt_ = true;
    repaint = true;
  }
  const uint32_t now = bobo::time::millis();
  if (repaint || now - lastPaintMs_ >= kPaintIntervalMs) {
    lastPaintMs_ = now;
    requestUpdate(true);
  }
}

void FontDetailActivity::download(const bool useAfter) {
  if (info_.files.empty() || ticket_ != 0) return;
  {
    RenderLock lock(*this);
    downloading_ = true;
    installing_ = false;
    cancelPrompt_ = false;
    useAfter_ = useAfter;
    bytesDone_ = 0;
    failure_ = Failure::None;
    startMs_ = bobo::time::millis();
    lastPaintMs_ = startMs_;
  }
  requestUpdateAndWait();
  unloadPreview();  // its handle would block an update's swap
  {
    // The worker leaves the SD font caches alone: free them here for the TLS sessions.
    RenderLock lock(*this);
    if (auto* fcm = renderer.getFontCacheManager()) fcm->releaseSdFontCaches();
  }
  startDeadlineMs_ = bobo::time::millis() + kStartWaitMs;
  startTransfer();
}

void FontDetailActivity::startTransfer() {
  ticket_ = fontdl::start(renderer, info_, FontDownloadJob::Mode::Replace);
  if (ticket_ != 0) return;
  // A background style download is stopping first.
  if (fontdl::busy() && static_cast<int32_t>(bobo::time::millis() - startDeadlineMs_) < 0) {
    startPending_ = true;
    return;
  }
  finishDownload(Failure::Memory);
}

void FontDetailActivity::finishDownload(const Failure failure) {
  ticket_ = 0;
  if (failure == Failure::None) {
    info_.installed = true;
    info_.hasUpdate = false;
    if (outcome_) outcome_->changed = true;
    if (info_.system || sysfont::isEditionFamily(info_.family)) {
      sysfont::noteInstalled(info_);
      fontdl::kick();
    }
  }
  {
    RenderLock lock(*this);
    downloading_ = false;
    installing_ = false;
    cancelPrompt_ = false;
    failure_ = failure;
    rebuildInfo();
    rebuildActions();
  }
  if (failure == Failure::None && useAfter_) {
    useFont();
    return;
  }
  loadPreview();
  requestUpdate();
}

void FontDetailActivity::render(RenderLock&& lock) {
  if (downloading_) {
    renderTransfer();
    return;
  }
  UiListActivity::render(std::move(lock));
}

void FontDetailActivity::renderTransfer() {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int pageWidth = renderer.getScreenWidth();
  const int pageHeight = renderer.getScreenHeight();
  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, headerTitle());

  const int lineH = renderer.getLineHeight(UI_10_FONT_ID);
  const int centerY = (pageHeight - lineH) / 2;
  const int side = metrics.contentSidePadding;
  if (installing_) {
    renderer.drawCenteredText(UI_10_FONT_ID, centerY, tr(STR_FONT3_INSTALLING));
    renderer.displayBuffer();
    return;
  }

  const uint32_t done = bytesDone_;
  const uint32_t total = std::max<uint32_t>(info_.totalSize, done);
  const uint32_t elapsed = bobo::time::millis() - startMs_;
  const double rate = elapsed > 500 ? static_cast<double>(done) * 1000.0 / elapsed : 0.0;  // bytes/s
  char line[96];
  if (rate > 0) {
    const unsigned left = static_cast<unsigned>((total - done) / rate + 0.5);
    snprintf(line, sizeof(line), "%s / %s · %.2f MB/s · %s %u:%02u", mb(done).c_str(), mb(total).c_str(),
             rate / (1024.0 * 1024.0), tr(STR_FONT3_REMAINING), left / 60, left % 60);
  } else {
    snprintf(line, sizeof(line), "%s / %s", mb(done).c_str(), mb(total).c_str());
  }
  renderer.drawCenteredText(UI_10_FONT_ID, centerY - lineH - metrics.verticalSpacing, tr(STR_DOWNLOADING));
  GUI.drawProgressBar(renderer, Rect{side, centerY, pageWidth - side * 2, metrics.progressBarHeight},
                      total ? static_cast<size_t>(static_cast<uint64_t>(done) * 100 / total) : 0, 100);
  renderer.drawCenteredText(UI_10_FONT_ID, centerY + metrics.progressBarHeight + metrics.verticalSpacing, line);

  if (cancelPrompt_) {
    // Two touch targets under the question; Confirm = cancel, Back = keep going.
    const int promptY = centerY + metrics.progressBarHeight + metrics.verticalSpacing * 3 + lineH;
    renderer.drawCenteredText(UI_10_FONT_ID, promptY, tr(STR_FONT3_CANCEL_ASK), true, EpdFontFamily::BOLD);
    const int btnH = ui::pick(44, 56);
    const int btnW = (pageWidth - side * 3) / 2;
    const int btnY = promptY + lineH + metrics.verticalSpacing;
    keepRect_ = fui::Rect{static_cast<int16_t>(side), static_cast<int16_t>(btnY), static_cast<int16_t>(btnW),
                          static_cast<int16_t>(btnH)};
    stopRect_ = fui::Rect{static_cast<int16_t>(side * 2 + btnW), static_cast<int16_t>(btnY),
                          static_cast<int16_t>(btnW), static_cast<int16_t>(btnH)};
    renderer.drawRect(keepRect_.x, keepRect_.y, keepRect_.width, keepRect_.height, true);
    renderer.fillRect(stopRect_.x, stopRect_.y, stopRect_.width, stopRect_.height, true);
    const int textY = btnY + (btnH - lineH) / 2;
    const char* keep = tr(STR_FONT3_CANCEL_KEEP);
    const char* stop = tr(STR_FONT3_CANCEL_STOP);
    renderer.drawText(UI_10_FONT_ID, keepRect_.x + (btnW - renderer.getTextWidth(UI_10_FONT_ID, keep)) / 2, textY,
                      keep, true);
    renderer.drawText(UI_10_FONT_ID, stopRect_.x + (btnW - renderer.getTextWidth(UI_10_FONT_ID, stop)) / 2, textY,
                      stop, false);
    const auto labels = mappedInput.mapLabels(tr(STR_FONT3_CANCEL_KEEP), tr(STR_FONT3_CANCEL_STOP), "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  } else {
    const auto labels = mappedInput.mapLabels(tr(STR_CANCEL), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }
  renderer.displayBuffer();
}
