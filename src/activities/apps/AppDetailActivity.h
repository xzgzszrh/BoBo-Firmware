#pragma once

#include "apps/AppInUse.h"

#include <cstdint>
#include <string>
#include <vector>

#include "activities/UiListActivity.h"

// 应用信息 of an app: its description and feature lines (app.json
// "description", "details", "features"; a built-in's tr() texts from
// apps::builtinAbout), the status of its BoBo Cloud connection (apps with
// mcp.json/ui.json, whose settings live on the website) or the values
// declared under "settings" in app.json (local apps), the version, where
// an installed app came from (应用商店 or 本地导入), and uninstall for
// installed apps.
class AppDetailActivity final : public UiListActivity {
 public:
  AppDetailActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string appId);
  void onEnter() override;

 private:
  struct Setting {
    std::string key;
    std::string label;
    std::string hint;
    bool secret = false;
  };
  // Permission (API 8): one declared permission, index = its bit number; a tap switches it.
  enum class RowKind : uint8_t { Text, Feature, Setting, Permission, Cloud, Version, Source, Uninstall };
  struct Row {
    RowKind kind;
    int16_t index;  // Text/Feature: entry of texts_; Setting: entry of settings_
  };

  int listCount() const override;
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  const char* headerTitle() const override { return title_.c_str(); }

  void load();
  void editSetting(size_t index);
  void confirmUninstall();

  static constexpr size_t kMaxSettings = 8;
  static constexpr size_t kMaxTexts = 2 + 8;  // description, details, feature lines
  static constexpr int kMaxPermissionRows = 8;
  static constexpr int kMaxRows = kMaxSettings + kMaxTexts + kMaxPermissionRows + 4;
  void togglePermission(int bitIndex);

  std::string appId_;
  apps::AppInUse inUse_{appId_};
  std::string title_;
  std::string version_;
  std::vector<std::string> texts_;
  std::vector<Setting> settings_;
  std::vector<Row> rows_;
  bool installed_ = false;
  bool local_ = false;  // 本地导入 (AppInfo::localInstall)
  bool mine_ = false;   // 我的应用 (AppInfo::mineInstall)
  bool cloud_ = false;
  std::string cloudStatus_;
  std::string rowLabels_[kMaxRows];
  std::string rowValues_[kMaxRows];
  freeink::ui::ListItem rowItems_[kMaxRows]{};
};
