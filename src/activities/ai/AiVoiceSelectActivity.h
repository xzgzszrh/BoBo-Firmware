#pragma once

#include "activities/UiListActivity.h"
#include "ai/AiProviderSettings.h"
#include "network/BoBoCloud.h"

// A snapshot passed by the BoBo profile (never a global account cache).
// Even without a catalog the device can restore the service's default voice.
class AiVoiceSelectActivity final : public UiListActivity {
 public:
  AiVoiceSelectActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string service,
                        voice::settings::AccountScope scope, std::vector<bobocloud::AiVoice> options);
  void onEnter() override;
  void loop() override;

 private:
  bool current() const;
  int listCount() const override { return static_cast<int>(items_.size()); }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  const char* headerTitle() const override;

  std::string service_;
  voice::settings::AccountScope scope_;
  std::vector<bobocloud::AiVoice> options_;
  std::vector<freeink::ui::ListItem> items_;
};
