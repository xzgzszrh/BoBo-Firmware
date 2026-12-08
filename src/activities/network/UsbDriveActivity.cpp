#include "UsbDriveActivity.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <bobo/storage.h>
#include <bobo/usb.h>
#include <I18n.h>

#include "MappedInputManager.h"
#include "SilentRestart.h"
#include "audio/LocalPlayback.h"
#include "media/CatalogCard.h"
#include "util/PlaybackButtonPrefs.h"
#include "reading/LibraryEvents.h"
#include "components/UITheme.h"
#include <bobo/time.h>
namespace fui = freeink::ui;

void UsbDriveActivity::onEnter() {
  Activity::onEnter();
  resetUi();
  app.setScreen(&UsbDriveActivity::driveScreen, this);

  // Whatever the host changes on the card, BoBo阅读 walks it again on its next open.
  reading::noteLibraryChanged();
  // The whole session's screen, with the safety instructions, before the raw SD
  // card goes to the USB host: while the host holds the drive nothing is redrawn.
  // An EPD refresh during the session made the host reset the device over and
  // over on the Metalio Plus (every state change asked for another one).
  preparing = false;
  state = State::WaitingForHost;
  requestUpdateAndWait();
  media::catalog::stopCardUse();
  // A detached decoder can still hold an SD file after its app closed.
  const auto bookmark = bobo::audio::playback::saveForSleep();
  const bool volumeSaved = playbackButtonPrefs::flush();
  if (bookmark != bobo::svc::Result::Ok || !volumeSaved || !bobo::usb::start(bobo::usb::Function::MassStorageSd)) {
    LOG_ERR("USB", "Unable to start USB Drive");
    preparing = false;
    startFailed = true;
    state = State::IoError;
    startFailureStartedAt = bobo::time::millis();
    requestUpdate();
    return;
  }

  usbActive = true;
  hostWaitStartedAt = bobo::time::millis();
}

void UsbDriveActivity::onExit() {
  if (!restartRequested) bobo::usb::stop(bobo::usb::Function::MassStorageSd);
  Activity::onExit();
}

void UsbDriveActivity::loop() {
  if (!startFailed) {
    const State nextState = bobo::usb::driveState();
    if (nextState != state) {
      state = nextState;
      if (!usbActive) requestUpdate();
    }
  }

  // A battery-powered USB device may stay mounted after cable removal. End
  // sustained suspend sessions too; host sleep intentionally has the same policy.
  if (state == State::Connected && bobo::usb::hostSuspended()) {
    if (!hostSuspendPending) {
      hostSuspendPending = true;
      hostSuspendStartedAt = bobo::time::millis();
    } else if (bobo::time::millis() - hostSuspendStartedAt >= HOST_SUSPEND_TIMEOUT_MS) {
      LOG_INF("USB", "USB Drive host suspend timed out; ending session");
      // endUsbDrive() soft-disconnects before teardown and reboot.
      restartToHome();
      return;
    }
  } else {
    hostSuspendPending = false;
  }

  if (state == State::WaitingForHost && bobo::time::millis() - hostWaitStartedAt >= HOST_WAIT_TIMEOUT_MS) {
    LOG_INF("USB", "USB Drive host wait timed out");
    restartToHome();
    return;
  }

  if (startFailed && bobo::time::millis() - startFailureStartedAt >= START_FAILURE_TIMEOUT_MS) {
    LOG_INF("USB", "USB Drive startup failure timed out");
    restartToHome();
    return;
  }

  if (!startFailed && state == State::IoError) {
    if (!forcedDisconnectRequested) {
      forcedDisconnectRequested = true;
      forcedDisconnectRequestedAt = bobo::time::millis();
      LOG_ERR("USB", "USB Drive I/O error; disconnecting host");
      if (!bobo::usb::disconnectHost()) {
        LOG_ERR("USB", "Unable to request USB Drive host disconnect");
      }
    } else if (bobo::time::millis() - forcedDisconnectRequestedAt >= FORCED_DISCONNECT_TIMEOUT_MS) {
      LOG_ERR("USB", "USB Drive host disconnect timed out; forcing restart");
      restartToHome();
    }
    return;
  }

  const bool canExitWithInput = state == State::WaitingForHost || startFailed;
  if (canExitWithInput && (mappedInput.wasPressed(MappedInputManager::Button::Back) ||
                           mappedInput.wasPressed(MappedInputManager::Button::Power) || mappedInput.wasHomeGesture())) {
    restartToHome();
    return;
  }

  if (state == State::Disconnected) {
    if (!disconnectPending) {
      disconnectPending = true;
      disconnectStartedAt = bobo::time::millis();
    } else if (bobo::time::millis() - disconnectStartedAt >= DISCONNECT_GRACE_MS) {
      LOG_INF("USB", "USB Drive host gone; ending session");
      restartToHome();
    }
    return;
  }
  disconnectPending = false;

  if (state == State::Ejected || state == State::Unsupported) {
    restartToHome();
  }
}

