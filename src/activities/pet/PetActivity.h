#pragma once

#include "activities/Activity.h"
#include "pet/PetFace.h"

class PetActivity final : public Activity {
 public:
  PetActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool suppressesGlobalInput() const override { return true; }  // Confirm operates the focused icon.
  bool buffersInputDuringRender() const override { return true; }
  bool capturesScreenLongPress() const override { return false; }

 private:
  enum Tool : uint8_t { Pat, Preview, Voice, ToolCount };
  enum class Notice : uint8_t { Hint, Saved, Already, Clock, CardError, OpenFailed };
  struct View {
    uint32_t affection = 0;
    uint8_t level = 0;     // cloud-confirmed
    bool pending = false;  // eligible for more: waiting for the cloud
    uint8_t form = 0;      // pet::evolution::kForms index
    bool hasStats = false;
    pet::Face face = pet::Face::Neutral;
    Tool focus = Pat;
    Notice notice = Notice::Hint;
    bool operator==(const View&) const = default;
  } view;
  pet::Face preview = pet::Face::Neutral;
  uint32_t generation = 0;  // bobocloud::ownerEpoch() of the shown snapshot
  uint32_t revision = 0;    // pet::ledgerRevision() of the shown snapshot
  bool reload = true;

  void readStore(bool pat);
  bool openVoice();
  void drawPage();  // into the framebuffer, no refresh
  const char* noticeText() const;
};
