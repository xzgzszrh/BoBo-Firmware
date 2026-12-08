# 轻应用（Lua）

轻应用是一个 `main.lua` 加一个 `app.json`。它在设备的 Lua 沙盒里运行，一个包所有机型通用，需要 API 7 的固件。
能做什么、不能做什么，以及和「应用」怎么选，见 [development.md](development.md)。接口以 [API7.md](API7.md) 为准。

## 入门

### 准备

- Python 3.9 或更新。不需要编译器。
- 装 USB 推送时还要 `python -m pip install pyserial`；只用 TF 卡或网页导入时不用装。
- 命令里的 `bobo` 是 SDK 根目录的 `bobo.cmd`（Windows）或 `bobo`（macOS、Linux），等于 `python <SDK>/tools/bobo.py`。

[重建可选模拟器](../README.md)后，`bobo check`、`bobo pack`、`bobo import`、`bobo push` 都认识轻应用；新建模板（`bobo new <id> --lua`）、
模拟运行（`bobo sim`）、浏览器预览（`bobo preview`）和多文件拼接（`bobo bundle`）也已提供。下面先手工建一个最小的应用，
看清每个文件的作用；接口以 [API7.md](API7.md) 为准，API 8 新增的借键、阅读引擎等见 [API8.md](API8.md)。

### 第一个轻应用

新建一个目录 `my-tally/`，放两个文件。

`app.json`：

```json
{
  "id": "my-tally",
  "name": "计数",
  "name_en": "Tally",
  "version": "0.1.0",
  "api": 7,
  "runtime": "lua",
  "entry": "main.lua",
  "type": "light",
  "category": "tools",
  "description": "点一下加一，重开后还在。"
}
```

`main.lua`：

```lua
-- 计数：点按钮加一，数字存进 bobo.state，重开后还在。
local count = 0

local function draw()
  local s = bobo.screen()
  local c = bobo.canvas
  c.clear()                                  -- 清屏，也清空命中区域
  local y = s.status_h + 24
  c.text(24, y, "计数", {font = "title"})
  c.text(24, y + 60, tostring(count), {font = "digits_large"})
  bobo.ui.button{id = "plus", text = "加一", primary = true,
                 x = 24, y = y + 160, w = s.w - 48, h = 72}
  c.commit()
end

local function add(n)
  count = count + n
  bobo.state.set("count", count)
  draw()
end

return {
  start = function()
    count = tonumber(bobo.state.get("count") or "0") or 0
    draw()
  end,
  event = function(e)
    if e.type == "action" and e.id == "plus" then
      add(1)
    elseif e.type == "key" and e.key == "up" then
      add(1)
    elseif e.type == "redraw" then
      draw()
    end
  end,
  stop = function()
    bobo.state.set("count", count)
  end,
}
```

可以再放一个 `icon.png`（正方形，白底黑线），打包时转成两种尺寸的启动器图标。没有图标时检查会给一条注意。

### 检查与打包

在 `my-tally/` 里运行：

```
bobo check
```

输出（`<工作目录>` 是你放应用的目录）：

```
s3: 2 KB to download
s31: 2 KB to download
-> <工作目录>/my-tally/dist/my-tally-0.1.0.zip (2 files, 1 KB)
my-tally 0.1.0  api 7 (light app, main.lua)
  3.97 寸       (metalio_eink4): OK, 1 KB
  4.7 寸 Plus   (metalio_eink4plus): OK, 1 KB
  WARNING icon_missing: 3.97 寸（icon-40.bin）、4.7 寸 Plus（icon-56.bin） 没有启动器图标
OK
```

`bobo check` 和网站上传做同一套检查：清单字段、`main.lua` 大小与编码、沙盒静态检查（禁用的库和函数）、权限声明。
问题代码见 [spec.md](spec.md) §12.1 的「轻应用」一行。`bobo pack` 生成同样的 zip，用来导入或上传。

## 教程

按这个顺序读 [API7.md](API7.md)：

1. **生命周期**（§3）：`main.lua` 返回一张表，`start` 画首屏并 `commit`，`event` 处理输入、计时器和重绘，`stop` 尽量保存。
   每次打开都是冷启动，要恢复的东西存进 `bobo.state`。
2. **画面**（§5.2）：先画进画布，`bobo.canvas.commit()` 才上屏。只在事件之后画一次、提交一次。不要做动画。
3. **组件与命中**（§5.3）：`bobo.ui.button`、`bobo.ui.list` 带 `id` 时自动登记点击区域，点中时收到 `action` 事件，不用自己算坐标。
4. **屏幕**（§5.1）：尺寸从 `bobo.screen()` 取，不要写死 480×800；顶部 `status_h` 留给系统状态栏。
5. **输入**（§3）：所有操作都要能只用触摸完成。应用只收到上下两个键。从屏幕最左边起手的右滑是系统返回。
6. **存档**（§5.4）：`bobo.state.set` 返回 `true` 时已经落盘。键、值、个数和总量都有上限（§4）。
7. **长计算**（§4、§5.5）：单次回调有指令预算。长计算用 `bobo.timer.after(0)` 分片。
8. **出错**：语法错误、运行错误、超预算、超内存只结束本应用，屏幕显示 `main.lua:行号: 信息`。

## 本地测试

- **PC 模拟器**：用固件里同一份运行时和画布代码，按脚本点按、按键、滑动，输出两种屏幕的截图。用法和脚本格式见 [SIMULATOR.md](SIMULATOR.md)。
  `bobo sim` 默认用 SDK 自带的 WebAssembly 版，只要 Node.js 18+，不用编译；`--native` 改用本机编译的原生版。
- **真机，USB**：设备打开「设置 › 系统 › 开发者模式」，连上电脑，`bobo push my-tally --run`。设备固件要有 API 7。
  出错时 `bobo logs` 能看到错误和回溯。
- **真机，不用 USB**：`bobo pack`，再 `bobo import --sd <TF 卡盘符>` 或 `bobo import --to <设备 IP>`，
  在设备「应用商店 › 导入」里安装。见 [recipes/local-import.md](recipes/local-import.md)。

两种屏幕都要看：3.97 寸 480×800，4.7 寸 Plus 684×1216。

## API 参考

- 绑定、事件、限额、权限：[API7.md](API7.md)。
- 若 SDK 中有 `ai/lua-api.md`，以它为准：它由运行时源码生成，列出每个 `bobo.*` 函数的参数与返回值。
- 检查规则与问题代码：[spec.md](spec.md) §12.1。

## 示例

- 上面的「计数」：最小的完整轻应用，覆盖首屏、按钮、按键、存档和重启恢复。
- 更多示例：SDK 的 `apps/ink-*`（2048、数独、计算器、记账、习惯等离线小应用）。

一个声明了权限的 `app.json` 写法（以 2048 为例，`permissions` 是 `reader.open`、`playback`、`buttons`、`alarm`、`haptic` 的子集）：

```json
{"id": "lua-2048", "name": "2048", "name_zh_hant": "2048", "name_en": "2048", "version": "0.1.0",
 "api": 7, "runtime": "lua", "entry": "main.lua", "type": "light", "permissions": ["buttons"]}
```

## 本地安装

参照[本地导入](recipes/local-import.md)在阅读器上安装。此固件开发包不含商店上传或审核工具。
