#include "SystemFontActivity.h"

#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <SdPaths.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <utility>

#include "MappedInputManager.h"
#include "activities/ActivityManager.h"
#include "activities/network/CrossPointWebServerActivity.h"
#include "activities/network/WifiSelectionActivity.h"
#include "components/UITheme.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include "fonts/FontDownloadTask.h"
#include "fonts/FontSource.h"
#include <bobo/time.h>
namespace fui = freeink::ui;
using Failure = FontDownloadJob::Failure;

namespace {
constexpr unsigned long kDevSkipHoldMs = 8000;
constexpr uint32_t kPaintIntervalMs = 1000;
// A background style download gets this long to stop before the foreground one gives up.
constexpr uint32_t kStartWaitMs = 20000;

// An edition's entry with its required files only (the Regular): the forced download.
FontCatalogEntry requiredOnly(const FontCatalogEntry& entry) {
  FontCatalogEntry out = entry;
  out.files.clear();
  out.totalSize = 0;
  for (const auto& file : entry.files) {
    if (!sysfont::requiredFile(file.name)) continue;
    out.files.push_back(file);
    out.totalSize += file.size;
  }
  if (out.files.empty()) out = entry;  // a manifest without a regular file: all of it
  return out;
}

uint32_t requiredSize(const sysfont::Edition edition) {
  sysfont::Spec spec;
  return sysfont::loadEdition(edition, spec) ? sysfont::requiredBytes(spec) : 0;
}

// "Faster: the website's flash page imports it over USB", with the page's address (no scheme).
void appendUsbHint(std::string& text) {
  const auto url = cloudlinks::endpoint("/flash");
  if (url.empty()) return;
  char line[256];
  snprintf(line, sizeof(line), tr(STR_SYSFONT_USB_HINT), url.c_str() + strlen("https://"));
  text.append("\n").append(line);
}
}  // namespace

SystemFontActivity::SystemFontActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const Mode mode,
                                       const bool wantFull)
    : UiListActivity("SystemFont", renderer, mappedInput), mode_(mode), wantFull_(wantFull) {}

void SystemFontActivity::onEnter() {
  UiListActivity::onEnter();
  installs_ = sysfont::installCount();
  show(Screen::Need);
  checkPending_ = true;  // the check blocks: run it from the loop, after the first paint
  requestUpdate();
}

void SystemFontActivity::onExit() {
  // Leaving mid-download (a gesture in setup) stops it; the staging folder is dropped.
  if (ticket_) fontdl::cancel(ticket_);
  ticket_ = 0;
  wifi_.release();
  UiListActivity::onExit();
}

const char* SystemFontActivity::headerTitle() const { return tr(STR_SYSFONT_TITLE); }

void SystemFontActivity::show(const Screen screen) {
  {
    RenderLock lock(*this);
    screen_ = screen;
    rebuild();
  }
  requestUpdate();
}

