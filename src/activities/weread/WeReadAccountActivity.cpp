#include "WeReadAccountActivity.h"

#include <GfxRenderer.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <Logging.h>
#include <bobo/net_wifi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "CrossPointSettings.h"
#include <bobo/net.h>
#include "WeReadBackground.h"
#include "WeReadCoverUi.h"
#include "WeReadNativeRead.h"
#include "WeReadReadingSync.h"
#include "WeReadShelfActivity.h"
#include "WeReadSkillCloudActivity.h"
#include "WeReadSyncStatusActivity.h"
#include "WifiConfirmActivity.h"
#include "WifiCredentialStore.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/util/ConfirmationActivity.h"
#include "components/HeaderBackTapTarget.h"
#include "components/UITheme.h"
#include "components/UiDensity.h"
#include "components/icons/avatar.h"
#include "fontIds.h"
#include "util/QrUtils.h"
#include <bobo/time.h>
namespace {
constexpr int kSide = ui::pick(28, 36);
constexpr int kAvatarIconSize = ui::kIconPx;  // AvatarIcon is a fixed-size bitmap
}  // namespace

WeReadAccountActivity::WeReadAccountActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, bool forceLogin)
    : Activity("WeReadAccount", renderer, mappedInput), runner_(renderer), forceLogin_(forceLogin) {}

void WeReadAccountActivity::onEnter() {
  Activity::onEnter();
  loadState();
  if (forceLogin_) {
    startLogin();
  }
  requestUpdate();
}

void WeReadAccountActivity::onExit() {
  runner_.cancel();
  runner_.reset();
  shelf_.close();
  Activity::onExit();
}

bool WeReadAccountActivity::preventAutoSleep() {
  return runner_.busy() || state_ == State::ConnectingWifi || state_ == State::Connecting ||
         state_ == State::WaitingScan || state_ == State::Syncing;
}

void WeReadAccountActivity::loadState() {
  session_ = {};
  signedIn_ = WeReadStore::loadSession(session_) && session_.valid();
  shelf_.refresh();
  nickname_.clear();
  std::string avatar;
  WeReadNativeRead::cachedProfile(nickname_, avatar);
  if (nickname_.empty() && signedIn_) {
    auto cached = makeUniqueNoThrow<WeReadSkill::Stats>();
    if (cached && WeReadSkill::Client::getInstance().loadCachedStats(*cached)) nickname_ = cached->nickname;
  }
  if (signedIn_) {
    state_ = State::Info;
  }
}

void WeReadAccountActivity::startLogin(bool networkApproved) {
  if (!networkApproved && SETTINGS.wereadNetworkMode != CrossPointSettings::WEREAD_NETWORK_ONLINE) {
    auto confirm = makeUniqueNoThrow<WifiConfirmActivity>(renderer, mappedInput);
    if (!confirm) {
      LOG_ERR("WRACT", "OOM: Wi-Fi confirmation");
      return;
    }
    startActivityForResult(std::move(confirm), [this](const ActivityResult& result) {
      if (!result.isCancelled) startLogin(true);
    });
    return;
  }
  runner_.cancel();
  runner_.reset();

  if (bobo::net::online()) {
    state_ = State::Connecting;
    waitingForWifi_ = false;
    requestUpdate();
    runner_.start(forceLogin_ ? WeReadJobRunner::Job::Login : WeReadJobRunner::Job::SyncShelf);
    return;
  }

  // Need Wi-Fi connection
  WIFI_STORE.loadFromFile();
  const size_t credCount = WIFI_STORE.getCredentialCount();
  if (credCount > 0) {
    state_ = State::ConnectingWifi;
    waitingForWifi_ = true;
    wifiConnectStartTime_ = bobo::time::millis();

    bobo::net::prepare(renderer);
    auto cred = WIFI_STORE.findCredential(WIFI_STORE.getLastConnectedSsid());
    if (!cred) cred = WIFI_STORE.getCredentialAt(0);
    connectingSsid_ = cred ? cred->ssid : "";
    bobo::net::request();
    requestUpdate();
  } else {
    // No saved Wi-Fi networks! Launch Wi-Fi config directly
    openWifiConfig();
  }
}

void WeReadAccountActivity::openWifiConfig() {
  auto wifi = makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput, false);
  if (!wifi) {
    errorMessage_ = tr(STR_CFG_WIFI_OOM);
    state_ = State::Error;
    requestUpdate();
    return;
  }
  startActivityForResult(std::move(wifi), [this](const ActivityResult& result) {
    if (!result.isCancelled && bobo::net::online()) {
      startLogin(true);
      return;
    }
    if (!signedIn_) {
      errorMessage_ = tr(STR_CFG_WIFI_REQUIRED);
      state_ = State::Error;
      requestUpdate();
    }
  });
}

