#pragma once

#include <memory>
#include <string>

#include "activities/Activity.h"
#include "util/ButtonNavigator.h"

struct WeReadSkillCloudJob;

// The WeRead Skill API Key lives in BoBo Cloud (the user's weread-skill
// connection), never on the device.
// Manage (WeRead account page): whether the cloud has a key, with a QR code of
// the website page where it is entered or changed.
// Move: 2.3 and older kept the key on the device. After the update tick() puts
// this page over Home until the user moves that key to the cloud or deletes it
// (no Back, no "later"). The key is uploaded only after 迁移到云端 and wiped once
// the cloud answered (saved, unchanged, kept, or not accepted). A move that
// cannot finish now (not signed in to BoBo, offline) is retried by tick() once
// the device is bound and online; until then WeRead's Skill features ask for it.
class WeReadSkillCloudActivity final : public Activity {
 public:
  enum class Mode : uint8_t { Manage, Move };
  WeReadSkillCloudActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, Mode mode);
  ~WeReadSkillCloudActivity() override = default;

  // Main loop, cheap when no old key waits: shows the Move page over Home while
  // the user has not decided, retries a chosen move when bound and online.
  static void tick(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override;
  bool buffersInputDuringRender() const override { return true; }
  // The Move page is a system prompt, not part of 微信读书: shown over Home it
  // starts no WeRead session, so nothing holds Wi-Fi while it waits for an
  // answer (only the 迁移到云端 request takes a lease).
  bool isWeReadApp() const override { return mode_ != Mode::Move; }

 private:
  enum class State : uint8_t {
    Ask,
    Checking,
    Moving,
    NotBound,
    Offline,
    Failed,
    Refused,  // BoBo Cloud answered but did not take the key (503, 429)
    Missing,
    Ready,
    Moved,
    Kept,
    Invalid,
    Deleted
  };
  enum class Option : uint8_t { Move, Delete, SignIn, Wifi, Retry, Refresh, Done };

  void startJob(bool move);
  void finishJob();
  void chooseMove();
  void activate(Option option);
  int optionCount() const;
  Option optionAt(int index) const;
  const char* optionLabel(Option option) const;
  bool showsQr() const;
  bool canLeave() const;

  Mode mode_;
  State state_ = State::Checking;
  std::shared_ptr<WeReadSkillCloudJob> job_;
  std::string setupUrl_;
  std::string keyHint_;
  ButtonNavigator buttonNavigator_;
  int selected_ = 0;
  int menuTop_ = 0, rowHeight_ = 1;
  bool qrPainted_ = false;
};