// Caller holds the RenderLock.
void SystemFontActivity::rebuild() {
  const std::string name = sysfont::displayName();
  char buf[512];
  infoText_.clear();
  actionCount_ = 0;
  switch (screen_) {
    case Screen::Need: {
      infoText_.append(tr(STR_SYSFONT_NEED_TITLE)).append("\n");
      if (corrupt_) infoText_.append(tr(STR_SYSFONT_CORRUPT)).append("\n");
      if (!fontsource::enabled()) {
        infoText_.append(name);
        actions_[actionCount_++] = Action::Offline;
        actions_[actionCount_++] = Action::Recheck;
        break;
      }
      snprintf(buf, sizeof(buf), tr(STR_SYSFONT_NEED_BODY), name.c_str());
      infoText_.append(buf);
      appendUsbHint(infoText_);
      // What the download fetches: 标准版's regular file (sysfont::requiredFile); Bold follows.
      if (const uint32_t size = requiredSize(sysfont::Edition::Standard)) {
        infoText_.append("\n").append(tr(STR_SYSFONT_STD_NAME)).append(" · ");
        snprintf(buf, sizeof(buf), tr(STR_SYSFONT_STD_DESC), sysfont::sizeText(size).c_str());
        infoText_.append(buf);
        if (wantFull_) {
          infoText_.append("\n").append(tr(STR_SYSFONT_FULL_NAME)).append(" · ");
          snprintf(buf, sizeof(buf), tr(STR_SYSFONT_FULL_DESC),
                   sysfont::sizeText(requiredSize(sysfont::Edition::Full)).c_str());
          infoText_.append(buf);
        }
        infoText_.append("\n").append(tr(STR_SYSFONT_BOLD_LATER));
      }
      actions_[actionCount_++] = Action::Download;
      actions_[actionCount_++] = Action::Offline;
      actions_[actionCount_++] = Action::Recheck;
      break;
    }
    case Screen::NoCard:
      infoText_.append(tr(STR_SYSFONT_NO_CARD_TITLE)).append("\n").append(tr(STR_SYSFONT_NO_CARD_BODY));
      actions_[actionCount_++] = Action::Recheck;
      break;
    case Screen::Offline: {
      // The visible root: a PC shows it without hidden files.
      const std::string folder = std::string(sdpaths::kFontsVisible) + "/" + sysfont::family() + "/";
      const auto page = cloudlinks::endpoint("/fonts");
      infoText_.append(tr(STR_SYSFONT_OFFLINE)).append("\n");
      if (page.empty()) {
        infoText_.append("SD: ").append(folder);
      } else {
        snprintf(buf, sizeof(buf), tr(STR_SYSFONT_OFFLINE_BODY), page.c_str(), folder.c_str());
        infoText_.append(buf);
      }
      appendUsbHint(infoText_);
      actions_[actionCount_++] = Action::OpenWeb;
      actions_[actionCount_++] = Action::Recheck;
      break;
    }
    case Screen::Failed:
      infoText_.append(tr(STR_FONT3_FAILED)).append(": ").append(error_);
      if (optionalFailed_) {
        // 标准版 is in place: setup goes on without 完整版.
        infoText_.append("\n").append(tr(STR_SYSFONT_FULL_SKIPPED));
        actions_[actionCount_++] = Action::Download;
        actions_[actionCount_++] = Action::Continue;
        break;
      }
      actions_[actionCount_++] = Action::Download;
      actions_[actionCount_++] = Action::Offline;
      actions_[actionCount_++] = Action::Recheck;
      break;
    case Screen::NotPublished:
      infoText_.append(tr(STR_SYSFONT_NOT_PUBLISHED));
      actions_[actionCount_++] = Action::Continue;
      break;
    case Screen::Ready:
      infoText_.append(tr(STR_SYSFONT_READY)).append("\n").append(name);
      actions_[actionCount_++] = Action::Continue;
      break;
  }
  rowItems_.assign(static_cast<size_t>(actionCount_), fui::ListItem{});
  for (int i = 0; i < actionCount_; ++i) {
    auto& item = rowItems_[static_cast<size_t>(i)];
    switch (actions_[i]) {
      case Action::Download:
        item.label = screen_ == Screen::Failed ? tr(STR_RETRY) : tr(STR_SYSFONT_DOWNLOAD);
        break;
      case Action::Offline:
        item.label = tr(STR_SYSFONT_OFFLINE);
        break;
      case Action::Recheck:
        item.label = tr(STR_SYSFONT_RECHECK);
        break;
      case Action::OpenWeb:
        item.label = tr(STR_SYSFONT_OPEN_WEB);
        break;
      case Action::Continue:
        item.label = tr(STR_GUIDE_NEXT);
        break;
    }
    item.actionValue = static_cast<int16_t>(i);
  }
  nav.selected = 0;
}

void SystemFontActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));
  screen.insetContent(fui::Insets{0, static_cast<int16_t>(metrics.contentSidePadding), 0,
                                  static_cast<int16_t>(metrics.contentSidePadding)});
  const auto style = screen.theme().bodyText;
  const int16_t lh = screen.target().lineHeight(style.font);
  fui::TextAreaProps info;
  info.text = infoText_.c_str();
  info.style = style;
  info.showCaret = false;
  screen.textArea(info, static_cast<int16_t>(lh * 11));

  fui::ListProps props;
  props.items = rowItems_.data();
  props.count = static_cast<uint16_t>(rowItems_.size());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  syncListViewport(screen, props);
  screen.list(props);
}

void SystemFontActivity::drawFooter() {
  // The gate has no Back, except out of the offline instructions.
  const bool back = mode_ == Mode::Onboarding || screen_ == Screen::Offline;
  const auto labels = mappedInput.mapLabels(back ? tr(STR_BACK) : "", tr(STR_SELECT), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

bool SystemFontActivity::handleCustomInput() {
  // A download in flight: the worker task has it; this loop only shows it and listens for Back.
  if (ticket_ != 0) {
    pollJob();
    return true;
  }
  if (mappedInput.wasLongPressed(MappedInputManager::Button::Back, kDevSkipHoldMs)) {
    sysfont::devSkip();
    leave();
    return true;
  }
  if (startJobPending_) {
    startJobPending_ = false;
    startNextJob();
    return true;
  }
  if (checkPending_) {
    checkPending_ = false;
    const bool deep = deepPending_;
    deepPending_ = false;
    evaluate(deep);
    return true;
  }
  if (downloadPending_) {
    downloadPending_ = false;
    fetchAndInstall();
    return true;
  }
  // Installed meanwhile from elsewhere (the website over USB, debug/FontUsb): check again,
  // and move on once the font is there.
  if (sysfont::installCount() != installs_) {
    installs_ = sysfont::installCount();
    checkPending_ = true;
    return true;
  }
  return false;
}

void SystemFontActivity::onBackButton() {
  if (screen_ == Screen::Offline) {
    show(Screen::Need);
    return;
  }
  if (mode_ == Mode::Onboarding) finish();
}

void SystemFontActivity::activateIndex(const int index) {
  if (index < 0 || index >= actionCount_ || busy_ != Busy::None || ticket_ != 0) return;
  app.clearTapFlash();
  switch (actions_[index]) {
    case Action::Download:
      startDownload();
      break;
    case Action::Offline:
      show(Screen::Offline);
      break;
    case Action::Recheck:
      checkPending_ = true;
      deepPending_ = true;  // the user asked: hash the files too
      break;
    case Action::OpenWeb:
      openWeb();
      break;
    case Action::Continue:
      if (screen_ == Screen::Failed && optionalFailed_) {
        finishInstall();
      } else {
        leave();
      }
      break;
  }
}

void SystemFontActivity::leave() {
  if (mode_ == Mode::Gate) {
    activityManager.goHome();
  } else {
    finish();
  }
}

// Hashing a PC copy still runs on this loop (seconds per file): keep the keys and the
// progress alive meanwhile.
void SystemFontActivity::pump(const uint32_t done, const uint32_t total) {
  done_ = done;
  total_ = total;
  mappedInput.update(true);
  const uint32_t now = bobo::time::millis();
  if (now - lastPaintMs_ >= kPaintIntervalMs) {
    lastPaintMs_ = now;
    requestUpdate(true);
  }
}

void SystemFontActivity::evaluate(const bool deep) {
  {
    RenderLock lock(*this);
    busy_ = Busy::Checking;
    done_ = total_ = 0;
  }
  requestUpdateAndWait();
  const auto progress = [this](const uint32_t done, const uint32_t total) { pump(done, total); };
  sysfont::State state = sysfont::check(deep, progress);
  // Files copied from a PC carry no receipt: hash them now.
  if (state == sysfont::State::Unverified) state = sysfont::check(true, progress);
  {
    RenderLock lock(*this);
    busy_ = Busy::None;
    corrupt_ = state == sysfont::State::Corrupt;
  }
  LOG_INF("SYSFONT", "Check (%s): state %d", deep ? "deep" : "quick", static_cast<int>(state));
  // Without a card nothing can be installed, whatever is known about the font.
  if (!bobo::storage::ready() && state != sysfont::State::Ok) {
    show(Screen::NoCard);
    return;
  }
  switch (state) {
    case sysfont::State::Ok:
      // Setup with 完整版 ticked still fetches it (标准版 alone satisfies the check).
      if (mode_ == Mode::Onboarding && wantFull_ && fontsource::enabled() &&
          sysfont::checkEdition(sysfont::Edition::Full, false) != sysfont::State::Ok) {
        show(Screen::Need);
        return;
      }
      fontdl::kick();
      leave();
      return;
    case sysfont::State::NotRequired:
      // Nothing known to check against (no manifest seen yet, nothing pinned):
      // onboarding is done when the font's folder holds one, else it asks the cloud.
      if (sysfont::stepSatisfied()) {
        leave();
        return;
      }
      show(Screen::Need);
      return;
    case sysfont::State::NoCard:
      show(Screen::NoCard);
      return;
    case sysfont::State::Unverified:
    case sysfont::State::Missing:
    case sysfont::State::Corrupt:
      show(Screen::Need);
      return;
  }
}

void SystemFontActivity::startDownload() {
  if (!bobo::storage::ready()) {
    show(Screen::NoCard);
    return;
  }
  if (bobo::net::online()) {
    downloadPending_ = true;
    return;
  }
  startActivityForResult(makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput),
                         [this](const ActivityResult& result) {
                           if (!result.isCancelled && bobo::net::online()) downloadPending_ = true;
                           requestUpdate();
                         });
}

void SystemFontActivity::fetchAndInstall() {
  wifi_.hold();
  {
    RenderLock lock(*this);
    busy_ = Busy::Loading;
  }
  requestUpdateAndWait();

  // The manifest is small: fetched on this loop, as before. The fonts are not (below).
  FontCatalogEntry standard;
  FontCatalogEntry full;
  bool fullListed = false;
  {
    FontCatalog catalog;
    std::string error;
    if (!catalog.load(renderer, error)) {
      wifi_.release();
      {
        RenderLock lock(*this);
        busy_ = Busy::None;
        error_ = error;
        optionalFailed_ = false;
      }
      show(Screen::Failed);
      return;
    }
    const FontCatalogEntry* system = catalog.systemEntry();
    if (!system) {
      wifi_.release();
      sysfont::noteNotPublished();
      {
        RenderLock lock(*this);
        busy_ = Busy::None;
      }
      show(Screen::NotPublished);
      return;
    }
    // Both editions become the specs the boot check and the background styles use.
    sysfont::rememberCatalog(catalog);
    standard = requiredOnly(*system);
    if (const FontCatalogEntry* entry = sysfont::fullEntry(catalog)) {
      full = requiredOnly(*entry);
      fullListed = true;
    }
  }

  // The card may hold an edition already (an earlier install, a PC copy).
  {
    RenderLock lock(*this);
    busy_ = Busy::Checking;
  }
  const auto progress = [this](const uint32_t done, const uint32_t total) { pump(done, total); };
  const auto ready = [&](const sysfont::Edition edition) {
    sysfont::State state = sysfont::checkEdition(edition, false);
    if (state == sysfont::State::Unverified) state = sysfont::checkEdition(edition, true, progress);
    return state == sysfont::State::Ok;
  };
  const bool standardOk = ready(sysfont::Edition::Standard);
  const bool fullOk = fullListed && ready(sysfont::Edition::Full);

  jobs_.clear();
  jobIndex_ = 0;
  // 完整版 on the card satisfies the requirement: 标准版 is not fetched on top of it.
  if (!standardOk && !fullOk) jobs_.push_back(Job{standard, false});
  if (wantFull_ && fullListed && !fullOk) jobs_.push_back(Job{full, true});
  {
    RenderLock lock(*this);
    busy_ = Busy::None;
  }
  if (jobs_.empty()) {
    sysfont::noteInstalled(standardOk || !fullOk ? standard : full);
    installs_ = sysfont::installCount();
    finishInstall();
    return;
  }
  startDeadlineMs_ = bobo::time::millis() + kStartWaitMs;
  startJobPending_ = true;
}

void SystemFontActivity::startNextJob() {
  const Job& job = jobs_[jobIndex_];
  {
    // The worker leaves the SD font caches alone: free them here for the TLS sessions.
    RenderLock lock(*this);
    if (auto* fcm = renderer.getFontCacheManager()) fcm->releaseSdFontCaches();
  }
  ticket_ = fontdl::start(renderer, job.entry, FontDownloadJob::Mode::Replace);
  if (ticket_ == 0) {
    // A background style download is stopping first.
    if (fontdl::busy() && static_cast<int32_t>(bobo::time::millis() - startDeadlineMs_) < 0) {
      startJobPending_ = true;
      return;
    }
    char buf[128];
    error_ = FontDownloadJob::failureText(Failure::Memory, buf, sizeof(buf), job.entry.totalSize);
    optionalFailed_ = job.full && sysfont::cachedState() == sysfont::State::Ok;
    wifi_.release();
    show(Screen::Failed);
    return;
  }
  {
    RenderLock lock(*this);
    busy_ = Busy::Downloading;
    done_ = 0;
    total_ = job.entry.totalSize;
    lastPaintMs_ = bobo::time::millis();
  }
  requestUpdate();
}

void SystemFontActivity::pollJob() {
  const fontdl::Status status = fontdl::status(ticket_);
  if (status.phase == fontdl::Phase::Downloading && mappedInput.wasPressed(MappedInputManager::Button::Back)) {
    fontdl::cancel(ticket_);
  }
  if (status.phase == fontdl::Phase::Done) {
    Failure failure = Failure::None;
    if (fontdl::collect(ticket_, failure)) onJobDone(failure);
    return;
  }
  if (status.phase == fontdl::Phase::Idle) {
    onJobDone(Failure::Cancelled);  // cancelled, and already ended by fontdl::tick()
    return;
  }
  const Busy want = status.phase == fontdl::Phase::Committing ? Busy::Installing : Busy::Downloading;
  bool repaint = false;
  {
    RenderLock lock(*this);
    done_ = status.done;
    total_ = status.total;
    if (busy_ != want) {
      busy_ = want;
      repaint = true;
    }
  }
  const uint32_t now = bobo::time::millis();
  if (repaint || now - lastPaintMs_ >= kPaintIntervalMs) {
    lastPaintMs_ = now;
    requestUpdate(true);
  }
}

void SystemFontActivity::onJobDone(const Failure failure) {
  ticket_ = 0;
  const Job job = jobs_[jobIndex_];
  {
    RenderLock lock(*this);
    busy_ = Busy::None;
  }
  if (failure == Failure::None) {
    sysfont::noteInstalled(job.entry);
    installs_ = sysfont::installCount();
    if (++jobIndex_ < jobs_.size()) {
      startDeadlineMs_ = bobo::time::millis() + kStartWaitMs;
      startJobPending_ = true;
      return;
    }
    finishInstall();
    return;
  }
  const bool standardInPlace = sysfont::cachedState() == sysfont::State::Ok;
  if (failure == Failure::Cancelled) {
    // 完整版 is optional: stopping it moves on with 标准版.
    if (job.full && standardInPlace) {
      finishInstall();
      return;
    }
    wifi_.release();
    show(Screen::Need);
    return;
  }
  char buf[128];
  error_ = FontDownloadJob::failureText(failure, buf, sizeof(buf), job.entry.totalSize);
  optionalFailed_ = job.full && standardInPlace;
  wifi_.release();
  show(Screen::Failed);
}

void SystemFontActivity::finishInstall() {
  wifi_.release();
  jobs_.clear();
  // Bold (and the other styles) of the installed editions follow in the background.
  fontdl::kick();
  leave();
}

void SystemFontActivity::openWeb() {
  // 文件传输: its Fonts page takes the font file. Leaving it restarts the
  // device when it used the network; the boot check then runs again.
  startActivityForResult(makeUniqueNoThrow<CrossPointWebServerActivity>(renderer, mappedInput),
                         [this](const ActivityResult&) {
                           checkPending_ = true;
                           deepPending_ = false;
                           requestUpdate();
                         });
}

void SystemFontActivity::render(RenderLock&& lock) {
  if (busy_ != Busy::None) {
    renderBusy();
    return;
  }
  UiListActivity::render(std::move(lock));
}

void SystemFontActivity::renderBusy() {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int pageWidth = renderer.getScreenWidth();
  const int pageHeight = renderer.getScreenHeight();
  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, headerTitle());
  const int lineH = renderer.getLineHeight(UI_10_FONT_ID);
  const int centerY = (pageHeight - lineH) / 2;
  const int side = metrics.contentSidePadding;
  char title[96] = "";
  switch (busy_) {
    case Busy::Checking:
      snprintf(title, sizeof(title), "%s", tr(STR_SYSFONT_CHECKING));
      break;
    case Busy::Loading:
      snprintf(title, sizeof(title), "%s", tr(STR_LOADING_FONT_LIST));
      break;
    case Busy::Downloading:
      if (jobIndex_ < jobs_.size()) {
        const char* edition = jobs_[jobIndex_].full ? tr(STR_SYSFONT_FULL_NAME) : tr(STR_SYSFONT_STD_NAME);
        snprintf(title, sizeof(title), tr(STR_SYSFONT_DOWNLOADING_FMT), edition, static_cast<int>(jobIndex_ + 1),
                 static_cast<int>(jobs_.size()));
      } else {
        snprintf(title, sizeof(title), "%s", tr(STR_DOWNLOADING));
      }
      break;
    case Busy::Installing:
      snprintf(title, sizeof(title), "%s", tr(STR_FONT3_INSTALLING));
      break;
    case Busy::None:
      break;
  }
  renderer.drawCenteredText(UI_10_FONT_ID, centerY - lineH - metrics.verticalSpacing, title);
  if ((busy_ == Busy::Checking || busy_ == Busy::Downloading) && total_ > 0) {
    const uint32_t done = std::min(done_, total_);
    GUI.drawProgressBar(renderer, Rect{side, centerY, pageWidth - side * 2, metrics.progressBarHeight},
                        static_cast<size_t>(static_cast<uint64_t>(done) * 100 / total_), 100);
    char line[48];
    snprintf(line, sizeof(line), "%s / %s", sysfont::sizeText(done).c_str(), sysfont::sizeText(total_).c_str());
    renderer.drawCenteredText(UI_10_FONT_ID, centerY + metrics.progressBarHeight + metrics.verticalSpacing, line);
  }
  if (busy_ == Busy::Downloading) {
    const auto labels = mappedInput.mapLabels(tr(STR_CANCEL), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }
  renderer.displayBuffer();
}

void SystemFontActivity::openGate(GfxRenderer& renderer, MappedInputManager& mappedInput) {
  auto gate = makeUniqueNoThrow<SystemFontActivity>(renderer, mappedInput, SystemFontActivity::Mode::Gate);
  if (!gate) {
    LOG_ERR("SYSFONT", "OOM: system font gate");
    return;
  }
  activityManager.replaceActivity(std::move(gate));
}
