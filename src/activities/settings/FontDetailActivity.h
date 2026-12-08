#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "FontInstaller.h"
#include "activities/UiListActivity.h"
#include "fonts/FontCatalog.h"
#include "fonts/FontDownloadJob.h"

// One cloud-library family, copied out of the manifest for the detail page.
using FontDetailInfo = FontCatalogEntry;

// What the detail page did, read by the library list when it returns.
struct FontDetailOutcome {
  bool changed = false;   // installed, updated or deleted files
  bool selected = false;  // made it the reader font: leave the library too
};

// Detail page of one family: summary, license, files and size, character
// coverage, a sample drawn with the font itself once installed, and the
// actions 下载并使用 / 使用 / 更新 / 删除 (the system font has no 删除). The
// download (FontDownloadJob) goes to a staging folder, each file checked
// against the manifest's sha256, and replaces the
// installed copy only when every file verified; Back during it asks before
// cancelling and keeps what was installed. The transfer runs on a worker task
// (fonts/FontDownloadTask): the loop stays live, this page polls its progress.
class FontDetailActivity final : public UiListActivity {
 public:
  FontDetailActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, FontDetailInfo info,
                     FontDetailOutcome* outcome);

  void onEnter() override;
  void onExit() override;
  void render(RenderLock&&) override;
  // A download in flight (fonts/FontDownloadTask runs it off the main loop).
  bool preventAutoSleep() override { return downloading_; }
  // Full-speed passes only while a transfer is starting or running (the page polls its progress); a page left open
  // was a busy loop before (ESP32: yield() at 240 MHz, SiFli: 10 ms passes).
  bool skipLoopDelay() override { return downloading_ || startPending_; }

 private:
  enum class Action : uint8_t { DownloadUse, Use, Update, Delete };
  using Failure = FontDownloadJob::Failure;

  FontDetailInfo info_;
  FontDetailOutcome* outcome_;
  FontInstaller installer_;

  Action actions_[3] = {};
  int actionCount_ = 0;
  std::vector<freeink::ui::ListItem> rowItems_;
  void rebuildActions();

  // Info lines under the header, built once per state change.
  std::string infoText_;
  void rebuildInfo();
  Failure failure_ = Failure::None;

  // Sample face (installed families only) and where buildScreen put the box.
  int previewFontId_ = 0;
  freeink::ui::Rect sampleRect_{};

  // Transfer state, shared with the render task under RenderLock.
  bool downloading_ = false;
  bool installing_ = false;
  bool cancelPrompt_ = false;
  bool useAfter_ = false;
  uint32_t ticket_ = 0;           // fontdl job of the transfer
  bool startPending_ = false;     // a background style download stops first
  uint32_t startDeadlineMs_ = 0;
  uint32_t bytesDone_ = 0;  // bytes of the family received so far
  uint32_t startMs_ = 0;
  uint32_t lastPaintMs_ = 0;
  freeink::ui::Rect keepRect_{};
  freeink::ui::Rect stopRect_{};

  int listCount() const override { return actionCount_; }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  const char* headerTitle() const override;
  void drawFooter() override;

  bool handleCustomInput() override;
  void runAction(Action action);
  void download(bool useAfter);
  void startTransfer();
  // Every loop pass of the transfer: Back opens the cancel prompt, Confirm or
  // its button then cancels; repaints progress about once a second.
  void pollTransfer();
  void finishDownload(Failure failure);
  void useFont();
  void deleteFont();
  void loadPreview();
  void unloadPreview();
  void renderTransfer();
  bool isActiveFont() const;
};
