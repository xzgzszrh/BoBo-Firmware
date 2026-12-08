#include "BoBoAccountActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>
#include <bobo/net_wifi.h>

#include <algorithm>
#include <atomic>
#include <new>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include <bobo/net.h>
#include "activities/network/WifiSelectionActivity.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include "network/CloudLinks.h"
#include "util/QrUtils.h"
#include <bobo/os.h>
#include <bobo/time.h>
void BoBoAccountActivity::setState(const State next, const char* error) {
  {
    RenderLock lock(*this);
    state = next;
    if (error) errorMessage = error;
  }
  requestUpdate();
}

// One cloud call. The activity and the task each hold a reference, so Back
// can drop the activity's while the call is still running.
struct BoBoAccountJob {
  enum Kind : uint8_t { Refresh, SignIn, Poll, SignOut };
  Kind kind = Refresh;
  std::string deviceCode;  // Poll input
  std::atomic<bool> done{false};
  bool ok = false;
  bobocloud::Status status;
  bobocloud::DeviceCode code;
  bobocloud::PollResult pollResult = bobocloud::PollResult::Error;
  std::string name;
};

namespace {
void runJob(void* arg) {
  auto* holder = static_cast<std::shared_ptr<BoBoAccountJob>*>(arg);
  std::shared_ptr<BoBoAccountJob> j = std::move(*holder);
  delete holder;
  switch (j->kind) {
    case BoBoAccountJob::Refresh:
      j->ok = bobocloud::checkin("online");
      if (j->ok) j->status = bobocloud::status();
      break;
    case BoBoAccountJob::SignIn:
      j->ok = bobocloud::requestDeviceCode(j->code);
      break;
    case BoBoAccountJob::Poll:
      j->pollResult = bobocloud::pollDeviceCode(j->deviceCode, j->name);
      j->ok = true;
      break;
    case BoBoAccountJob::SignOut:
      j->ok = bobocloud::logout();
      break;
  }
  j->done.store(true);
  j.reset();
  bobo::os::task_exit();
}
}  // namespace

void BoBoAccountActivity::onEnter() {
  Activity::onEnter();
  if (bobo::net::online()) {
    onWifiSelectionComplete(true);
    return;
  }
  connectWifi();
}

void BoBoAccountActivity::connectWifi() {
  setState(WIFI_SELECTION);
  startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput),
                         [this](const ActivityResult& result) { onWifiSelectionComplete(!result.isCancelled); });
}

void BoBoAccountActivity::onExit() {
  // An unfinished call completes on its own task; nothing here waits for it.
  job.reset();
  Activity::onExit();
}

void BoBoAccountActivity::onWifiSelectionComplete(const bool success) {
  if (!success || !bobo::net::online()) {
    setState(FAILED, tr(STR_WIFI_CONN_FAILED));
    return;
  }
  refresh();
}

bool BoBoAccountActivity::startJob(const uint8_t kind) {
  auto next = std::make_shared<BoBoAccountJob>();
  next->kind = static_cast<BoBoAccountJob::Kind>(kind);
  next->deviceCode = code.deviceCode;
  auto* holder = new (std::nothrow) std::shared_ptr<BoBoAccountJob>(next);
  if (!holder || !bobo::os::spawn({"BoBoAccount", 12288, 1, bobo::os::Core::Background}, runJob, holder)) {
    delete holder;
    LOG_ERR("BOBO", "cannot start account task");
    return false;
  }
  job = std::move(next);
  return true;
}

void BoBoAccountActivity::refresh() {
  setState(LOADING);
  if (!startJob(BoBoAccountJob::Refresh)) setState(FAILED, tr(STR_BOBO_FAILED));
}

void BoBoAccountActivity::startSignIn() {
  setState(LOADING);
  if (!startJob(BoBoAccountJob::SignIn)) setState(FAILED, tr(STR_BOBO_FAILED));
}

void BoBoAccountActivity::signOut() {
  setState(LOADING);
  if (!startJob(BoBoAccountJob::SignOut)) setState(FAILED, tr(STR_BOBO_FAILED));
}

void BoBoAccountActivity::poll() {
  if (static_cast<long>(bobo::time::millis() - deadlineMs) >= 0) {
    setState(FAILED, tr(STR_BOBO_EXPIRED));
    return;
  }
  nextPollMs = bobo::time::millis() + pollIntervalMs;
  startJob(BoBoAccountJob::Poll);  // failure: the next interval tries again
}

