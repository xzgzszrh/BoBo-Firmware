#pragma once

#include <I18n.h>

#include <cstddef>
#include <string>

#include "KOReaderListActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/OptionPopup.h"

// KOReader 同步: the account (服务器, 用户名, 密码, 登录, 注册) and how books
// sync (自动同步, 冲突时, 文档匹配方式, 设备名), with 上次同步 at the end.
// Every change is saved at once (/.bobo/koreader.json).
class KOReaderSettingsActivity final : public KOReaderListActivity {
 public:
  KOReaderSettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void onExit() override;
  void render(RenderLock&& lock) override;

 private:
  enum Kind : uint8_t { Server, Username, Password, Login, Register, AutoSync, Conflict, Match, DeviceName, Last };

  void fillRows() override;
  void activateIndex(int index) override;
  bool handleCustomInput() override;
  const char* headerTitle() const override;

  void chooseServer();
  void chooseConflict();
  void chooseMatch();
  // Keyboard for a text field; `apply` stores the entered text.
  void editText(StrId title, const std::string& initial, size_t maxLength, InputType type,
                void (*apply)(const std::string&));
  void openAuth(bool registerUser);
  void saved();

  OptionPopup popup_;
};
