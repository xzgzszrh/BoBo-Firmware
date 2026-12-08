#include "AppDetailActivity.h"

#include <ArduinoJson.h>
#include <bobo/storage.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>

#include "BoBoVersion.h"
#include "AppUninstallActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "apps/AppGrants.h"
#include "apps/AppRegistry.h"
#include "apps/AppState.h"
#include "apps/CloudApps.h"
#include "components/UITheme.h"
#include "components/UiDensity.h"
#include "mcp/McpCatalog.h"
#include "util/PsramJson.h"

namespace fui = freeink::ui;

namespace {
constexpr size_t kManifestCap = 32 * 1024;
constexpr size_t kMaxValue = 1024;
// Description rows wrap; the list caps a label at 12 lines.
constexpr uint8_t kTextLines = 10;
constexpr size_t kMaxTextBytes = 900;

// At most maxBytes of text, cut on a UTF-8 character boundary.
std::string capped(const char* text, const size_t maxBytes) {
  std::string out(text ? text : "");
  if (out.size() <= maxBytes) return out;
  size_t len = maxBytes;
  while (len > 0 && (static_cast<uint8_t>(out[len]) & 0xC0) == 0x80) --len;
  out.resize(len);
  out += "…";
  return out;
}
}  // namespace

AppDetailActivity::AppDetailActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string appId)
    : UiListActivity("AppDetail", renderer, mappedInput), appId_(std::move(appId)) {}

void AppDetailActivity::onEnter() {
  load();
  UiListActivity::onEnter();
}

void AppDetailActivity::load() {
  settings_.clear();
  texts_.clear();
  rows_.clear();
  const apps::AppInfo* info = apps::registry().find(appId_);
  title_ = info ? info->label() : appId_;
  installed_ = info && info->installed();
  local_ = info && info->localInstall;
  mine_ = info && info->mineInstall;
  version_ = info ? info->version : std::string();
  const bool hasMcp = info && info->hasMcp;
  // Tools of mcp.json run in BoBo Cloud: their settings (keys, sign-in) are
  // filled in on the website, so the device lists the connection instead.
  cloud_ = hasMcp || (info && info->hasUi);
  size_t descriptions = 0;  // texts_ = descriptions, then feature lines

  if (info && !installed_) {
    // A built-in: its texts come with the firmware.
    const apps::BuiltinAbout about = apps::builtinAbout(info->id);
    const char* description = *about.description ? about.description : info->description.c_str();
    if (*description) texts_.emplace_back(description);
    descriptions = texts_.size();
    for (int i = 0; i < about.featureCount; ++i) texts_.push_back(std::string("· ") + about.features[i]);
    char version[48];
    snprintf(version, sizeof(version), tr(STR_STORE3_BUILTIN_VERSION_FMT), BOBO_FIRMWARE_VERSION);
    version_ = version;
    cloud_ = false;
  } else if (installed_) {
    std::string text;
    JsonDocument doc(psramJson());
    if (bobo::storage::readFileToString("APPS", apps::appFile(appId_, "app.json"), kManifestCap, text) &&
        !deserializeJson(doc, text)) {
      const char* description = doc["description"] | "";
      const char* details = doc["details"] | "";
      if (*description) texts_.push_back(capped(description, kMaxTextBytes));
      if (*details) texts_.push_back(capped(details, kMaxTextBytes));
      descriptions = texts_.size();
      for (JsonVariantConst feature : doc["features"].as<JsonArrayConst>()) {
        if (texts_.size() >= kMaxTexts) break;
        const char* line = feature | "";
        if (*line) texts_.push_back("· " + capped(line, 240));
      }
      for (JsonObjectConst s : doc["settings"].as<JsonArrayConst>()) {
        if (cloud_ || settings_.size() >= kMaxSettings) break;
        Setting setting;
        setting.key = s["key"] | "";
        if (setting.key.empty()) continue;
        setting.label = s["label"] | setting.key.c_str();
        setting.hint = s["hint"] | "";
        setting.secret = s["secret"] | false;
        settings_.push_back(std::move(setting));
      }
    } else if (info && !info->description.empty()) {
      texts_.push_back(capped(info->description.c_str(), kMaxTextBytes));
      descriptions = texts_.size();
    }
  }
  if (cloud_) {
    const apps::cloud::SnapshotPtr snapshot = apps::cloud::cached();
    const apps::cloud::Connection* conn = snapshot ? snapshot->forApp(appId_) : nullptr;
    cloudStatus_ = !snapshot ? tr(STR_CLOUD_STATUS_UNKNOWN)
                   : conn    ? apps::cloud::statusText(conn->status)
                             : apps::cloud::statusText(apps::cloud::Status::Missing);
  }

  rows_.reserve(kMaxRows);
  for (size_t i = 0; i < texts_.size() && i < kMaxTexts; ++i)
    rows_.push_back(Row{i < descriptions ? RowKind::Text : RowKind::Feature, static_cast<int16_t>(i)});
  for (size_t i = 0; i < settings_.size(); ++i) rows_.push_back(Row{RowKind::Setting, static_cast<int16_t>(i)});
  // 权限 (API 8): every known permission app.json declares, switchable one by one.
  if (installed_) {
    const uint32_t declared = apps::perms::declared(appId_);
    for (int i = 0; i < apps::perms::kCount && i < kMaxPermissionRows; ++i)
      if (declared & apps::perms::table()[i].bit) rows_.push_back(Row{RowKind::Permission, static_cast<int16_t>(i)});
  }
  if (installed_) rows_.push_back(Row{RowKind::Cloud, 0});
  rows_.push_back(Row{RowKind::Version, 0});
  if (installed_) rows_.push_back(Row{RowKind::Source, 0});
  if (installed_) rows_.push_back(Row{RowKind::Uninstall, 0});
}