void BoBoAccountActivity::finishJob() {
  const std::shared_ptr<BoBoAccountJob> j = std::move(job);
  switch (j->kind) {
    case BoBoAccountJob::Refresh:
      if (!j->ok) {
        setState(FAILED, tr(STR_BOBO_FAILED));
        return;
      }
      {
        RenderLock lock(*this);
        ownerName = j->status.ownerName;
      }
      setState(j->status.bound ? SIGNED_IN : SIGNED_OUT);
      return;
    case BoBoAccountJob::SignIn:
      if (!j->ok) {
        setState(FAILED, tr(STR_BOBO_FAILED));
        return;
      }
      {
        RenderLock lock(*this);
        code = j->code;
        pollIntervalMs = std::max(3, code.interval) * 1000UL;
        deadlineMs = bobo::time::millis() + std::max(60, code.expiresIn) * 1000UL;
        nextPollMs = bobo::time::millis() + pollIntervalMs;
      }
      setState(SHOW_CODE);
      return;
    case BoBoAccountJob::Poll:
      if (state != SHOW_CODE) return;  // the user left the code screen meanwhile
      switch (j->pollResult) {
        case bobocloud::PollResult::Approved: {
          RenderLock lock(*this);
          ownerName = j->name;
        }
          setState(SUCCESS);
          break;
        case bobocloud::PollResult::SlowDown:
          pollIntervalMs += 5000;
          break;
        case bobocloud::PollResult::Denied:
          setState(FAILED, tr(STR_BOBO_DENIED));
          break;
        case bobocloud::PollResult::Expired:
          setState(FAILED, tr(STR_BOBO_EXPIRED));
          break;
        case bobocloud::PollResult::Pending:
        case bobocloud::PollResult::Error:  // 网络抖动：继续轮询直到过期
          break;
      }
      return;
    case BoBoAccountJob::SignOut:
      if (!j->ok) {
        setState(FAILED, tr(STR_BOBO_FAILED));
        return;
      }
      {
        RenderLock lock(*this);
        ownerName.clear();
      }
      setState(SIGNED_OUT);
      return;
  }
}

void BoBoAccountActivity::loop() {
  const bool back = mappedInput.wasReleased(MappedInputManager::Button::Back);
  const bool confirm = mappedInput.wasReleased(MappedInputManager::Button::Confirm);
  int x = 0, y = 0;
  const bool tapped = mappedInput.wasScreenTapped(x, y);

  if (job && job->done.load()) finishJob();

  switch (state) {
    case LOADING:
      if (back) {
        finish();
      } else if (!bobo::net::online()) {
        // Wi-Fi dropped mid-call: say so now instead of waiting out the request.
        job.reset();
        setState(FAILED, tr(STR_WIFI_CONN_FAILED));
      }
      return;
    case SHOW_CODE:
      if (back) {
        job.reset();
        setState(SIGNED_OUT);
        return;
      }
      if (!job && static_cast<long>(bobo::time::millis() - nextPollMs) >= 0) poll();
      return;
    case SIGNED_OUT:
      if (back)
        finish();
      else if (confirm || tapped)
        startSignIn();
      return;
    case SIGNED_IN:
      // 退出登录只响应确认键，避免误触。
      if (back)
        finish();
      else if (confirm)
        signOut();
      return;
    case SUCCESS:
      if (back || confirm || tapped) finish();
      return;
    case FAILED:
      if (back) {
        finish();
      } else if (confirm || tapped) {
        if (bobo::net::online())
          refresh();
        else
          connectWifi();
      }
      return;
    default:
      return;
  }
}

