#pragma once

#include <cstdint>
#include <vector>

#include "activities/Activity.h"
#include "components/themes/BaseTheme.h"
#include "pomodoro/Pomodoro.h"

// 番茄钟, a built-in app: the minutes left inside a 60-tick dial, the phase and
// round, 开始 / 暂停 / 继续 / 结束 / 跳过, today's rounds, and a settings
// screen (the three lengths, the cycle, auto-start, vibration). The timer
// itself is pomodoro:: and keeps running when the app closes. The page redraws
// once a minute (a FAST refresh only repaints what changed) and on every state
// change, never per second.
class PomodoroActivity final : public Activity {
 public:
  PomodoroActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  // Taps landing during a render replay afterwards; loop() then runs under the
  // render lock, so it reads buttons_ safely.
  bool buffersInputDuringRender() const override { return true; }
  // Sleeping with the app open shows its face: the minutes left, the phase
  // and when it ends (专注中 · 18:25 结束), or the idle dial; no controls.
  LockScreen lockScreen() const override { return LockScreen::custom(&PomodoroActivity::drawLockScreen); }
  static void drawLockScreen(const GfxRenderer& renderer);

 private:
  enum class Screen : uint8_t { Main, Settings };
  enum class Action : uint8_t { None, Start, Pause, Resume, Stop, Skip, OpenSettings, Dec, Inc, Toggle };
  // A touch / cursor target of the last draw; row: the settings row it edits.
  struct Target {
    Rect rect;
    Action action = Action::None;
    int row = -1;
  };

  void drawMain(const pomodoro::Snapshot& p);
  void drawSettings();
  void drawDial(int cx, int cy, int d, const pomodoro::Snapshot& p);
  // Pills centred on a line; returns their bottom.
  int pillRow(int y, const char* const* labels, const bool* solid, const Action* actions, int count);
  void addTarget(const Rect& rect, Action action, int row = -1);
  void act(const Target& target);
  void stepSetting(int row, int direction);
  void leaveSettings();

  Screen screen_ = Screen::Main;
  pomodoro::Settings edit_;  // the settings screen's working copy, saved on leaving it
  bool editDirty_ = false;
  std::vector<Target> targets_;
  int selected_ = 0;  // button boards: the target under the cursor
  // What the last draw showed: a new generation or minute redraws.
  uint32_t drawnGen_ = 0;
  uint32_t drawnMinutes_ = UINT32_MAX;
  bool redrawQueued_ = false;
};
