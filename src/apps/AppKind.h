#pragma once

#include <cstdint>

// 轻应用 / 应用 (app-sdk/docs/development.md, 开发路线): the device store, the website
// and the SDK class an app by how it runs, nothing else. "runtime": "lua" is a
// 轻应用; ELF, ui.json screens and mcp.json-only tool panels are 应用. Built-ins
// (系统应用) carry no tag. The catalog says it in "runtime" (StoreApp::light), an
// installed manifest likewise (AppInfo::light()), an import package by its checked
// main.lua (ImportPackage::hasLua).
namespace apps {

enum class AppKind : uint8_t { None, Light, Native };

constexpr AppKind appKind(const bool builtin, const bool light) {
  return builtin ? AppKind::None : light ? AppKind::Light : AppKind::Native;
}

// 轻应用 / 应用 in the UI language (the tag the store draws), nullptr for None.
const char* appKindLabel(AppKind kind);

}  // namespace apps
