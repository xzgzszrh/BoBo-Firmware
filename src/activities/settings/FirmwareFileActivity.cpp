#include "FirmwareFileActivity.h"

#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <Memory.h>
#include <Utf8.h>

#include <algorithm>

#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "components/UiAppHelpers.h"
#include "fontIds.h"

namespace fui = freeink::ui;

namespace {
constexpr size_t NAME_BUFFER_SIZE = 500;
}  // namespace

void FirmwareFileActivity::loadFiles() {
  files.clear();
  auto root = bobo::storage::open(basepath.c_str());
  if (!root || !root.isDirectory() || !fileNameBuffer) return;
  root.rewindDirectory();
  for (auto file = root.openNextFile(); file; file = root.openNextFile()) {
    file.getName(fileNameBuffer.get(), NAME_BUFFER_SIZE);
    if (fileNameBuffer[0] == '.' || strcmp(fileNameBuffer.get(), "System Volume Information") == 0) continue;
    if (file.isDirectory()) {
      files.emplace_back(std::string(fileNameBuffer.get()) + "/");
    } else if (FsHelpers::checkFileExtension(std::string_view{fileNameBuffer.get()}, ".bin")) {
      files.emplace_back(fileNameBuffer.get());
    }
  }
  root.close();
  FsHelpers::sortFileList(files);
}

void FirmwareFileActivity::provideRow(void* ctx, const uint16_t index, fui::ListItem& item) {
  auto* self = static_cast<FirmwareFileActivity*>(ctx);
  if (index >= self->files.size()) return;
  const std::string& entry = self->files[index];
  const bool isDirectory = entry.back() == '/';
  snprintf(self->rowNameBuf, sizeof(self->rowNameBuf), "%.*s",
           static_cast<int>(isDirectory ? entry.size() - 1 : entry.size()), entry.c_str());
  utf8ComposeNfcInPlace(self->rowNameBuf);
  item.label = self->rowNameBuf;
  item.icon = listIconFor(isDirectory ? UIIcon::Folder : UIIcon::File);
  item.actionValue = static_cast<int16_t>(index);
}

void FirmwareFileActivity::onEnter() {
  UiListActivity::onEnter();
  fileNameBuffer = makeUniqueNoThrow<char[]>(NAME_BUFFER_SIZE);
  if (!fileNameBuffer) LOG_ERR("FW", "OOM: name buffer");
  loadFiles();
}

void FirmwareFileActivity::onExit() {
  Activity::onExit();
  files.clear();
  fileNameBuffer.reset();
}

void FirmwareFileActivity::activateIndex(const int) {
  app.clearTapFlash();
  activateSelected();
}

void FirmwareFileActivity::activateSelected() {
  if (nav.selected < 0 || nav.selected >= listCount()) return;
  const std::string entry = files[nav.selected];
  std::string dir = basepath;
  if (dir.back() != '/') dir += "/";
  if (entry.back() != '/') {
    ActivityResult res{FilePathResult{dir + entry}};
    res.isCancelled = false;
    setResult(std::move(res));
    finish();
    return;
  }
  {
    // buildScreen() reads basepath and `files` on the render task.
    RenderLock lock(*this);
    basepath = dir + entry.substr(0, entry.size() - 1);
    loadFiles();
    nav.selected = 0;
    nav.top = 0;
  }
  requestUpdate();
}

bool FirmwareFileActivity::handleButtons() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    activateSelected();
    return true;
  }
  if (!mappedInput.wasReleased(MappedInputManager::Button::Back)) return false;
  if (basepath == "/") {
    ActivityResult res;
    res.isCancelled = true;
    setResult(std::move(res));
    finish();
    return true;
  }
  {
    RenderLock lock(*this);
    const std::string dirName = basepath.substr(basepath.find_last_of('/') + 1) + "/";
    basepath.erase(basepath.find_last_of('/'));
    if (basepath.empty()) basepath = "/";
    loadFiles();
    const auto it = std::find(files.begin(), files.end(), dirName);
    nav.selected = it != files.end() ? static_cast<int>(it - files.begin()) : 0;
    nav.top = 0;
    nav.follow(listCount());
  }
  requestUpdate();
  return true;
}

void FirmwareFileActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));
  if (files.empty()) {
    screen.centeredText(tr(STR_NO_BIN_FILES), screen.theme().bodyText);
    return;
  }
  fui::ListProps props;
  props.rowProvider = &FirmwareFileActivity::provideRow;
  props.rowProviderCtx = this;
  props.count = static_cast<uint16_t>(files.size());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  fui::TextStyle label = screen.theme().smallText;
  label.maxLines = 2;
  props.labelText = label;
  syncListViewport(screen, props);
  screen.list(props);
}

void FirmwareFileActivity::drawChrome() {
  const auto& metrics = UITheme::getInstance().getMetrics();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, renderer.getScreenWidth(), metrics.headerHeight},
                 tr(STR_SELECT_FIRMWARE_FILE));
}

void FirmwareFileActivity::drawFooter() {
  const bool selectingFile = nav.selected >= 0 && nav.selected < listCount() && files[nav.selected].back() != '/';
  const char* confirmLabel = files.empty() ? "" : (selectingFile ? tr(STR_SELECT) : tr(STR_OPEN));
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), confirmLabel, files.empty() ? "" : tr(STR_DIR_UP),
                                            files.empty() ? "" : tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}
