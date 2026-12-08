#pragma once

#include <cstdint>

#include "activities/Activity.h"

// The first-boot guide, one page per step:
// language, welcome, the AI key, capsules, apps as the AI's abilities, Wi-Fi
// and the BoBo account, the system font (标准版 required, 完整版 optional), the
// AI service, done. A tap, Confirm
// or Back moves between the steps; 跳过 or the last page's button ends the
// guide (marks it done and goes Home), and so does a long Back. The system-font
// step cannot be skipped: ending the guide without the font comes back to it
// (SystemFontActivity has the ways through: no card, offline install, and the
// developer skip). Onboarding.h starts it.
class OnboardingActivity final : public Activity {
 public:
  enum class Step : uint8_t { Language, Welcome, Key, Capsule, Apps, Connect, Fonts, Assistant, Done };

  // replay: opened by hand over another page; Back on its first step returns
  // to the page.
  OnboardingActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, Step first, bool replay);

  void onEnter() override;
  // The first-boot guide left by a long Back counts as skipped (not when the
  // device goes to sleep on it: it shows again after the wake).
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  // The AI key keeps its meaning (short press = chat, hold = capsule) on the
  // two pages that teach it; everywhere else the chrome input is off and the
  // key is the guide's Confirm.
  bool suppressesGlobalInput() const override { return step_ != Step::Key && step_ != Step::Capsule; }
  // The Home gesture does not leave the guide: 跳过 does.
  bool handleHomeGesture() override { return true; }

 private:
  Step step_;
  const Step first_;
  const bool replay_;
  bool firstFrame_ = true;
  int pendingRouteIndex_ = -1;  // Up/down previews; Confirm commits, Back and Skip discard.
  int focusIndex_ = 0;          // Button-board focus on Connect (0 Wi-Fi, 1 Account, 2 Next) and Fonts (0 Action, 1 Full).

  void go(Step next);
  void back();
  // The step's main button: the next page, or the end on the last one.
  void advance();
  // Marks the guide done and goes Home.
  void end();
  void handleTap(int x, int y);
  // Up/Down: the language, or the AI service.
  void move(int delta);
  void setLanguage(int index);
  // Choosing a provider is local; only the Connect step opens the account page.
  void setRoute(uint8_t route);
  void openWifi();
  void openAccount();
  // The system-font screen (download / offline install) for the ticked editions, then
  // on to the AI service.
  void openSystemFont();

 public:
  // The font page's state, read on the main loop (refreshFonts()) and drawn from it.
  struct FontsInfo {
    bool satisfied = false;  // sysfont::stepSatisfied()
    bool standard = false;   // 标准版 installed and verified
    bool full = false;       // 完整版 installed and verified
    uint32_t standardSize = 0;  // the Regular each edition downloads
    uint32_t fullSize = 0;
  };

 private:
  FontsInfo fonts_;
  // 完整版 ticked on the font page (标准版 is always ticked: it is required).
  bool wantFull_ = false;
  uint32_t fontInstalls_ = 0;  // sysfont::installCount() at the last refreshFonts()
  void refreshFonts();
  // The font page's button downloads: 标准版 is missing, or 完整版 is ticked and missing.
  bool fontsPending() const { return !fonts_.satisfied || (wantFull_ && !fonts_.full); }
};
