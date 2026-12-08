# BoboLua — 轻应用运行时（API 7 / 8）

宿主把应用清单等级传给 `Manifest::api`（缺省为 7），不要用固件的 `kApiLevel` 替代它。API ≤ 7 的 `screen().keys` 和 `has("key.…")` 继续读 `ScreenInfo::keyMask`；API ≥ 8 则读 `System::buttonsAvailable()` 的逻辑键位 `up`、`down`、`confirm`。借键请求、返回值与 `Event::claimedKey` 也都使用这些逻辑位，物理来源到逻辑键的映射由宿主负责。API 7 的 `buttons.bind` 仍可改写普通事件为旧动作名；借用事件不允许改写成这三个逻辑名以外的名字。

- `include/BoboLua.h`：对外接口。`System`（内存/时钟/熵/私有文件/刷新/服务）与 `Canvas`（绘图原语、字体度量）是平台薄层；核心不含 Arduino / ESP-IDF / FreeRTOS 类型，思澈等新平台只需实现这两个接口。
- `src/`：核心。`LuaVm.cpp`（状态、计数分配器、指令钩子预算、生命周期、事件、计时器）、`LuaApi.cpp`（沙盒标准库 + `bobo.*` 绑定 + 语义组件）、`LuaStore.cpp`（本地 KV）。
- `lua/`：Lua 5.5.1 官方源码，原样未改（来源、SHA-256 与 MIT 许可见 `lua/LICENSE`）。`library.json` 不编译 `lua.c luac.c linit.c liolib.c loslib.c loadlib.c ldblib.c lcorolib.c`（独立解释器、io/os/package/debug/coroutine 库）。
- 固件侧接入：`src/apps/lua/`（`LuaGfxCanvas` 画布、`LuaAppHost` 系统接口）与 `src/activities/apps/LuaAppActivity`。
- PC 模拟器：`app-sdk/tools/luasim/`，见 `app-sdk/docs/SIMULATOR.md`。

Lua is Copyright (C) 1994-2026 Lua.org, PUC-Rio, distributed under the MIT license (see `lua/LICENSE`).
