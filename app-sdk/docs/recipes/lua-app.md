# 写一个轻应用（Lua）

轻应用是一个 `main.lua`（Lua 5.5.1，API 7），所有机型通用，不用编译器。适合工具、小游戏、记录类应用（API 7 没有网络）。
只需要 Python 3 和 Node.js 18+（SDK 自带的模拟器 / 检查器是 WebAssembly）。

## 1. 新建

```
bobo new tally --lua --name 计数
cd tally
```

得到 `app.json`（`"runtime": "lua"`、`"api": 7`、`"type": "light"`）、`main.lua`（基于组件库 kit.lua 的计数器）、`play.txt`（模拟器脚本）、`icon.png`。

## 2. 写

- 规则先读 `ai/system.md`：两种屏幕（480×800 / 684×1216，scale 1.0 / 1.25）、只有上 / 下键送到应用、系统手势区、刷新规则、视觉语言、**出厂设备一定装有系统字库，中文照常写**、预算、禁止的库。
- 界面用 kit（`local K = kit`，`ai/kit.md`）：页面栈、标题栏、按钮、分段、列表（自动分页）、对话框、按键焦点、局部刷新、存档。打包时自动带上。
- 接口：`ai/lua-api.md`（从固件代码生成）。
- 逻辑多时拆模块：`model.lua` 写成 `local M = {} ... return M`，在 main.lua 里就是 `model`。模块之间有依赖时写 `bundle.json` 定顺序（见 `apps/ink-timer/src/bundle.json`）。云端的胶囊 Agent 写的是一个 `app.lua`（第一行 `local K = kit`），格式见 `ai/examples/`。
- 参考完整应用：`ai/examples/`（index.json 里有一句话需求、反问和决定）。

## 3. 检查、模拟、预览

```
bobo check                 # Lua 检查（设备的 Lua 5.5 解析器 + bobo.* 名字 / 参数 / 权限 / 沙盒 / 全局 / 预算 / 缺字）+ 商店检查
bobo sim                   # play.txt 在 3.97 与 4.7 寸上跑，截图在 dist/sim/<board>/，result.json 是每一步
bobo sim . play.txt --board all --shots changed   # 每次刷新都截图，三块板
bobo preview               # 浏览器里点按、按键、滑动（http://127.0.0.1:8765）
```

脚本格式：`ai/SCRIPT.md`（`tap_id ID`、`key down long`、`swipe left`、`wait 60000`、`restart`、`shot NAME`……）。
问题码与修法：`ai/CHECKER.md`、`ai/repair.md`；发布前过一遍 `ai/review.md`。

## 4. 打包、安装、发布

```
bobo pack                  # dist/<id>-<version>.zip（打包后的单个 main.lua + app.json + 图标），已过商店检查
bobo import --sd E:        # 或 --to <设备 IP>：在设备「应用商店 › 导入」安装
```

## 5. 常见坑

| 现象 | 原因 |
|---|---|
| 字显示成空白 | 多半是 emoji 或 ✗ 这类符号：出厂设备一定装有系统字库，汉字都能显示，只有连系统字库也没有的字会空白（检查器报 `lua_glyph_missing`）；换成文字或用 `line` / `fill` 画。模拟器里汉字空白：系统字库没装（`tools/luasim/system_font.py`） |
| 应用一会儿被结束，错误页写 budget | 一次回调算太多：`K.after(0, next_chunk)` 分片 |
| 屏幕不更新 | 画完没 `commit`（用 kit 就不会） |
| 4.7 寸上文字溢出 | 尺寸写死了：一律 `K.px(n)` 和 `K.lh`；`bobo sim --board both` 看 `layout` |
| 键盘打不出中文 | 系统键盘只有英文数字：用预设选项 / 分段 / 步进器 |
