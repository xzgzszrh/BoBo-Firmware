#include "SupportActivity.h"
#include "apps/WeReadInstall.h"

#include <HalPowerManager.h>
#include <bobo/power.h>
#include <Memory.h>
#include <bobo/net_wifi.h>
#include "BoBoAccountActivity.h"
#include <bobo/net.h>
#include "WifiCredentialStore.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UITheme.h"
#include "components/UiDensity.h"
#include "diagnostics/Diagnostics.h"
#include "network/BoBoCloud.h"
#include "network/CloudLinks.h"
#include <bobo/os.h>

namespace fui = freeink::ui;
namespace {
constexpr StrId CATEGORIES[] = {StrId::STR_SUPPORT_GENERAL, StrId::STR_SUPPORT_WEREAD_CATEGORY,
                                StrId::STR_SUPPORT_NETWORK, StrId::STR_SUPPORT_CRASH,
                                StrId::STR_SUPPORT_STORAGE, StrId::STR_SUPPORT_OTHER};
}

SupportActivity::SupportActivity(GfxRenderer& renderer, MappedInputManager& input)
    : UiListActivity("Support", renderer, input) {}

void SupportActivity::onEnter() {
  consent.reset();
  support::setUiActive(true);
  MappedInputManager::endReplay();
  support::record(support::Event::Opened);
  description.reserve(support::MAX_DESCRIPTION);
  supportOrigin = cloudlinks::enabled ? BOBO_CLOUD_URL : tr(STR_DISABLED);
  rebuild();
  UiListActivity::onEnter();
}

void SupportActivity::joinWorker() {
  if (!task) return;
  // Never waits (leaving during a request held the screen until its TLS connect gave up) and
  // never kills the task (it may hold network/state locks or sensitive buffers): the worker
  // holds its own reference to the context, finishes cancelled, and the last reference wipes
  // it (~Work). The worker never takes RenderLock, calls an activity, or renders.
  work->cancel.store(true);
  task = nullptr;
}
void SupportActivity::onExit() {
  joinWorker();
  work.reset();
  consent.reset();
  support::wipe(description.data(), description.size());
  support::wipe(reviewDescription, sizeof(reviewDescription));
  description.clear();
  support::setUiActive(false);
  Activity::onExit();
}
const char* SupportActivity::headerTitle() const { return tr(STR_SUPPORT_TITLE); }

