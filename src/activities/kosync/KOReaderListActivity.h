#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include <bobo/net.h>
#include "activities/UiListActivity.h"

// The KOReader sync screens: one Braun list of rows (bold title, subtitle,
// optional section heading, switch or chevron), rebuilt on the main task
// under the render lock whenever what they show changes.
class KOReaderListActivity : public UiListActivity {
 protected:
  struct Row {
    uint8_t kind = 0;  // the subclass's meaning
    std::string label;
    std::string subtitle;
    const char* heading = nullptr;
    const char* value = nullptr;  // ">" for rows that open something
    bool toggle = false;
    bool checked = false;
    bool enabled = true;
  };
  static constexpr int MAX_ROWS = 14;

  KOReaderListActivity(const char* name, GfxRenderer& renderer, MappedInputManager& mappedInput);

  // Fills rows_ via addRow(); runs under the render lock.
  virtual void fillRows() = 0;
  // Rebuilds the rows and repaints.
  void refreshRows();
  void addRow(Row&& row);
  const Row* rowAt(int index) const { return index >= 0 && index < rowCount_ ? &rows_[index] : nullptr; }

  int listCount() const override { return rowCount_; }
  void buildScreen(UiScreen& screen) override;

 private:
  Row rows_[MAX_ROWS];
  freeink::ui::ListItem items_[MAX_ROWS]{};
  int rowCount_ = 0;
};

// Brings Wi-Fi up for a request the user asked for: resumes a paused
// auto-join, starts a temporary connection in offline mode (dropped again
// when this object goes), and waits up to 20 s.
class KOReaderWifiWait {
 public:
  enum class State : uint8_t { Idle, Waiting, Ready, Unavailable };
  State begin();
  State poll();
  State state() const { return state_; }
  void release() { lease_.reset(); }

 private:
  std::unique_ptr<bobo::net::Lease> lease_;
  State state_ = State::Idle;
  uint32_t since_ = 0;
};

// "11-06 14:32 · 已上传 · 书名", or 还没有同步过.
std::string koreaderLastSyncText();
// The UI text for a request outcome.
const char* koreaderResultText(uint8_t result);
