#pragma once

#include <I18n.h>
#include <bobo/os.h>

#include "activities/UiListActivity.h"
#include "diagnostics/SupportUpload.h"

class SupportActivity final : public UiListActivity {
 public:
  SupportActivity(GfxRenderer& renderer, MappedInputManager& input);
  void onEnter() override;
  void onExit() override;
  void loop() override;
  bool preventAutoSleep() override { return task != nullptr; }

 protected:
  int listCount() const override { return rowCount; }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  void onBackButton() override;
  const char* headerTitle() const override;

 private:
  enum class Page { Edit, Category, Review, Confirm, Working, Notice };
  enum class Action {
    None,
    Category,
    Description,
    Diagnostics,
    Weread,
    Check,
    Login,
    Usb,
    Review,
    Cancel,
    Continue,
    Submit,
    Back,
    PickCategory
  };
  Page page = Page::Edit;
  support::Consent consent;
  support::Capabilities capabilities;
  uint8_t category = 0;
  std::string description;
  std::string ticketPath;
  std::string supportOrigin;
  char requestReference[37] = {};
  StrId notice = StrId::STR_SUPPORT_FAILED;
  std::shared_ptr<support::Work> work;  // shared with the worker, which ends on its own
  bobo::os::TaskHandle task = nullptr;
  // Fixed storage keeps review text alive for rendering without per-row heap allocations.
  static constexpr size_t REVIEW_CHUNK_BYTES = 80;
  static constexpr size_t REVIEW_CHUNKS =
      (support::MAX_DESCRIPTION + REVIEW_CHUNK_BYTES - 4) / (REVIEW_CHUNK_BYTES - 3);
  char reviewDescription[REVIEW_CHUNKS][REVIEW_CHUNK_BYTES + 1] = {};
  static constexpr size_t MAX_ROWS = 11 + REVIEW_CHUNKS;
  freeink::ui::ListItem rows[MAX_ROWS]{};
  Action actions[MAX_ROWS]{};
  int rowCount = 0;
  void changePage(Page next);
  void rebuild();
  void add(StrId label, Action action = Action::None, const char* subtitle = nullptr, const char* value = nullptr);
  void addConsentRows(bool editable);
  void startWork(bool upload);
  void checkService();
  void joinWorker();
  static void worker(void* context);
};
