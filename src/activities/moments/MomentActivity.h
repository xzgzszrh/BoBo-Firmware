#pragma once

#include <cstdint>
#include <string>

#include "activities/Activity.h"
#include "components/themes/BaseTheme.h"
#include "moments/MomentStore.h"

// One 瞬间 (moments/MomentStore.h): its photo on top (a tap on it shows the next
// one), then the narration: holding the AI key records it (or records it
// again), like a capsule, and it stays on the device. Below, 发给 AI，记成手账,
// 再拍一张 and 删除; once sent, where the send is (等待上传, 已记入手账).
class MomentActivity final : public Activity {
 public:
  MomentActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string id)
      : Activity("Moment", renderer, mappedInput), id_(std::move(id)) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return stage_ != Stage::Idle; }
  // The AI key records the narration here, not the voice chat or a capsule.
  bool suppressesGlobalInput() const override { return true; }

 private:
  enum class Stage : uint8_t { Idle, Armed, Recording, Saving };
  struct Layout {
    Rect box, send, add, remove;
    int dotsY, narrationY, statusY;
  };
  Layout layout() const;
  void reload();
  void ensurePreview();
  void notice(const char* text);
  void armed(uint32_t now);
  void recording(uint32_t now);
  void saving(uint32_t now);
  void onTap(int x, int y);
  void startNarration();
  void send();
  void addPhoto();
  void confirmRemove();
  void drawBubble() const;

  const std::string id_;
  moments::Moment moment_;
  bool loaded_ = false;
  int photo_ = 1;  // the one shown, 1 .. photos
  Stage stage_ = Stage::Idle;
  uint32_t stageAt_ = 0;
  bool prewarmed_ = false;
  bool readyBuzzed_ = false;
  uint32_t bubbleMs_ = 0;
  const char* notice_ = nullptr;
  uint32_t noticeAt_ = 0;
  int mark_ = 0;
};
