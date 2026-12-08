#include "BluetoothSettingsActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>
#include <bobo/log.h>
#include <cstddef>
#include <cstdint>
#include <string>
#include <tuple>
#include <utility>
#include <Memory.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "BluetoothScanActivity.h"
#include "BluetoothSpeakerActivity.h"
#include "CrossPointSettings.h"
#include "SettingsList.h"
#include "activities/util/IntervalSelectionActivity.h"
#include "ai/VoiceAudio.h"
#include "audio/BluetoothAudio.h"
#include "components/UITheme.h"
#include "components/UiAppHelpers.h"
#include "components/UiDensity.h"

namespace fui = freeink::ui;

namespace {
// What a remembered headset's row says under its name.
const char* headsetState(const bt::Device& device) {
  bt::Device current;
  bt::currentDevice(current);
  if (strcmp(current.addr, device.addr) != 0) return tr(STR_BT_STATE_TAP);
  if (bt::headsetConnected()) return tr(STR_BT_STATE_CONNECTED);
  if (bt::link() == bt::Link::Connecting) return tr(STR_BT_STATE_CONNECTING);
  return tr(STR_BT_STATE_TAP);
}
}  // namespace

BluetoothSettingsActivity::BluetoothSettingsActivity(GfxRenderer& renderer, MappedInputManager& input)
    : UiListActivity("BluetoothSettings", renderer, input, /*wantsTouchLongPress=*/true) {}

void BluetoothSettingsActivity::onEnter() {
  settings_ = settingsForPage(SettingPage::Bluetooth);
  rebuildRows();
  seenRevision_ = bt::revision();
  UiListActivity::onEnter();
}

void BluetoothSettingsActivity::onExit() {
  popup_.dismiss();
  Activity::onExit();
}

void BluetoothSettingsActivity::rebuildRows() {
  rows_.clear();
  const int headsets = bt::rememberedCount();
  for (int i = 0; i < headsets; ++i) rows_.push_back(Row{Kind::Headset, i});
  rows_.push_back(Row{Kind::Add, 0});
  rows_.push_back(Row{Kind::Speaker, 0});
  for (int i = 0; i < static_cast<int>(settings_.size()); ++i) rows_.push_back(Row{Kind::Setting, i});
  rows_.push_back(Row{Kind::Volume, 0});
  labels_.assign(rows_.size(), std::string());
  subtitles_.assign(rows_.size(), std::string());
  items_.assign(rows_.size(), fui::ListItem{});
  if (nav.selected.load() >= listCount()) nav.selected = std::max(0, listCount() - 1);
}

void BluetoothSettingsActivity::loop() {
  // Follow the service: a connect finishing, a headset remembered or forgotten.
  const uint32_t revision = bt::revision();
  if (revision != seenRevision_) {
    seenRevision_ = revision;
    if (bt::rememberedCount() != static_cast<int>(std::count_if(
                                     rows_.begin(), rows_.end(), [](const Row& r) { return r.kind == Kind::Headset; })))
      rebuildRows();
    requestUpdate();
  }
  UiListActivity::loop();
}

bool BluetoothSettingsActivity::handleCustomInput() {
  return popup_.handleInput(mappedInput, [this] { requestUpdate(); });
}

void BluetoothSettingsActivity::toggleHeadset(const int slot) {
  bt::Device device;
  if (!bt::remembered(slot, device)) return;
  bt::Device current;
  bt::currentDevice(current);
  const bool mine = strcmp(current.addr, device.addr) == 0;
  if (mine && bt::link() != bt::Link::Idle) {
    bt::disconnect();
  } else {
    bt::connect(device);
  }
  requestUpdate();
}

void BluetoothSettingsActivity::activateIndex(const int index) {
  if (popup_.isActive() || index < 0 || index >= listCount()) return;
  nav.selected = index;
  const Row row = rows_[index];
  auto& r = renderer;
  auto& in = mappedInput;
  switch (row.kind) {
    case Kind::Headset:
      toggleHeadset(row.index);
      break;
    case Kind::Add: {
      app.clearTapFlash();
      auto scan = makeUniqueNoThrow<BluetoothScanActivity>(r, in);
      if (scan)
        startActivityForResult(std::move(scan), [this](const ActivityResult&) {
          rebuildRows();
          requestUpdate();
        });
      break;
    }
    case Kind::Speaker: {
      app.clearTapFlash();
      auto speaker = makeUniqueNoThrow<BluetoothSpeakerActivity>(r, in);
      if (speaker) startActivityForResult(std::move(speaker), [this](const ActivityResult&) { requestUpdate(); });
      break;
    }
    case Kind::Setting: {
      const auto& s = settings_[row.index];
      if (s.valuePtr) {
        SETTINGS.*(s.valuePtr) = SETTINGS.*(s.valuePtr) ? 0 : 1;
        SETTINGS.saveToFile();
      }
      break;
    }
    case Kind::Volume:
      app.clearTapFlash();
      openVolume();
      break;
  }
  requestUpdate();
}