void WeReadAccountActivity::doSignOut() {
  WeReadBackground::instance().cancelNetwork();
  runner_.cancel();
  runner_.reset();
  WeReadStore::clearSession();
  WeReadSkill::Client::getInstance().invalidateStats();
  WeReadReadingSync::accountUpdated();
  WeReadStore::clearShelf();
  WeReadShelfActivity::markDirty();
  WeReadStore::clearSyncState();
  loadState();
  state_ = State::Info;
  requestUpdate();
}

void WeReadAccountActivity::goBack() {
  if (state_ == State::WaitingScan || state_ == State::Connecting || state_ == State::ConnectingWifi ||
      state_ == State::Syncing) {
    runner_.cancel();
    runner_.reset();
    waitingForWifi_ = false;
    forceLogin_ = false;
    if (signedIn_) {
      state_ = State::Info;
      requestUpdate();
      return;
    }
  }
  finish();
}
// The Skill API Key is entered on the BoBo website and kept in BoBo Cloud; the
// screen shows its status and a QR code of that page, or moves a key that older
// firmware left on the device.
void WeReadAccountActivity::openSkillKey() {
  auto page = makeUniqueNoThrow<WeReadSkillCloudActivity>(
      renderer, mappedInput,
      SETTINGS.wereadLegacyKey[0] ? WeReadSkillCloudActivity::Mode::Move : WeReadSkillCloudActivity::Mode::Manage);
  if (!page) return;
  startActivityForResult(std::move(page), [this](const ActivityResult&) { requestUpdate(); });
}
void WeReadAccountActivity::activateOption(int index) {
  if (state_ == State::Error) {
    if (index == 0)
      startLogin();
    else
      openWifiConfig();
    return;
  }
  if (state_ != State::Info) return;
  if (!signedIn_) {
    if (index == 0) {
      forceLogin_ = true;
      startLogin();
    } else
      openSkillKey();
    return;
  }
  switch (index) {
    case 0:
      startLogin();
      break;
    case 1:
      if (auto page = makeUniqueNoThrow<WeReadSyncStatusActivity>(renderer, mappedInput))
        startActivityForResult(std::move(page), [this](const ActivityResult&) { requestUpdate(); });
      break;
    case 2:
      openSkillKey();
      break;
    case 3:
      forceLogin_ = true;
      startLogin();
      break;
    case 4:
      if (auto page = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_WEREAD_ME_SIGN_OUT),
                                                              tr(STR_CFG_SIGN_OUT_HINT)))
        startActivityForResult(std::move(page), [this](const ActivityResult& result) {
          if (!result.isCancelled)
            doSignOut();
          else
            requestUpdate();
        });
      break;
  }
}
void WeReadAccountActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    goBack();
    return;
  }
  int x = 0, y = 0;
  if (mappedInput.wasScreenTapped(x, y)) {
    if (HeaderBackTapTarget::contains(x, y)) {
      goBack();
      return;
    }
    if ((state_ == State::Info || state_ == State::Error) && x >= ui::px(24) &&
        x < renderer.getScreenWidth() - ui::px(24) && y >= menuTop_ && y < menuTop_ + visibleRows_ * rowHeight_) {
      selectedOption_ = firstRow_ + (y - menuTop_) / rowHeight_;
      activateOption(selectedOption_);
      return;
    }
  }
  if (state_ == State::ConnectingWifi) {
    if (bobo::net::online()) {
      LOG_INF("WRACT", "Wi-Fi connected! Starting WeChat QR login...");
      WIFI_STORE.setLastConnectedSsid(connectingSsid_);
      waitingForWifi_ = false;
      state_ = State::Connecting;
      requestUpdate();
      runner_.start(forceLogin_ ? WeReadJobRunner::Job::Login : WeReadJobRunner::Job::SyncShelf);
    } else if (bobo::time::millis() - wifiConnectStartTime_ > 15000) {
      LOG_ERR("WRACT", "Wi-Fi connection timed out");
      waitingForWifi_ = false;
      errorMessage_ = tr(STR_CFG_WIFI_TIMEOUT);
      state_ = State::Error;
      requestUpdate();
    }
    return;
  }

  if (runner_.poll()) {
    switch (runner_.state()) {
      case WeReadJobRunner::State::AwaitingScan:
        state_ = State::WaitingScan;
        requestUpdate();
        break;
      case WeReadJobRunner::State::Running:
        state_ = State::Syncing;
        requestUpdate();
        break;
      case WeReadJobRunner::State::Succeeded:
        forceLogin_ = false;
        WeReadShelfActivity::markDirty();
        runner_.reset();
        loadState();
        state_ = State::Info;
        requestUpdate();
        break;
      case WeReadJobRunner::State::Failed:
        errorMessage_ = tr(STR_WEREAD_HTTP_ERROR);
        state_ = State::Error;
        requestUpdate();
        break;
      case WeReadJobRunner::State::Cancelled:
        state_ = State::Info;
        requestUpdate();
        break;
      default:
        break;
    }
  }

  if (state_ != State::Info && state_ != State::Error) return;
  const int count = state_ == State::Error ? 2 : signedIn_ ? 5 : 2;
  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Up || swipe == MappedInputManager::SwipeDir::Down) {
    firstRow_ = std::clamp(firstRow_ + (swipe == MappedInputManager::SwipeDir::Up ? visibleRows_ : -visibleRows_), 0,
                           std::max(0, count - visibleRows_));
    requestUpdate();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    activateOption(selectedOption_);
    return;
  }
  auto move = [this, count](int delta) {
    selectedOption_ = (selectedOption_ + count + delta) % count;
    if (selectedOption_ < firstRow_) firstRow_ = selectedOption_;
    if (selectedOption_ >= firstRow_ + visibleRows_) firstRow_ = selectedOption_ - visibleRows_ + 1;
    requestUpdate();
  };
  buttonNavigator_.onNext([&] { move(1); });
  buttonNavigator_.onPrevious([&] { move(-1); });
}

