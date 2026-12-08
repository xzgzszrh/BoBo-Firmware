# Lua 开发与检查数据

本目录为本地 Lua 检查器和示例提供数据，不包含模型服务、云端评测或上传器。

- `lua-api.json` / `lua-api.md`：从当前固件 `lib/BoboLua` 的绑定、限制及 `lua-api.notes.json` 生成；`python app-sdk/tools/gen_lua_api.py --check` 可验证当前树。`lua-api7.json` 是兼容性测试夹具，不代表当前运行时只有 API 7。
- `font-base-glyphs.txt`、`font-system-coverage.txt`：检查器使用的字形覆盖信息。
- [检查器](CHECKER.md)、[模拟脚本格式](SCRIPT.md)、[kit 组件](kit.md)、[API 8 示例](examples-api8/)支持离线应用开发。模拟器需要从源码另建，见[设备应用 SDK](../README.md)。