void SupportActivity::add(StrId label, Action action, const char* subtitle, const char* value) {
  if (rowCount >= static_cast<int>(MAX_ROWS)) return;
  auto& row = rows[rowCount];
  row = {};
  row.label = I18N.get(label);
  row.subtitle = subtitle;
  row.value = value;
  row.actionValue = rowCount;
  actions[rowCount++] = action;
}
void SupportActivity::addConsentRows(bool editable) {
  add(StrId::STR_SUPPORT_SNAPSHOT, editable ? Action::Diagnostics : Action::None, tr(STR_SUPPORT_SNAPSHOT_HINT));
  GUI.setCheckboxRow(rows[rowCount - 1], consent.diagnostics);
  if (!weread::installed()) {
    consent.wereadToken = false;
    return;
  }
  add(StrId::STR_SUPPORT_WEREAD, editable ? Action::Weread : Action::None,
      capabilities.credentials ? tr(STR_SUPPORT_CREDENTIAL_RISK) : tr(STR_SUPPORT_CREDENTIAL_DISABLED));
  GUI.setCheckboxRow(rows[rowCount - 1], consent.wereadToken);
}
void SupportActivity::rebuild() {
  rowCount = 0;
  support::wipe(reviewDescription, sizeof(reviewDescription));
  switch (page) {
    case Page::Edit:
      add(StrId::STR_SUPPORT_CATEGORY, Action::Category, nullptr, I18N.get(CATEGORIES[category]));
      add(StrId::STR_SUPPORT_DESCRIPTION, Action::Description,
          description.empty() ? tr(STR_SUPPORT_DESCRIPTION_HINT) : description.c_str());
      addConsentRows(true);
      add(StrId::STR_SUPPORT_CHECK, Action::Check,
          capabilities.available ? tr(STR_SUPPORT_SERVICE_READY) : tr(STR_SUPPORT_CHECK_HINT));
      add(StrId::STR_SUPPORT_LOGIN, Action::Login, tr(STR_SUPPORT_LOGIN_HINT));
      add(StrId::STR_SUPPORT_USB, Action::Usb, tr(STR_SUPPORT_USB_HINT));
      GUI.setCheckboxRow(rows[rowCount - 1], support::usbEnabled());
      add(StrId::STR_SUPPORT_REVIEW, Action::Review);
      break;
    case Page::Category:
      for (const auto label : CATEGORIES) {
        if (label != StrId::STR_SUPPORT_WEREAD_CATEGORY || weread::installed()) add(label, Action::PickCategory);
      }
      break;
    case Page::Review:
      add(StrId::STR_SUPPORT_RECIPIENT, Action::None, tr(STR_SUPPORT_RECIPIENT_HINT));
      add(StrId::STR_SUPPORT_ENDPOINT, Action::None, supportOrigin.c_str());
      add(StrId::STR_SUPPORT_CATEGORY, Action::None, nullptr, I18N.get(CATEGORIES[category]));
      // Keep every byte reviewable in bounded rows; never split a UTF-8 code point.
      for (size_t offset = 0, chunk = 0; offset < description.size() && chunk < REVIEW_CHUNKS; ++chunk) {
        const size_t size =
            support::reviewPrefixBytes(description.data() + offset, description.size() - offset, REVIEW_CHUNK_BYTES);
        memcpy(reviewDescription[chunk], description.data() + offset, size);
        add(StrId::STR_SUPPORT_DESCRIPTION, Action::None, reviewDescription[chunk]);
        offset += size;
      }
      addConsentRows(false);
      add(StrId::STR_SUPPORT_EXCLUDED, Action::None, tr(STR_SUPPORT_EXCLUDED_HINT));
      add(StrId::STR_SUPPORT_RETENTION, Action::None, tr(STR_SUPPORT_RETENTION_HINT));
      add(StrId::STR_SUPPORT_RISK, Action::None, tr(STR_SUPPORT_RISK_HINT));
      add(StrId::STR_CANCEL, Action::Cancel);
      add(StrId::STR_SUPPORT_CONTINUE, Action::Continue);
      break;
    case Page::Confirm:
      add(StrId::STR_CANCEL, Action::Cancel);
      add(StrId::STR_SUPPORT_FINAL, Action::None, tr(STR_SUPPORT_FINAL_HINT));
      addConsentRows(false);
      add(StrId::STR_SUPPORT_SEND, Action::Submit);
      break;
    case Page::Working:
      add(StrId::STR_SUPPORT_WORKING, Action::None, tr(STR_SUPPORT_WORKING_HINT));
      add(StrId::STR_CANCEL, Action::Cancel);
      break;
    case Page::Notice:
      add(notice, Action::None, ticketPath.empty() ? nullptr : ticketPath.c_str());
      add(StrId::STR_SUPPORT_ENDPOINT, Action::None, supportOrigin.c_str());
      if (requestReference[0]) add(StrId::STR_SUPPORT_REQUEST_ID, Action::None, requestReference);
      add(StrId::STR_BACK, Action::Back);
      break;
  }
}
void SupportActivity::changePage(Page next) {
  RenderLock lock;
  page = next;
  rebuild();
  nav.reset();
  app.clearTapFlash();
  resetUi();
  requestUpdate();
}

void SupportActivity::checkService() {
  consent.reset();
  capabilities = {};
  if (!bobocloud::status().bound) {
    notice = StrId::STR_SUPPORT_LOGIN_HINT;
    changePage(Page::Notice);
    return;
  }
  // The check's request brings Wi-Fi up (net); the picker only when no network is saved.
  if (!bobo::net::online() && WIFI_STORE.getCredentialCount() == 0) {
    auto wifi = makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput, false);
    if (!wifi) {
      LOG_ERR("SUPPORT", "OOM: Wi-Fi screen");
      return;
    }
    startActivityForResult(std::move(wifi), [this](const ActivityResult& result) {
      if (!result.isCancelled && bobo::net::online())
        startWork(false);
      else
        changePage(Page::Edit);
    });
    return;
  }
  startWork(false);
}
void SupportActivity::worker(void* context) {
  auto* holder = static_cast<std::shared_ptr<support::Work>*>(context);
  std::shared_ptr<support::Work> work = std::move(*holder);
  delete holder;
  {
    bobo::power::Constraint power("support");
    support::run(*work);
  }
  work->done.store(true);
  work.reset();  // the screen may have let go already: then this wipes the context
  bobo::os::task_exit();
}
void SupportActivity::startWork(bool upload) {
  if (task) return;
  bobo::net::noteUserRequest();  // the worker's request joins Wi-Fi with a user's linger (net)
  work = makeUniqueNoThrow<support::Work>();
  if (!work) {
    LOG_ERR("SUPPORT", "OOM: worker context");
    consent.reset();
    notice = StrId::STR_SUPPORT_FAILED;
    changePage(Page::Notice);
    return;
  }
  work->upload = upload;
  work->consent = consent;
  work->category = category;
  snprintf(work->description, sizeof(work->description), "%s", description.c_str());
  if (upload) {
    support::makeRequestId(work->requestId);
    memcpy(requestReference, work->requestId, sizeof(requestReference));
  }
  consent.reset();
  ticketPath.clear();
  auto* holder = new (std::nothrow) std::shared_ptr<support::Work>(work);
  if (!holder || !bobo::os::spawn({"Support", 12288, 1, bobo::os::Core::Any}, worker, holder, &task)) {
    delete holder;
    LOG_ERR("SUPPORT", "Cannot start worker");
    task = nullptr;
    work.reset();
    notice = StrId::STR_SUPPORT_FAILED;
    changePage(Page::Notice);
    return;
  }
  changePage(Page::Working);
}
void SupportActivity::loop() {
  if (task && work->done.load()) {
    task = nullptr;  // the worker deletes its own task
    RenderLock lock;
    capabilities = work->capabilities;
    consent.reset();
    switch (work->outcome) {
      case support::Outcome::Ok:
        notice = work->upload ? StrId::STR_SUPPORT_SUCCESS : StrId::STR_SUPPORT_SERVICE_READY;
        if (work->upload) ticketPath = cloudlinks::endpoint(std::string("/support/") + work->ticketId);
        break;
      case support::Outcome::LoginRequired:
        notice = StrId::STR_SUPPORT_LOGIN_HINT;
        break;
      case support::Outcome::CredentialsUnavailable:
        notice = StrId::STR_SUPPORT_CREDENTIAL_DISABLED;
        break;
      case support::Outcome::CredentialMissing:
        notice = StrId::STR_SUPPORT_CREDENTIAL_MISSING;
        break;
      case support::Outcome::Cancelled:
        notice = StrId::STR_SUPPORT_CANCELLED;
        break;
      default:
        notice = StrId::STR_SUPPORT_FAILED;
        break;
    }
    work.reset();
    changePage(Page::Notice);
    return;
  }
  UiListActivity::loop();
}

