#include "KOReaderAuthActivity.h"

#include <I18n.h>
#include <KOReaderCredentialStore.h>
#include <Logging.h>
#include <Memory.h>

#include <utility>

#include "activities/network/WifiSelectionActivity.h"

KOReaderAuthActivity::KOReaderAuthActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                           const bool registerUser)
    : KOReaderListActivity("KOReaderAuth", renderer, mappedInput), register_(registerUser) {}

void KOReaderAuthActivity::onEnter() {
  UiListActivity::onEnter();
  if (kosync::hasCredentials())
    connect();
  else
    phase_ = Phase::NeedAccount;
  refreshRows();
}

void KOReaderAuthActivity::onExit() {
  wifi_.release();
  Activity::onExit();
}

void KOReaderAuthActivity::connect() {
  const auto state = wifi_.begin();
  if (state == KOReaderWifiWait::State::Ready)
    run();
  else
    phase_ = state == KOReaderWifiWait::State::Unavailable ? Phase::NoWifi : Phase::Wifi;
}

void KOReaderAuthActivity::run() {
  request_ = kosync::start(register_ ? kosync::Request::Register : kosync::Request::Auth);
  if (!request_) {
    phase_ = Phase::NeedAccount;
    return;
  }
  phase_ = Phase::Running;
}

void KOReaderAuthActivity::loop() {
  UiListActivity::loop();
  if (phase_ == Phase::Wifi) {
    const auto state = wifi_.poll();
    if (state == KOReaderWifiWait::State::Ready) {
      run();
      refreshRows();
    } else if (state == KOReaderWifiWait::State::Unavailable) {
      phase_ = Phase::NoWifi;
      refreshRows();
    }
  } else if (phase_ == Phase::Running && kosync::report(request_, report_)) {
    phase_ = Phase::Done;
    if (report_.result == kosync::Result::Ok) kosync::settingsChanged();
    refreshRows();
  }
}

const char* KOReaderAuthActivity::headerTitle() const {
  return register_ ? tr(STR_KOSYNC_REGISTER) : tr(STR_KOSYNC_LOGIN);
}

void KOReaderAuthActivity::fillRows() {
  Row status;
  status.kind = Status;
  status.subtitle = KOREADER_STORE.getBaseUrl();
  switch (phase_) {
    case Phase::NeedAccount:
      status.label = tr(STR_KOSYNC_NEED_ACCOUNT);
      break;
    case Phase::Wifi:
      status.label = tr(STR_KOSYNC_WIFI_CONNECTING);
      break;
    case Phase::NoWifi:
      status.label = tr(STR_KOSYNC_WIFI_NONE);
      break;
    case Phase::Running:
      status.label = register_ ? tr(STR_KOSYNC_REGISTERING) : tr(STR_KOSYNC_SIGNING_IN);
      break;
    case Phase::Done:
      status.label = report_.result != kosync::Result::Ok ? koreaderResultText(static_cast<uint8_t>(report_.result))
                     : register_                          ? tr(STR_KOSYNC_REGISTERED)
                                                          : tr(STR_KOSYNC_SIGNED_IN);
      if (report_.result == kosync::Result::Server && report_.http > 0)
        status.subtitle += " · HTTP " + std::to_string(report_.http);
      break;
  }
  addRow(std::move(status));

  if (phase_ == Phase::NoWifi) {
    Row wifi;
    wifi.kind = PickWifi;
    wifi.label = tr(STR_KOSYNC_WIFI_PICK);
    wifi.value = ">";
    addRow(std::move(wifi));
  }
  if (phase_ != Phase::Running) {
    Row close;
    close.kind = Close;
    close.label = phase_ == Phase::Done ? tr(STR_DONE) : tr(STR_CANCEL);
    addRow(std::move(close));
  }
}

void KOReaderAuthActivity::activateIndex(const int index) {
  app.clearTapFlash();
  const Row* row = rowAt(index);
  if (!row) return;
  if (row->kind == Close) {
    finish();
  } else if (row->kind == PickWifi) {
    auto picker = makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput, false);
    if (!picker) {
      LOG_ERR("KOS", "OOM: Wi-Fi picker");
      return;
    }
    startActivityForResult(std::move(picker), [this](const ActivityResult&) {
      connect();
      refreshRows();
    });
  }
}

void KOReaderAuthActivity::onBackButton() {
  if (phase_ != Phase::Running) finish();
}
