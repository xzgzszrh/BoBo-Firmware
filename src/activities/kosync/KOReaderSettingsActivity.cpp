#include "KOReaderSettingsActivity.h"

#include <KOReaderCredentialStore.h>
#include <Logging.h>
#include <Memory.h>

#include <utility>
#include <variant>

#include "KOReaderAuthActivity.h"
#include "reading/KOReaderSync.h"

namespace {
constexpr const char* kChevron = ">";
constexpr StrId kServerNames[] = {StrId::STR_KOSYNC_SERVER_CROSSPOINT, StrId::STR_KOSYNC_SERVER_KOREADER,
                                  StrId::STR_KOSYNC_SERVER_CUSTOM};
constexpr StrId kConflictNames[] = {StrId::STR_KOSYNC_CONFLICT_ASK, StrId::STR_KOSYNC_CONFLICT_CLOUD,
                                    StrId::STR_KOSYNC_CONFLICT_LOCAL};
// Shown in this order; DocumentMatchMethod values are FILENAME 0, BINARY 1.
constexpr StrId kMatchNames[] = {StrId::STR_KOSYNC_MATCH_BINARY, StrId::STR_KOSYNC_MATCH_FILENAME};

int matchIndex() { return KOREADER_STORE.getMatchMethod() == DocumentMatchMethod::BINARY ? 0 : 1; }
}  // namespace

KOReaderSettingsActivity::KOReaderSettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : KOReaderListActivity("KOReaderSettings", renderer, mappedInput) {}

void KOReaderSettingsActivity::onEnter() {
  KOREADER_STORE.ensureLoaded();
  UiListActivity::onEnter();
  refreshRows();
}

void KOReaderSettingsActivity::onExit() {
  popup_.dismiss();
  Activity::onExit();
}

void KOReaderSettingsActivity::render(RenderLock&& lock) {
  if (popup_.processRender(renderer, mappedInput)) return;
  UiListActivity::render(std::move(lock));
}

bool KOReaderSettingsActivity::handleCustomInput() {
  return popup_.handleInput(mappedInput, [this] { requestUpdate(); });
}

const char* KOReaderSettingsActivity::headerTitle() const { return tr(STR_KOSYNC_TITLE); }

void KOReaderSettingsActivity::fillRows() {
  const auto& s = KOREADER_STORE;
  const bool account = s.hasCredentials();

  Row server;
  server.kind = Server;
  server.label = tr(STR_KOSYNC_SERVER);
  server.subtitle = s.getServerKind() == KOReaderServer::CUSTOM
                        ? s.getServerUrl()
                        : std::string(I18N.get(kServerNames[static_cast<uint8_t>(s.getServerKind())]));
  server.value = kChevron;
  server.heading = tr(STR_KOSYNC_GROUP_ACCOUNT);
  addRow(std::move(server));

  Row user;
  user.kind = Username;
  user.label = tr(STR_KOSYNC_USERNAME);
  user.subtitle = s.getUsername().empty() ? std::string(tr(STR_NOT_SET)) : s.getUsername();
  user.value = kChevron;
  addRow(std::move(user));

  Row password;
  password.kind = Password;
  password.label = tr(STR_KOSYNC_PASSWORD);
  password.subtitle = s.getUserKey().empty() ? tr(STR_NOT_SET) : tr(STR_KOSYNC_PASSWORD_SET);
  password.value = kChevron;
  addRow(std::move(password));

  Row login;
  login.kind = Login;
  login.label = tr(STR_KOSYNC_LOGIN);
  login.subtitle = account ? tr(STR_KOSYNC_LOGIN_HINT) : tr(STR_KOSYNC_NEED_ACCOUNT);
  login.value = kChevron;
  login.enabled = account;
  addRow(std::move(login));

  Row reg;
  reg.kind = Register;
  reg.label = tr(STR_KOSYNC_REGISTER);
  reg.subtitle = account ? tr(STR_KOSYNC_REGISTER_HINT) : tr(STR_KOSYNC_NEED_ACCOUNT);
  reg.value = kChevron;
  reg.enabled = account;
  addRow(std::move(reg));

  Row autoSync;
  autoSync.kind = AutoSync;
  autoSync.label = tr(STR_KOSYNC_AUTO);
  autoSync.subtitle = tr(STR_KOSYNC_AUTO_HINT);
  autoSync.toggle = true;
  autoSync.checked = s.getAutoSync();
  autoSync.heading = tr(STR_KOSYNC_GROUP_SYNC);
  addRow(std::move(autoSync));

  Row conflict;
  conflict.kind = Conflict;
  conflict.label = tr(STR_KOSYNC_CONFLICT);
  conflict.subtitle = I18N.get(kConflictNames[static_cast<uint8_t>(s.getConflictPolicy()) % 3]);
  conflict.value = kChevron;
  addRow(std::move(conflict));

  Row match;
  match.kind = Match;
  match.label = tr(STR_KOSYNC_MATCH);
  match.subtitle = I18N.get(kMatchNames[matchIndex()]);
  match.value = kChevron;
  addRow(std::move(match));

  Row device;
  device.kind = DeviceName;
  device.label = tr(STR_KOSYNC_DEVICE_NAME);
  device.subtitle = s.getDeviceName();
  device.value = kChevron;
  addRow(std::move(device));

  Row last;
  last.kind = Last;
  last.label = tr(STR_KOSYNC_LAST);
  last.subtitle = koreaderLastSyncText();
  addRow(std::move(last));
}