void SupportActivity::activateIndex(int index) {
  if (index < 0 || index >= rowCount) return;
  RenderLock lock;
  app.clearTapFlash();
  switch (actions[index]) {
    case Action::Category:
      changePage(Page::Category);
      return;
    case Action::PickCategory:
      // Keep the stable server index when the WeRead category is hidden.
      category = static_cast<uint8_t>(!weread::installed() && index >= 1 ? index + 1 : index);
      changePage(Page::Edit);
      return;
    case Action::Description: {
      auto keyboard = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, tr(STR_SUPPORT_DESCRIPTION),
                                                               description, support::MAX_DESCRIPTION, InputType::Text);
      if (!keyboard) {
        LOG_ERR("SUPPORT", "OOM: keyboard");
        return;
      }
      startActivityForResult(std::move(keyboard), [this](const ActivityResult& result) {
        RenderLock lock;
        if (!result.isCancelled) description = std::get<KeyboardResult>(result.data).text;
        changePage(Page::Edit);
      });
      return;
    }
    case Action::Diagnostics:
      consent.diagnostics = !consent.diagnostics;
      break;
    case Action::Weread:
      if (weread::installed() && capabilities.credentials) consent.wereadToken = !consent.wereadToken;
      break;
    case Action::Usb:
      support::setUsbEnabled(!support::usbEnabled());
      break;
    case Action::Check:
      checkService();
      return;
    case Action::Login: {
      consent.reset();
      capabilities = {};
      auto login = makeUniqueNoThrow<BoBoAccountActivity>(renderer, mappedInput);
      if (!login) {
        LOG_ERR("SUPPORT", "OOM: account screen");
        return;
      }
      startActivityForResult(std::move(login), [this](const ActivityResult&) { changePage(Page::Edit); });
      return;
    }
    case Action::Review:
      if (!bobocloud::status().bound) {
        notice = StrId::STR_SUPPORT_LOGIN_HINT;
        changePage(Page::Notice);
        return;
      }
      if (!capabilities.available) {  // the upload's request brings Wi-Fi up (net)
        notice = StrId::STR_SUPPORT_CHECK_HINT;
        changePage(Page::Notice);
        return;
      }
      if (description.empty()) {
        notice = StrId::STR_SUPPORT_DESCRIPTION_HINT;
        changePage(Page::Notice);
        return;
      }
      changePage(Page::Review);
      return;
    case Action::Continue:
      changePage(Page::Confirm);
      return;
    case Action::Submit:
      startWork(true);
      return;
    case Action::Cancel:
      consent.reset();
      if (task) {
        work->cancel.store(true);
        return;
      }
      changePage(Page::Edit);
      return;
    case Action::Back:
      changePage(Page::Edit);
      return;
    case Action::None:
      return;
  }
  rebuild();
  requestUpdate();
}
void SupportActivity::onBackButton() {
  if (task) {
    work->cancel.store(true);
    return;
  }
  if (page == Page::Edit) {
    finish();
    return;
  }
  consent.reset();
  changePage(Page::Edit);
}
void SupportActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  fui::ListProps props;
  props.items = rows;
  props.count = rowCount;
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  props.rowHeight = ui::pick(108, 136);
  props.rowPaddingY = ui::pick(10, 12);
  props.rowInset = ui::pick(20, 25);
  props.labelText = screen.theme().titleText;
  props.labelText.maxLines = 3;
  props.subtitleText = screen.theme().bodyText;
  props.subtitleText.maxLines = 8;
  props.valueText = screen.theme().bodyText;
  syncListViewport(screen, props);
  screen.list(props);
}
