#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "activities/UiListActivity.h"
#include "agent/AgentContext.h"
#include "ai/AiProviderSettings.h"

class AiSettingsActivity final : public UiListActivity {
 public:
  enum class Page { Providers, Xiaozhi, BoBo };
  AiSettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, Page page = Page::Providers);
  void onEnter() override;
  void loop() override;

 private:
  struct Query;
  // A2: ConsentReading / ConsentMemory / ConsentClear are the account's
  // permissions for the BoBo conversation (agent::Purpose), local first.
  enum class Action {
    Info,
    Start,
    Enable,
    Configure,
    Barge,
    SignIn,
    Refresh,
    Service,
    Voice,
    Search,
    ConsentReading,
    ConsentMemory,
    ConsentClear
  };
  struct Row {
    Action action;
    std::string label, subtitle, value;
    const char* heading;
    int arg;
    bool enabled = true;
    bool checked = false;  // a consent toggle's state
  };
  void rebuildRows();
  // A2, BoBo page: rows_ under the render lock; the views were read before it.
  void addConsentRows(const agent::ConsentView& reading, const agent::ConsentView& memory);
  std::string habitPreview_;  // A2: the projection as it would be sent now
  void readAccount();
  void refresh();  // Only on the explicit network action.
  void openVoicePicker();
  int listCount() const override { return static_cast<int>(items_.size()); }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  const char* headerTitle() const override;
  void drawFooter() override;  // Plus the switch-to-Xiaozhi toast while it is up

  const Page page_;
  std::vector<Row> rows_;
  std::vector<freeink::ui::ListItem> items_;
  voice::settings::AccountScope scope_;
  bool bound_ = false;
  std::shared_ptr<Query> query_;
  int shownStatus_ = 0;
  // millis() when the provider was switched to Xiaozhi (0 = no toast). Set by the
  // main task, read by the render task.
  std::atomic<uint32_t> noticeAt_{0};
};