void BoBoAccountActivity::render(RenderLock&&) {
  namespace chrome = ui::chrome;
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  const int side = m.contentSidePadding;
  const int contentW = w - side * 2;
  const int inset = chrome::kGrid * 2;
  const int top = m.topPadding + m.headerHeight + chrome::kGrid * 3;
  const int bottom = h - m.buttonHintsHeight - chrome::kGrid * 3;
  const int line = renderer.getLineHeight(UI_10_FONT_ID);
  const int titleLine = renderer.getLineHeight(UI_12_FONT_ID);
  const int small = renderer.getLineHeight(SMALL_FONT_ID);
  const int center = (h - line) / 2;

  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, m.topPadding, w, m.headerHeight}, tr(STR_BOBO_ACCOUNT));

  // Spec plate at the foot of the page: this device and its firmware, one
  // hairline-split row each.
  const std::string deviceLine = std::string(tr(STR_BOBO_DEVICE_ID)) + bobocloud::hardwareId();
  const std::string versionLine = std::string(tr(STR_BOBO_SYSTEM_VERSION)) + bobocloud::firmwareVersion() + " (" +
                                  std::to_string(bobocloud::firmwareBuild()) + ")";
  const int specRow = small + chrome::kGrid * 2;
  const int specY = bottom - specRow * 2;
  const auto drawSpecs = [&] {
    chrome::card(renderer, Rect{side, specY, contentW, specRow * 2});
    chrome::rule(renderer, side + inset, specY + specRow, contentW - inset * 2);
    const char* rows[] = {deviceLine.c_str(), versionLine.c_str()};
    for (int i = 0; i < 2; ++i) {
      const auto text = renderer.truncatedText(SMALL_FONT_ID, rows[i], contentW - inset * 2);
      renderer.drawText(SMALL_FONT_ID, side + inset,
                        chrome::textTop(renderer, SMALL_FONT_ID, specY + i * specRow, specRow), text.c_str());
    }
  };
  // The page's one action as a black capsule above the plate (a tap anywhere
  // or Confirm runs it).
  const auto drawAction = [&](const char* label) {
    chrome::pill(renderer, Rect{side, specY - chrome::kGrid * 3 - chrome::kTouch, contentW, chrome::kTouch},
                 UI_10_FONT_ID, label, true);
  };
  // QR code centered on a white card with a quiet margin.
  const auto drawQr = [&](const int y, const int size, const std::string& url) {
    chrome::card(renderer, Rect{(w - size) / 2 - inset, y - inset, size + inset * 2, size + inset * 2});
    QrUtils::drawQrCode(renderer, Rect{(w - size) / 2, y, size, size}, url);
  };
  // Left-aligned wrapped paragraph; returns the y below it.
  const auto drawParagraph = [&](const int fontId, int y, const char* text, const int maxLines, const bool bold) {
    const auto style = bold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    for (const auto& l : renderer.wrappedText(fontId, text, contentW, maxLines, style)) {
      renderer.drawText(fontId, side, y, l.c_str(), true, style);
      y += renderer.getLineHeight(fontId);
    }
    return y;
  };

  const char* confirmLabel = "";
  switch (state) {
    case WIFI_SELECTION:
    case LOADING:
      renderer.drawCenteredText(UI_10_FONT_ID, center, tr(STR_BOBO_CONNECTING));
      break;
    case SIGNED_IN: {
      // Account, then a QR code to the website's account page (name, avatar,
      // devices, update channel), then this device.
      const std::string who = std::string(tr(STR_BOBO_SIGNED_IN_AS)) + ownerName;
      const int qrTop = drawParagraph(UI_10_FONT_ID, top, who.c_str(), 1, true) + chrome::kGrid * 3 + inset;
      const int hintH = small + chrome::kGrid * 2;
      const int size =
          std::min({ui::pick(220, 300), contentW - inset * 2, specY - chrome::kGrid * 3 - hintH - inset - qrTop});
      const auto account = bobocloud::accountUrl();
      if (cloudlinks::enabled && cloudlinks::absoluteHttps(account)) {
        drawQr(qrTop, size, account);
        renderer.drawCenteredText(SMALL_FONT_ID, qrTop + size + inset + chrome::kGrid, tr(STR_BOBO_MANAGE_HINT));
      }
      drawSpecs();
      confirmLabel = tr(STR_BOBO_SIGN_OUT);
      break;
    }
    case SIGNED_OUT: {
      const int descTop = drawParagraph(UI_12_FONT_ID, top, tr(STR_BOBO_NOT_SIGNED_IN), 1, true) + chrome::kGrid * 2;
      drawParagraph(UI_10_FONT_ID, descTop, tr(STR_BOBO_SIGN_IN_DESC), 4, false);
      drawAction(tr(STR_BOBO_SIGN_IN));
      drawSpecs();
      confirmLabel = tr(STR_BOBO_SIGN_IN);
      break;
    }
    case SHOW_CODE: {
      const int size = std::min({ui::pick(300, 376), contentW - inset * 2, bottom - top - ui::pick(140, 176)});
      const bool showQr = cloudlinks::enabled && cloudlinks::absoluteHttps(code.verifyUrl);
      if (showQr) drawQr(top + inset, size, code.verifyUrl);
      const int textY = showQr ? top + inset * 2 + size + chrome::kGrid * 3 : top;
      const std::string codeLine = std::string(tr(STR_BOBO_CODE)) + code.userCode;
      renderer.drawCenteredText(UI_12_FONT_ID, textY, codeLine.c_str(), true, EpdFontFamily::BOLD);
      if (showQr) renderer.drawCenteredText(UI_10_FONT_ID, textY + titleLine + chrome::kGrid * 2, tr(STR_BOBO_SCAN_HINT));
      break;
    }
    case SUCCESS: {
      renderer.drawCenteredText(UI_12_FONT_ID, center - titleLine, tr(STR_BOBO_SUCCESS), true, EpdFontFamily::BOLD);
      const std::string who = std::string(tr(STR_BOBO_SIGNED_IN_AS)) + ownerName;
      renderer.drawCenteredText(UI_10_FONT_ID, center + chrome::kGrid * 2, who.c_str());
      break;
    }
    case FAILED:
      drawParagraph(UI_10_FONT_ID, top, errorMessage.c_str(), 3, true);
      drawAction(tr(STR_RETRY));
      drawSpecs();
      confirmLabel = tr(STR_RETRY);
      break;
  }

  const auto labels = mappedInput.mapLabels(tr(STR_BACK), confirmLabel, "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer(state == SHOW_CODE ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
}