void WeReadAccountActivity::render(RenderLock&&) {
  const int w = renderer.getScreenWidth(), h = renderer.getScreenHeight();
  const auto& m = UITheme::getInstance().getMetrics();
  constexpr int side = kSide;
  const int top = m.topPadding + m.headerHeight + ui::pick(18, 22);
  const bool portrait = h > w;
  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, m.topPadding, w, m.headerHeight}, tr(STR_WEREAD_ACCOUNT_TITLE), nullptr, true);
  const int bottom = h - m.buttonHintsHeight - ui::pick(20, 24);
  if (state_ == State::Info) {
    const int avatar = portrait ? ui::pick(68, 86) : ui::px(48);
    if (!signedIn_ || !WeReadCoverUi::drawCachedCover(renderer, WeReadStore::bookDirectory("profile-avatar"),
                                                      Rect{side, top, avatar, avatar}))
      renderer.drawIcon(AvatarIcon, side + (avatar - kAvatarIconSize) / 2, top + (avatar - kAvatarIconSize) / 2,
                        kAvatarIconSize);
    const int radius = avatar / 2;
    for (int y = 0; y < avatar; ++y) {
      const float dy = y + 0.5f - radius;
      const int inset = std::max(0, radius - static_cast<int>(std::sqrt(radius * radius - dy * dy)));
      renderer.fillRect(side, top + y, inset, 1, false);
      renderer.fillRect(side + avatar - inset, top + y, inset, 1, false);
    }
    const char* name =
        signedIn_ ? (nickname_.empty() ? tr(STR_WR_READER) : nickname_.c_str()) : tr(STR_WEREAD_ME_SIGNED_OUT);
    renderer.drawText(
        UI_12_FONT_ID, side + avatar + ui::pick(18, 22), top + ui::px(4),
        renderer.truncatedText(UI_12_FONT_ID, name, w - side * 2 - avatar - ui::pick(18, 22), EpdFontFamily::BOLD)
            .c_str(),
        true, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, side + avatar + ui::pick(18, 22), top + ui::px(38),
                      signedIn_ ? tr(STR_CFG_DEVICE_IDENTITY) : tr(STR_CFG_ACCOUNT_CONNECT_HINT));
    menuTop_ = top + avatar + (portrait ? ui::px(32) : ui::px(16));
  } else if (state_ == State::Error) {
    int y = top + ui::px(8);
    for (const auto& line : renderer.wrappedText(UI_10_FONT_ID, errorMessage_.c_str(), w - side * 2, 4)) {
      renderer.drawText(UI_10_FONT_ID, side, y, line.c_str());
      y += renderer.getLineHeight(UI_10_FONT_ID) + ui::pick(4, 6);
    }
    menuTop_ = y + ui::px(24);
    firstRow_ = 0;
  } else if (state_ == State::WaitingScan) {
    const int size = std::min({ui::pick(260, 326), w - side * 2, bottom - top - ui::pick(95, 118)});
    if (runner_.copyQrUrl(qrUrl_, sizeof(qrUrl_)))
      QrUtils::drawQrCode(renderer, Rect{(w - size) / 2, top + ui::px(8), size, size}, qrUrl_);
    renderer.drawCenteredText(UI_10_FONT_ID, top + size + ui::pick(28, 36), tr(STR_WEREAD_SCAN_LOGIN), true,
                              EpdFontFamily::BOLD);
    renderer.drawCenteredText(SMALL_FONT_ID, top + size + ui::px(62), tr(STR_CFG_QR_HINT));
  } else {
    const char* title = state_ == State::ConnectingWifi ? tr(STR_CFG_WIFI_CONNECTING)
                        : state_ == State::Syncing      ? tr(STR_WEREAD_SYNCING_SHELF)
                                                        : tr(STR_CFG_ACCOUNT_CONNECTING);
    renderer.drawCenteredText(UI_12_FONT_ID, top + (bottom - top) / 3, title, true, EpdFontFamily::BOLD);
    renderer.drawCenteredText(SMALL_FONT_ID, top + (bottom - top) / 3 + ui::pick(42, 52), tr(STR_CFG_ACCOUNT_WAIT));
  }
  if (state_ == State::Info || state_ == State::Error) {
    const int count = state_ == State::Error ? 2 : signedIn_ ? 5 : 2;
    rowHeight_ = portrait ? ui::px(96) : ui::px(78);
    visibleRows_ = std::min(count, std::max(1, (bottom - menuTop_) / rowHeight_));
    firstRow_ = std::clamp(firstRow_, 0, std::max(0, count - visibleRows_));
    const char* skillHint = SETTINGS.wereadLegacyKey[0] ? tr(STR_WRK_MOVE_FIRST) : tr(STR_AIMCP_SKILL_ROW_HINT);
    for (int row = 0; row < visibleRows_; ++row) {
      const int index = firstRow_ + row, y = menuTop_ + row * rowHeight_;
      const char* title = "";
      const char* hint = "";
      if (state_ == State::Error) {
        title = index == 0 ? tr(STR_CFG_RETRY_CONNECT) : tr(STR_WIFI_NETWORKS);
      } else if (!signedIn_) {
        title = index == 0 ? tr(STR_WEREAD_ME_SIGN_IN) : tr(STR_AIMCP_SKILL_TITLE);
        hint = index == 0 ? tr(STR_CFG_QR_HINT) : skillHint;
      } else {
        switch (index) {
          case 0:
            title = tr(STR_SYNC_SHELF_NOW);
            hint = tr(STR_CFG_SHELF_HINT);
            break;
          case 1:
            title = tr(STR_CFG_SYNC_TITLE);
            hint = tr(STR_CFG_ACCOUNT_SYNC_HINT);
            break;
          case 2:
            title = tr(STR_AIMCP_SKILL_TITLE);
            hint = skillHint;
            break;
          case 3:
            title = tr(STR_CFG_RELOGIN);
            hint = tr(STR_CFG_DEVICE_IDENTITY);
            break;
          case 4:
            title = tr(STR_WEREAD_ME_SIGN_OUT);
            hint = tr(STR_CFG_SIGN_OUT_HINT);
            break;
        }
      }
      if (!mappedInput.hasTouch() && selectedOption_ == index)
        renderer.fillRect(side - ui::pick(10, 12), y + ui::pick(15, 18), ui::pick(3, 4), rowHeight_ - ui::pick(28, 36));
      renderer.drawText(UI_12_FONT_ID, side, y + ui::pick(12, 16), title, true, EpdFontFamily::BOLD);
      renderer.drawText(UI_10_FONT_ID, side, y + ui::px(48),
                        renderer.truncatedText(UI_10_FONT_ID, hint, w - side * 2 - ui::pick(28, 36)).c_str());
      renderer.drawText(UI_10_FONT_ID, w - side - ui::px(14), y + ui::pick(23, 28), ">");
      renderer.drawLine(side, y + rowHeight_ - ui::pick(1, 2), w - side, y + rowHeight_ - ui::pick(1, 2),
                        ui::pick(1, 2), true);
    }
  }
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_SELECT), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer(state_ == State::WaitingScan ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
}