void BluetoothSettingsActivity::onRowLongPress(const int index) {
  if (index < 0 || index >= listCount() || rows_[index].kind != Kind::Headset) return;
  bt::Device device;
  if (!bt::remembered(rows_[index].index, device)) return;
  bt::Device current;
  bt::currentDevice(current);
  const bool live = strcmp(current.addr, device.addr) == 0 && bt::link() != bt::Link::Idle;
  const char* options[] = {live ? tr(STR_BT_DISCONNECT) : tr(STR_BT_CONNECT), tr(STR_BT_FORGET), tr(STR_CANCEL)};
  const int slot = rows_[index].index;
  const std::string addr = device.addr;
  popup_.show(device.name[0] ? device.name : device.addr, options, 3, -1, [this, slot, addr](const int choice) {
    if (choice == 0) toggleHeadset(slot);
    if (choice == 1) {
      bt::forget(addr.c_str());
      rebuildRows();
    }
    requestUpdate();
  });
  requestUpdate();
}

void BluetoothSettingsActivity::openVolume() {
  auto dialog = makeUniqueNoThrow<IntervalSelectionActivity>(
      renderer, mappedInput, "SettingValue", StrId::STR_SPEAKER_VOLUME, voice::outputVolume(), 0, 100, 5, 20,
      StrId::STR_SET3_PERCENT_FMT, false, StrId::STR_NONE_OPT);
  if (!dialog) {
    LOG_ERR("BT", "OOM: volume dialog");
    return;
  }
  startActivityForResult(std::move(dialog), [this](const ActivityResult& result) {
    if (!result.isCancelled) {
      voice::setSpeakerVolume(std::get<IntervalResult>(result.data).value);
      SETTINGS.saveToFile();
    }
    requestUpdate();
  });
}

void BluetoothSettingsActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  char line[64];
  for (size_t i = 0; i < rows_.size(); ++i) {
    const Row& row = rows_[i];
    auto& item = items_[i];
    item = fui::ListItem{};
    item.actionValue = static_cast<int16_t>(i);
    item.value = ">";
    switch (row.kind) {
      case Kind::Headset: {
        bt::Device device;
        bt::remembered(row.index, device);
        labels_[i] = device.name[0] ? device.name : device.addr;
        subtitles_[i] = headsetState(device);
        item.value = nullptr;
        break;
      }
      case Kind::Add:
        labels_[i] = tr(STR_BT_ADD_HEADSET);
        subtitles_[i] = tr(STR_BT_ADD_HINT);
        break;
      case Kind::Speaker:
        labels_[i] = tr(STR_BT_SPEAKER_MODE);
        subtitles_[i] = tr(STR_BT_SPEAKER_MODE_HINT);
        break;
      case Kind::Setting: {
        const auto& s = settings_[row.index];
        labels_[i] = I18N.get(s.nameId);
        subtitles_[i] = s.hintId != StrId::STR_NONE_OPT ? I18N.get(s.hintId) : "";
        if (s.valuePtr) GUI.setCheckboxRow(item, SETTINGS.*(s.valuePtr) != 0);
        break;
      }
      case Kind::Volume:
        labels_[i] = tr(STR_SPEAKER_VOLUME);
        snprintf(line, sizeof(line), tr(STR_SET3_PERCENT_FMT), static_cast<unsigned>(voice::outputVolume()));
        subtitles_[i] = line;
        break;
    }
    item.label = labels_[i].c_str();
    item.subtitle = subtitles_[i].empty() ? nullptr : subtitles_[i].c_str();
  }

  // The settings pages' row style (SettingsActivity::buildScreen).
  fui::ListProps props;
  props.items = items_.data();
  props.count = static_cast<uint16_t>(items_.size());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch | fui::InputLongPress;
  props.valueInset = ui::pick(8, 10);
  props.labelText = screen.theme().titleText;
  props.labelText.maxLines = 2;
  props.labelText.bold = true;
  props.rowHeight = ui::pick(92, 116);
  props.rowPaddingY = ui::pick(10, 12);
  props.rowGap = 0;
  props.rowInset = ui::pick(24, 30);
  props.sidePadding = ui::pick(4, 6);
  props.rowRadius = 0;
  props.rowStyles = fui::selectedPlainListRowStyles();
  props.separatorPaint = fui::Paint::solid(fui::Color::Black);
  props.subtitleText = screen.theme().bodyText;
  props.subtitleText.maxLines = 1;
  props.valueText = screen.theme().bodyText;
  syncListViewport(screen, props);
  if (mappedInput.hasTouch()) {
    props.selectedIndex = -1;
    activeNav().followPending = false;
  }
  applyThemeListToggles(props, true);
  navList(screen, props);
}

const char* BluetoothSettingsActivity::headerTitle() const { return tr(STR_BT_SETTINGS_TITLE); }

void BluetoothSettingsActivity::render(RenderLock&& lock) {
  if (popup_.processRender(renderer, mappedInput)) return;
  UiListActivity::render(std::move(lock));
}