int AppDetailActivity::listCount() const { return static_cast<int>(rows_.size()); }

void AppDetailActivity::activateIndex(const int index) {
  app.clearTapFlash();
  if (index < 0 || index >= static_cast<int>(rows_.size())) return;
  const Row& row = rows_[index];
  if (row.kind == RowKind::Setting)
    editSetting(static_cast<size_t>(row.index));
  else if (row.kind == RowKind::Permission)
    togglePermission(row.index);
  else if (row.kind == RowKind::Uninstall)
    confirmUninstall();
}

void AppDetailActivity::togglePermission(const int bitIndex) {
  if (bitIndex < 0 || bitIndex >= apps::perms::kCount) return;
  const uint32_t bit = apps::perms::table()[bitIndex].bit;
  const bool on = !(apps::perms::switchedOff(appId_) & bit);
  // Read live by every check (a reading engine switched off leaves 设置 › 阅读引擎's choices at once).
  apps::perms::setOn(appId_, bit, !on);
  requestUpdate();
}

void AppDetailActivity::editSetting(const size_t index) {
  const Setting& setting = settings_[index];
  std::string current;
  apps::getState(appId_, setting.key.c_str(), current);
  auto keyboard = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, setting.label, current, kMaxValue,
                                                           setting.secret ? InputType::Password : InputType::Text);
  if (!keyboard) return;
  const std::string key = setting.key;
  startActivityForResult(std::move(keyboard), [this, key](const ActivityResult& result) {
    if (!result.isCancelled) {
      apps::setState(appId_, key.c_str(), std::get<KeyboardResult>(result.data).text);
      // Credentials decide what a remote MCP server lists: fetch it again.
      mcp::forgetRemoteTools(appId_);
    }
    requestUpdate();
  });
}

void AppDetailActivity::confirmUninstall() {
  auto confirm = makeUniqueNoThrow<AppUninstallActivity>(renderer, mappedInput, appId_, title_.c_str());
  if (!confirm) return;
  startActivityForResult(std::move(confirm), [this](const ActivityResult& result) {
    if (result.isCancelled) {
      requestUpdate();
      return;
    }
    finish();
  });
}

void AppDetailActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  JsonDocument state(psramJson());
  if (!settings_.empty()) apps::loadState(appId_, state);

  const int count = std::min(listCount(), kMaxRows);
  for (int i = 0; i < count; ++i) {
    const Row& row = rows_[i];
    rowValues_[i].clear();
    switch (row.kind) {
      case RowKind::Text:
      case RowKind::Feature:
        rowLabels_[i] = texts_[row.index];
        break;
      case RowKind::Setting: {
        const Setting& setting = settings_[row.index];
        const char* value = state[setting.key] | "";
        rowLabels_[i] = setting.label;
        if (!value[0])
          rowValues_[i] = setting.hint.empty() ? tr(STR_NOT_SET) : setting.hint;
        else
          rowValues_[i] = setting.secret ? "******" : value;
        break;
      }
      case RowKind::Permission: {
        const uint32_t bit = apps::perms::table()[row.index].bit;
        rowLabels_[i] = I18N.get(apps::perms::label(bit));
        rowValues_[i] = (apps::perms::switchedOff(appId_) & bit) ? tr(STR_STATE_OFF) : tr(STR_STATE_ON);
        break;
      }
      case RowKind::Cloud:
        rowLabels_[i] = cloud_ ? tr(STR_CLOUD_CONNECTION) : tr(STR_APP_AI_TOOLS);
        rowValues_[i] = cloud_ ? cloudStatus_ : std::string(tr(STR_APP_AI_TOOLS_NONE));
        break;
      case RowKind::Version:
        rowLabels_[i] = tr(STR_APP_VERSION);
        rowValues_[i] = version_;
        break;
      case RowKind::Source:
        rowLabels_[i] = tr(STR_APP_SOURCE);
        rowValues_[i] = local_  ? tr(STR_APP_SOURCE_LOCAL)
                        : mine_ ? tr(STR_APP_SOURCE_MINE)
                                : tr(STR_APP_SOURCE_STORE);
        break;
      case RowKind::Uninstall:
        rowLabels_[i] = tr(STR_APP_UNINSTALL);
        break;
    }
    rowItems_[i].label = rowLabels_[i].c_str();
    rowItems_[i].value = rowValues_[i].empty() ? nullptr : rowValues_[i].c_str();
    rowItems_[i].actionValue = static_cast<int16_t>(i);
  }

  fui::ListProps props;
  props.items = rowItems_;
  props.count = static_cast<uint16_t>(count);
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  props.valueInset = ui::pick(8, 10);
  props.labelText = screen.theme().smallText;
  props.labelText.maxLines = kTextLines;
  syncListViewport(screen, props);
  screen.list(props);
}
