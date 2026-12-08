#pragma once

#include <HalMemory.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "activities/Activity.h"
#include "components/themes/BaseTheme.h"

namespace voice {
struct Snapshot;
}

// The AI conversation overlay: a
// floating dialog card under the status strip holding only the dialog (provider
// and mic state, the user's words, the AI's reply, the end hint; the to-do the
// answer created with 撤销, or the error's two pills) and the pet floating over
// the page in the lower area (expression from the reply, listen/think/talk from
// the phase, blink while idle, squash -> jump when affection is gained - only with
// BOBO_PET_HOME). The page underneath stays as it was. Opened by the AI key's tap
// (2.6), the pet page's mic (BOBO_PET_HOME) or settings.
// While the AI thinks or talks the key interrupts it (the microphone listens
// again); otherwise the key, Back or a tap outside the card ends the chat.
class AiAssistantActivity final : public Activity {
 public:
  // Where the chat was opened from. Pet: the pet page's explicit 对话 (S8,
  // BOBO_PET_HOME); Key: the AI key's tap (2.6). The
  // first BoBo chat from either asks once whether BoBo may use the reading
  // habits (agent::shouldAskHabits) before it starts.
  enum class Entry : uint8_t { Default, Pet, Key };
  AiAssistantActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, Entry entry = Entry::Default)
      : Activity("AiAssistant", renderer, mappedInput), entry_(entry) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override;
  bool handleHomeGesture() override;
  bool allowsArcMenu() const override { return false; }  // the conversation is what the menu opens

  // The AI key (Confirm) while this sheet is current: interrupts a reply, or
  // ends the chat. ActivityManager routes it here, also when the sheet was
  // closing and its pop was dropped (the sheet then opens again).
  void onVoiceKey();

 private:
  // Where the frame on screen put its tap targets. render() writes it under the
  // render lock; loop() copies it under the same lock.
  struct Targets {
    Rect sheet;
    Rect undo;     // 撤销 on the result card
    Rect primary;  // the error's first pill: 连接 Wi-Fi (wifi) or 重试
    Rect dismiss;  // the error's 关闭
    bool wifi = false;
    char card[40] = {};  // the result card's row
  };

  void close();
  // The assistant thinks or speaks now.
  bool replyLive() const;
  // Cuts off a reply being thought or spoken (the AI key, a tap: aitap::route); false when there is none.
  bool interruptReply();
  // A2: the gateway's bobo.context into the account's consent book (SD, main task).
  void takeContextAck();
  const Entry entry_;
  bool askPending_ = false;  // the one-time question opens from loop(), not onEnter()
  void askHabits();
  void startSession();
  // Side volume keys during the chat; the level is saved when the overlay closes.
  void adjustVolume(int step);
  void openWifi();
  // The first frame keeps a copy of the page underneath (PSRAM); later frames start from it.
  void restoreUnderlay();

  HalMemory::PsramBuffer underlay_;
  size_t underlaySize_ = 0;
#if __has_include("pet/PetArt.h") && __has_include("pet/PetStore.h")
  // The render task sees just these bytes, never pet storage or its timers.
  std::atomic<uint8_t> petFace_{0};
  std::atomic<uint8_t> petLevel_{0};
  std::atomic<uint8_t> petForm_{0};  // pet::evolution::kForms index (cloud-assigned)
  enum class PetAnim : uint8_t { None, Blink, Squash, Jump };
  std::atomic<PetAnim> petAnim_{PetAnim::None};
  uint32_t petAccount_ = 0;
  uint32_t petRevision_ = 0;       // pet::ledgerRevision() seen: a change = affection gained
  uint32_t activityRevision_ = 0;  // assistant revision seen: conversation activity
  uint32_t lastActivityAt_ = 0;    // idle animation stops 30 s after this
  uint32_t nextBlinkAt_ = 0;
  uint32_t animAt_ = 0;
#endif
  bool volumeChanged_ = false;
  uint32_t renderedRevision_ = UINT32_MAX;
  uint32_t lastRenderAt_ = 0;
  uint32_t endedAt_ = 0;
  Targets targets_;
  bool closing_ = false;
  // The frame on screen was in a reply (the AI was thinking or talking).
  std::atomic<bool> liveShown_{false};
};