void KOReaderSettingsActivity::saved() {
  if (!KOREADER_STORE.saveToFile()) LOG_ERR("KOS", "Could not save koreader.json");
  kosync::settingsChanged();
  refreshRows();
}

void KOReaderSettingsActivity::editText(const StrId title, const std::string& initial, const size_t maxLength,
                                        const InputType type, void (*apply)(const std::string&)) {
  auto keyboard = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, I18N.get(title), initial, maxLength,
                                                           type);
  if (!keyboard) {
    LOG_ERR("KOS", "OOM: keyboard");
    return;
  }
  startActivityForResult(std::move(keyboard), [this, apply](const ActivityResult& result) {
    if (!result.isCancelled && std::holds_alternative<KeyboardResult>(result.data)) {
      apply(std::get<KeyboardResult>(result.data).text);
      saved();
    } else {
      refreshRows();
    }
  });
}

void KOReaderSettingsActivity::chooseServer() {
  const int current = static_cast<int>(KOREADER_STORE.getServerKind());
  popup_.show(StrId::STR_KOSYNC_SERVER, kServerNames, 3, current, [this](const int index) {
    if (index == static_cast<int>(KOReaderServer::CUSTOM)) {
      const std::string& url = KOREADER_STORE.getServerUrl();
      const bool custom = KOREADER_STORE.getServerKind() == KOReaderServer::CUSTOM;
      editText(StrId::STR_KOSYNC_SERVER_URL, custom ? url : std::string("https://"),
               KOReaderCredentialStore::MAX_URL, InputType::Text, [](const std::string& text) {
                 const bool bare = text == "https://" || text == "http://";
                 KOREADER_STORE.setServerUrl(bare ? std::string() : text);
               });
      return;
    }
    KOREADER_STORE.setServerUrl(index == static_cast<int>(KOReaderServer::KOREADER)
                                    ? std::string(KOReaderCredentialStore::KOREADER_SERVER_URL)
                                    : std::string());
    saved();
  });
  requestUpdate();
}

void KOReaderSettingsActivity::chooseConflict() {
  popup_.show(StrId::STR_KOSYNC_CONFLICT, kConflictNames, 3,
              static_cast<int>(KOREADER_STORE.getConflictPolicy()) % 3, [this](const int index) {
                KOREADER_STORE.setConflictPolicy(static_cast<KOReaderConflictPolicy>(index));
                saved();
              });
  requestUpdate();
}

void KOReaderSettingsActivity::chooseMatch() {
  popup_.show(StrId::STR_KOSYNC_MATCH, kMatchNames, 2, matchIndex(), [this](const int index) {
    KOREADER_STORE.setMatchMethod(index == 0 ? DocumentMatchMethod::BINARY : DocumentMatchMethod::FILENAME);
    saved();
  });
  requestUpdate();
}

void KOReaderSettingsActivity::openAuth(const bool registerUser) {
  auto auth = makeUniqueNoThrow<KOReaderAuthActivity>(renderer, mappedInput, registerUser);
  if (!auth) {
    LOG_ERR("KOS", "OOM: auth screen");
    return;
  }
  startActivityForResult(std::move(auth), [this](const ActivityResult&) { refreshRows(); });
}

void KOReaderSettingsActivity::activateIndex(const int index) {
  app.clearTapFlash();
  const Row* row = rowAt(index);
  if (!row || popup_.isActive()) return;
  switch (row->kind) {
    case Server:
      chooseServer();
      return;
    case Username:
      editText(StrId::STR_KOSYNC_USERNAME, KOREADER_STORE.getUsername(), KOReaderCredentialStore::MAX_USERNAME,
               InputType::Text, [](const std::string& text) { KOREADER_STORE.setUsername(text); });
      return;
    case Password:
      // Only its MD5 is kept, so the field starts empty.
      editText(StrId::STR_KOSYNC_PASSWORD, std::string(), 64, InputType::Password,
               [](const std::string& text) { KOREADER_STORE.setPassword(text); });
      return;
    case Login:
    case Register:
      if (KOREADER_STORE.hasCredentials()) openAuth(row->kind == Register);
      return;
    case AutoSync:
      KOREADER_STORE.setAutoSync(!KOREADER_STORE.getAutoSync());
      saved();
      return;
    case Conflict:
      chooseConflict();
      return;
    case Match:
      chooseMatch();
      return;
    case DeviceName:
      editText(StrId::STR_KOSYNC_DEVICE_NAME, KOREADER_STORE.getDeviceName(),
               KOReaderCredentialStore::MAX_DEVICE_NAME, InputType::Text,
               [](const std::string& text) { KOREADER_STORE.setDeviceName(text); });
      return;
    case Last:
      refreshRows();
      return;
    default:
      return;
  }
}