void UsbDriveActivity::render(RenderLock&&) {
  if (usbActive) return;  // see onEnter(): the panel stays as drawn while the host holds the drive
  renderer.clearScreen();

  const auto& metrics = UITheme::getInstance().getMetrics();
  const int pageWidth = renderer.getScreenWidth();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, tr(STR_USB_DRIVE));

  renderUi();

  if (state == State::WaitingForHost || startFailed) {
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }
  // Drawn before USB starts, so a full refresh (upstream d4e7f035 found a fast one left
  // anti-aliased text half drawn on the Metalio Plus) costs the host nothing.
  renderer.displayBuffer(HalDisplay::FULL_REFRESH);
}

void UsbDriveActivity::driveScreen(UiScreen& screen, void* user) {
  static_cast<UsbDriveActivity*>(user)->buildDriveScreen(screen);
}

void UsbDriveActivity::buildDriveScreen(UiScreen& screen) const {
  const char* message = nullptr;
  const char* detail = nullptr;
  const char* secondaryDetail = nullptr;
  if (preparing) {
    message = tr(STR_USB_DRIVE_PREPARING);
    detail = tr(STR_USB_DRIVE_EJECT_HINT);
  } else {
    switch (state) {
      case State::WaitingForHost:
        // The screen for the whole session (it is not redrawn once USB is up).
        message = tr(STR_USB_DRIVE_WAITING);
        detail = tr(STR_USB_DRIVE_CONNECT_DELAY);
        secondaryDetail = tr(STR_USB_DRIVE_EJECT_HINT);
        break;
      case State::Connected:
        message = tr(STR_USB_DRIVE_CONNECTED);
        detail = tr(STR_USB_DRIVE_CONNECT_DELAY);
        secondaryDetail = tr(STR_USB_DRIVE_EJECT_HINT);
        break;
      case State::IoError:
        message = startFailed ? tr(STR_USB_DRIVE_START_ERROR) : tr(STR_USB_DRIVE_ERROR);
        break;
      case State::Ejected:
      case State::Disconnected:
      case State::Unsupported:
        return;
    }
  }

  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{
      static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), static_cast<int16_t>(metrics.contentSidePadding),
      static_cast<int16_t>(metrics.buttonHintsHeight), static_cast<int16_t>(metrics.contentSidePadding)});

  auto messageStyle = screen.theme().smallText;
  messageStyle.align = fui::TextAlign::Center;
  messageStyle.bold = true;
  messageStyle.maxLines = 2;
  auto detailStyle = screen.theme().smallText;
  detailStyle.align = fui::TextAlign::Center;
  detailStyle.maxLines = 3;

  const fui::Rect body = screen.body();
  const int16_t messageHeight = fui::measureWrappedText(screen.target(), message, messageStyle, body.width).height;
  const int16_t detailHeight =
      detail ? fui::measureWrappedText(screen.target(), detail, detailStyle, body.width).height : 0;
  const int16_t secondaryDetailHeight =
      secondaryDetail ? fui::measureWrappedText(screen.target(), secondaryDetail, detailStyle, body.width).height : 0;
  const int16_t gap = detail ? screen.theme().spaceMd : 0;
  const int16_t secondaryGap = secondaryDetail ? screen.theme().spaceMd : 0;
  const int16_t totalHeight =
      static_cast<int16_t>(messageHeight + gap + detailHeight + secondaryGap + secondaryDetailHeight);
  if (body.height > totalHeight) screen.spacer(static_cast<int16_t>((body.height - totalHeight) / 2));

  screen.target().text(screen.takeTop(messageHeight, gap), message, messageStyle);
  if (detail) {
    screen.target().text(screen.takeTop(detailHeight, secondaryGap), detail, detailStyle);
  }
  if (secondaryDetail) {
    screen.target().text(screen.takeTop(secondaryDetailHeight), secondaryDetail, detailStyle);
  }
}

void UsbDriveActivity::restartToHome() {
  if (restartRequested) return;
  restartRequested = true;
  bobo::usb::stop(bobo::usb::Function::MassStorageSd);
  bobo::time::delay(20);
  restartToHomeAfterStorageHandoff();
}
