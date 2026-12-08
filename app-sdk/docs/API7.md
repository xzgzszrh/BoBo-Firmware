# API 7：轻应用（Lua）与应用平台契约

按**实际实现**编写。实现位置：运行时 `lib/BoboLua`（Lua 5.5.1，MIT），固件接入 `src/activities/apps/LuaAppActivity.*`、`src/apps/lua/LuaGfxCanvas.*`，PC 模拟器 `app-sdk/tools/luasim`（见 `SIMULATOR.md`）。

标记：**[已实现]** 代码在且模拟器测过；**[桩]** 接口在、当前固件固定返回 `unavailable`；**[未实现]** 没有。

## 0. 两类应用

| | 应用（原生） | 轻应用 |
|---|---|---|
| 格式 | ELF，按芯片分别编译（`elf/s3`、`elf/s31`） | 单个 `main.lua` 源码，一个包所有机型通用 |
| app.json | `"elf": ...`（或 ui.json / mcp） | `"runtime": "lua"`，`"type": "light"` |
| 隔离 | 原生代码，不承诺沙盒 | Lua 沙盒 + 内存上限 + 指令预算，出错只结束本应用 |
| 设备上 | `AppInfo::hasElf` → `ElfAppActivity` | `AppInfo::hasLua` / `light()` → `LuaAppActivity`；启动器角标「轻」、商店详情「类型：轻应用」（占位样式） |

固件 `apps::kApiLevel = 7`。API 1–6 的 ELF 应用与 141 个旧符号不变；ELF 新增 3 个 API 7 符号（§8）。

架构 id（商店请求的 `arch`、云端 app-check、固件 `src/apps/AppArch.h`）：`xtensa-esp32s3`（`elf/s3`，3.97 寸）、`riscv-esp32s31`（`elf/s31`，4.7 寸）、`armv8m-sf32lb57`（`elf/sf32lb57`，思澈 SF32LB57 / Cortex-M33，**保留**：只检查文件头、不下发，没有加载器）。轻应用与架构无关。ELF 加载器（`lib/elf_loader`）分三块：通用的段装载与符号解析（`src/esp_elf.c`）、平台适配（`src/esp_elf_adapter.c`：可执行内存、缓存）、按架构分开的重定位（`src/arch/esp_elf_xtensa.c`、`esp_elf_riscv.c`）；新芯片加后两块和导出表，不改通用部分。

## 1. 包格式与安装 [已实现]

```json
{"id": "lua-2048", "name": "2048", "name_zh_hant": "2048", "name_en": "2048", "version": "0.1.0",
 "api": 7, "runtime": "lua", "entry": "main.lua", "type": "light", "permissions": ["buttons"]}
```

- 三语名称：`name`（简体，必填）、`name_zh_hant`（繁体，可选）、`name_en`（英文，可选）。启动器按系统语言选。
- `main.lua`：包根目录，1–65536 字节 UTF-8 **源码**（拒绝字节码 `\x1bLua`、NUL）；可带 UTF-8 BOM。多文件开发用 `app-sdk/tools/luabundle.py` 拼成一个文件。
- 图标：同 ELF 应用（`icon.png` → `icon-40.bin`/`icon-56.bin`，或安装目录里的 `icon.bin`）。
- 不允许同包再带 `elf` 或 `ui`（`runtime: lua` 只装 `main.lua`）；`runtime` 未知（不是 `lua`/`elf`/`ui`）一律拒绝，不降级。
- 检查位置：SDK（`build.py`/`pack.py` 的 `check_lua`；`tools/pkgcheck.py` = 商店上传检查）、设备本地导入（`AppImport.cpp checkLua`）、设备扫描（`AppRegistry` 未知 runtime 不列出）、启动时再读一次 `app.json`。
- 商店上传检查（云端 app-check，`cloud-26-apps` L2 已实现、**未部署**；SDK `pkgcheck.py` 规则与问题代码相同，53 个样例包与云端逐项一致）：
  - 清单：`runtime` 只能是 `lua`/`elf`/`ui` 或不写（`runtime_unknown`）；`type` 写 `"light"` 或不写（`lua_type`）；`entry` 写 `"main.lua"` 或不写（`lua_entry`）；`api` ≥ 7（`lua_api`）；`name` 必填、三语名称（`name`/`name_zh_hant`/`name_en`）都是 ≤ 40 字的字符串（`lua_name_missing`/`lua_names`）；`permissions` 是 `reader.open`/`playback`/`buttons`/`alarm`/`haptic` 的子集（也认 `reader` 别名与 `{"name": …}` 写法；`lua_permission_unknown`）；不能有 `elf`/`ui`，包里不能有 `elf/`（`lua_mixed`）。
  - 源码：包根目录只有一个 `main.lua`，1–65536 字节，不是字节码、没有 NUL（`lua_missing`/`lua_invalid`/`lua_multiple_sources`）；不是 UTF-8 只是注意（`lua_encoding`）。
  - 沙盒静态检查（词法级，跳过注释与字符串，`local`/参数/`for` 声明过的同名变量、字段访问、表构造键、`goto` 标签不算）：`io` `os` `debug` `package` `coroutine` `load` `loadfile` `dofile` `require` `warn` `loadstring`、`string.dump`、`collectgarbage` 非 `count`/`collect`/`step` → `lua_forbidden`；未结束的字符串/长字符串/长注释、字符串与注释外的非 ASCII 字符 → `lua_syntax`。完整语法错误仍要靠模拟器或设备。
  - 注意级：用了 `bobo.reader/playback/buttons/alarm/haptic` 却没声明权限（`lua_permission_undeclared`）、找不到 `return` 与 `start`（`lua_no_start`）、带 `files/`（`lua_files`，Lua 读不到）、非 lua 包里有 `main.lua` 或旧的 `"lua"` 键（`lua_runtime_missing`）。代码表见 `spec.md` §12.1。
- 安装途径：商店（目录里列出 `main.lua` 即可，安装流程不变）、应用商店 › 导入（zip 或文件夹）、SD 卡 `/apps/<id>/` 侧载、开发协议 `app.install`。保留 id：内置应用 id 与 `notes`。
- 存档位置：`<应用目录>/user/lua/<账号>/kv.txt`（`<账号>` = 已绑定账号的 ownerId，未绑定为 `guest`）。`user/` 在更新/重装时保留。

## 2. 协商 [已实现]

- 商店目录请求 `GET /api/store/v2/catalog?board=…&build=…&api=7&lua=1&arch=…&limit=50`（只有带 VM 的固件才发 `lua=1`；`arch` 见 §0，云端缺省也按 `board` 推出）；目录条目 `"runtime": "lua"` → `StoreApp::light`。云端按 `api ≥ 7` 且 `lua=1` 才给轻应用，原生应用只给包里有本架构 ELF 的设备。
- 设备每次打开应用商店取一次**全量**目录（≤ 50 条，带「我的应用」），不做逐项轮询。云端另有 `since` 游标增量同步（L2），设备**没有用**：要在 SD 卡上持久保存目录、按 `scope` 指纹失效、处理 `400 invalid_cursor`/`409 store_catalog_reset`、分页与删除墓碑，不是小改；目录小、只在打开商店时取，收益有限。以后目录变大或要离线浏览时再接。
- 运行时查询：`bobo.has(cap)`，每次用前查，不要缓存。能力名：`canvas`、`ui`、`ui.regions`、`state`、`timer`、`time`、`random`、`locale`、`budget`、`input.key`、`input.key.long`、`input.touch`、`key.up`/`key.down`/…（按实际按键）、`font.cjk`（装了 SD 系统字库；出厂设备一定装有，总是 true，保留作兼容）、`buttons.bind`（声明了权限）、`reader.open`/`playback`/`alarm`/`haptic`（声明了权限**且**后端可用）。未知能力为 false；没有 `network`。
- 错误约定（与 S4-SERVICES 一致）：成功返回值或 `true`；失败返回 `nil, reason`，`reason` ∈ `unavailable`、`denied`、`invalid`、`busy`、`io`、`limit`、`stale`。

## 3. 生命周期与事件 [已实现]

`main.lua` 返回一张表：

```lua
return {
  start = function() ... end,          -- 必须：首屏自己画并 commit
  event = function(e) ... end,         -- 输入、计时器、重绘
  stop = function() ... end,           -- 尽力保存（离开、休眠、bobo.exit()）
  suspend = function() ... end,        -- 可选：被控制中心等盖住
  resume = function() ... end,         -- 可选：回到前台（之后还会收到 redraw）
}
```

- 一次只运行一个回调，不重入。宿主拥有事件循环与刷新时机。
- 事件表 `e.type`：
  - `key`：`e.key` ∈ `up`/`down`（两款机器只有这两个键送到应用；`left`/`right` 仅在有物理键的板子上出现；确认/AI 键归系统），`e.long`（≥ 500 ms 长按，按住到时即发一次，松开不再发短按），若经 `buttons.bind` 改写则另有 `e.source`。
  - `tap` / `long_tap`：`e.x, e.y`（竖屏逻辑像素）。落在应用登记的区域里时改为 `action`。
  - `action`：`e.id`（区域 id）、`e.index`、`e.long`、`e.x, e.y`（宿主命中测试，后登记者优先）。
  - `swipe`：`e.dir` ∈ `left`/`right`/`up`/`down`，`e.x, e.y` = 起点。系统手势不送到应用，轻应用里的系统手势区：
    - **返回**：从屏幕**最左 5%** 宽度内（3.97 寸 24 px、4.7 寸 34 px）起手的向右滑 → 结束应用。系统其他界面是左侧 25%，轻应用里收窄，2048 这类全屏滑动游戏不会误退出；物理返回键、长按返回不变。
    - **控制中心**：点顶部状态栏（`status_h` 以内），或从顶部 14% 高度内起手的向下滑 → 应用收到 `suspend`，回来后 `resume` + `redraw`。
    - **回主页**：只在没有 Home 键的板子上，从底部 14% 高度内起手的向上滑。
    - 其余滑动（包括从左侧 5%–25% 起手的向右滑）都送给应用。游戏的滑动区仍宜避开顶部与底部 14%。
  - `timer`：`e.id`（`timer.after` 的返回值）。
  - `redraw`：屏幕曾被盖住，整屏重画。
  - `reader` / `playback` / `alarm`：服务结果（当前固件不会产生，§7）。
- 同一时刻只运行一个轻应用：在一个轻应用之上启动另一个时，下面那个先结束（照常调用 `stop()`）。
- 系统退出路径始终可用：返回键（单按）/返回手势/长按返回 1.5 s/Home → 请求退出 → 预算钩子在几千条指令内结束当前回调 → `stop()` → 回启动器。
- **出错隔离**：运行错误、超预算、超内存、语法错误都只结束本应用，显示错误页（标题按类型，正文为 `main.lua:行号: 信息`），点击返回；不会重启设备。错误与回溯同时写串口日志（`[LUA]`）和开发协议 `log.subscribe`。

## 4. 资源与沙盒 [已实现]

| 项 | 值 | 说明 |
|---|---|---|
| VM 堆 | 1 MiB（计数上限）+ 固件专用 PSRAM 区 1.19 MiB（`multi_heap`） | 不用内部 RAM；超出 → `not enough memory`（脚本可 `pcall` 捕获后继续；未捕获则结束） |
| 单次回调预算 | 500 万条 VM 指令、4000 ms 墙钟 | 每 1000 条检查一次；超出后**每条指令都报错**，`pcall` 无法吞掉 |
| 加载 + `start()` | 2000 万条指令、8000 ms | |
| `stop()` | 125 万条指令 | 宿主退出请求不打断 `stop()` |
| C 栈 | 应用任务 48 KiB，在 PSRAM；`LUAI_MAXCCALLS = 120` | 深嵌套源码报 `C stack overflow` 错误而不是崩溃 |
| 源码 | ≤ 64 KiB | |
| 单个文本参数 | ≤ 4096 字节 | |
| 存档 | 键 `[a-z0-9][a-z0-9._-]{0,95}`，值 ≤ 2048 字节，≤ 128 个键，合计 ≤ 64 KiB | |
| 计时器 | 同时最多 8 个单次计时器 | |
| 命中区域 | 每屏最多 64 个 | `canvas.clear()` 清空 |

`bobo.budget()` 返回 `{instructions, ms, used, elapsed_ms, heap, heap_used, heap_peak}`。长计算请用 `timer.after(0)` 分片（每片在下一轮事件循环继续）。真机速度以实测为准。

沙盒：只开 `base`（去掉 `dofile`、`loadfile`、`load`、`require`、`warn`；`print` 改写到日志；`collectgarbage` 只允许 `count`/`collect`/`step`）、`string`（去掉 `dump`）、`table`、`math`（`math.random` 开局即用硬件熵播种，可 `math.randomseed` 复现）、`utf8`。没有 `io`、`os`、`debug`、`package`、`coroutine`，不能装载字节码，没有网络。

## 5. 绑定一览

### 5.1 `bobo` [已实现]
| 函数 | 返回 |
|---|---|
| `bobo.api` / `bobo.lua` | `7` / `"Lua 5.5.1"` |
| `bobo.has(cap)` | 布尔（§2） |
| `bobo.screen()` | `{w, h, scale, status_h, touch, safe={x,y,w,h}, keys={"up","down"}, line_h={small,body,title}}`；`scale` 3.97 为 1.0、4.7 为 1.25；`safe` 去掉了 4.7 玻璃遮挡；顶部 `status_h` 留给系统状态栏 |
| `bobo.locale()` | `"zh_CN"` / `"zh_TW"` / `"en"` |
| `bobo.budget()` | §4 |
| `bobo.log(...)` / `print(...)` | 写日志（单条 ≤ 200 字节） |
| `bobo.exit()` | 结束应用（会调用 `stop()`） |

### 5.2 `bobo.canvas`：自绘 [已实现]
坐标为竖屏逻辑像素；只有 `commit` 才上屏。墨色 `ink`：`"black"`（默认）/`"white"`/`"light"`/`"dark"`（后两者是系统的有序抖动灰），也可传布尔。字体 `font`：`"small"`/`"body"`（默认）/`"title"`，即系统界面三档字号（3.97：8/10/12 pt；4.7：10/12/15 pt），与系统界面同一字体（BoBo 宋体基础字形；装了标准版字库时由系统字库补全）。

| 函数 | 说明 |
|---|---|
| `clear()` | 整屏白，并清空命中区域 |
| `fill(x, y, w, h [, ink [, radius]])` | 实心或抖动灰填充，可圆角 |
| `rect(x, y, w, h [, {fill=, ink=, width=, radius=}])` | 描边（1–16 px）或填充 |
| `line(x1, y1, x2, y2 [, {width=, ink=}])` | |
| `text(x, y, s [, {font=, bold=, ink=, align="left"/"center"/"right", w=}])` → 前进宽度 | `y` 是行顶；有 `w` 时按对齐放置 |
| `measure(s [, font [, bold]])` → `w, h` | 前进宽度、行高 |
| 字体 `"digits"` / `"digits_large"` | 系统的大号数字字形（3.97：19/23 pt；4.7：24/29 pt），只有空格、0–9、`: . % / - +` 与 `·`；其他字符用 `missing()` 检查后换回界面字体 |
| `line_height(font)` | |
| `missing(s [, font])` → `nil` 或第一个缺字的码位 | 缺字检测（基础字形 + 系统字库都没有；出厂设备装有系统字库，汉字都能显示，只剩 emoji 等） |
| `bitmap(bits, w, h, x, y [, {ink=, scale=}])` | 1 位图：每行 `(w+7)//8` 字节、高位在前、**1 = 墨**；`scale` 1–16 |
| `icon(name, x, y [, {ink=}])` → 布尔；`icon_size(name)` | 系统图标：`folder file file-text image book library blocks sun moon upload download bookmark refresh square home settings wifi`（3.97 为 32 px，4.7 为 40 px）与 `more menu trash back notes`（阅读器菜单图标） |
| `commit([{rects={{x,y,w,h},...}, mode="fast"/"half"}])` | 上屏。不给 `rects` 时用自上次提交以来画过的范围。矩形是提示，宿主可合并/扩大（当前固件整帧差分快刷，只有变了的像素翻转）。`half` = 应用在自然停顿处请求一次清残影 |
| `request_full()` | 请求一次全刷；**由宿主决定时机**（当前：下一次 `commit` 改为 half）。宿主另外每 30 次快刷自动补一次 half |

### 5.3 `bobo.ui`：语义组件与命中区域 [已实现，样式为占位]
组件用系统现有的扁平风格画（无边框；选中/主按钮为黑底白字块；列表无分隔线）。**视觉后续再设计**，接口不变。

| 函数 | 说明 |
|---|---|
| `region(id, x, y, w, h [, index])` | 登记命中区域；点在区域里 → `action` 事件 |
| `clear_regions()`；`hit(x, y)` → `id, index` | |
| `wrap(text, w [, font [, bold]])` → 行数组 | 中文逐字、西文按词折行，识别 `\n` |
| `text{text=, x=, y=, w=, font=, bold=, ink=, align=, max_lines=, gap=}` → `高度, 行数` | 超出 `max_lines` 时末行加「…」 |
| `button{id=, text=, x=, y=, w=, h=, primary=, selected=, font=, index=}` → `{x,y,w,h}` | 主按钮/选中为黑色胶囊白字，其余为粗体字；有 `id` 时自动登记区域 |
| `list{id=, x=, y=, w=, items={"文本" 或 {text=, detail=}}, selected=, first=, rows=, row_h=, font=}` → `高度, 行数` | 每行登记 `(id, 序号)` |
| `dialog{title=, text=, buttons={{id=, text=}, ...}}` → `{x,y,w,h}` | 背景加半透明网点（不擦掉原画面）+ 白色面板；清空旧区域，只登记自己的按钮（最多 3 个，最后一个为主按钮） |
| `show{title=, lines={...}}` | M1 草案的整屏文字帧（兼容用）：清屏、标题、逐行折行、提交。S5 的 `ink-*` 应用不改代码即可运行（模拟器测过 ink-2048 / ink-sudoku / ink-calc） |

### 5.4 `bobo.state`：本地存档 [已实现]
| 函数 | 返回 |
|---|---|
| `get(key)` | 字符串；**未设置**返回 `nil`（只有一个值）；**读取失败**返回 `nil, "io"`；键不合法 `nil, "invalid"` |
| `set(key, value)` | `true`；`value` 为字符串/数字/布尔（存为字符串），`nil` = 删除；失败 `nil, "invalid"/"limit"/"io"`。写入是「临时文件 + 替换」，返回 `true` 时已落盘；写失败时内存中的值回滚 |
| `delete(key)` | `true` / `nil, reason` |
| `keys([prefix])` | 排序后的键数组 / `nil, "io"` |

只存本机，不发任何网络请求；跨设备复制由宿主经 S2 同步层在用户授权后做（**未接入**，§10）。

### 5.5 时间、计时器、随机 [已实现]
| 函数 | 说明 |
|---|---|
| `bobo.time.ms()`（别名 `bobo.clock.ms()`） | 单调毫秒 |
| `bobo.time.now()` | UTC 秒；时钟从未校准（早于 2025-01-01）时返回 `nil` |
| `bobo.time.tz()` | 本地时区偏移秒（含夏令时） |
| `bobo.timer.after(ms)` → `id` | 单次计时器，0–86 400 000 ms；`after(0)` = 下一轮继续（分片计算）；最多 8 个，满了 `nil, "limit"` |
| `bobo.timer.cancel(id)` → 布尔 | |
| `bobo.random.seed()` → 64 位整数 | 硬件随机数 + 计时器混合，**断网可用**（不是密码学接口） |

### 5.5b 文字输入 [已实现]
| 函数 | 说明 |
|---|---|
| `bobo.input.text{title=, initial=, max=}` → `true` | 打开系统键盘（盖在应用上，应用不阻塞）；结果以事件 `{type="text", ok=布尔, value=字符串}` 送回，之后还会收到 `resume`/`redraw`。同一时间只能开一个（再调用返回 `nil, "busy"`）。系统键盘目前不能输入中文（spec §8.10） |

### 5.6 系统服务
| 函数 | 状态 | 说明 |
|---|---|---|
| `bobo.buttons.bind(source, gesture, action)` / `unbind(source, gesture)` | **[已实现，前台局部]** | 需权限 `buttons`。`source` ∈ `up`/`down`；`gesture` ∈ `short`/`long`（`double` → `unavailable`）；`action` 为键名（如 `"confirm"`），`nil`/`"none"` 解绑。只在本应用前台时改写送给本应用的按键事件；系统级映射与 S4 `ButtonService` 合并后改由服务实现（同一接口） |
| `bobo.haptic.pulse([ms])` | **[已实现]** | 需权限 `haptic`；走系统振动（受用户「振动」设置约束），≥ 60 ms 为长振 |
| `bobo.reader.open(ref)` → `handle` | **[桩]** | 需权限 `reader.open`；当前返回 `nil, "unavailable"`（未声明权限为 `denied`）。结果事件 `{type="reader", handle, outcome="done"/"closed"/"failed", percent}` 已定义 |
| `bobo.playback.play(refs)` → `handle`；`pause/resume/stop/next(handle)`；`query(handle)` → `{state, index, count}` | **[桩]** | 需权限 `playback`；当前 `unavailable` |
| `bobo.alarm.at(utc, {title=})` → `id`；`alarm.cancel(id)` | **[桩]** | 需权限 `alarm`；当前 `unavailable`。限制（接入后也一样）：应用不在前台时不运行脚本，只由系统提醒；不保证从深睡准点唤醒 |

权限在 `app.json` `permissions` 里声明（字符串数组：`reader.open`、`playback`、`buttons`、`alarm`、`haptic`），由宿主在每次调用时检查；未声明 → `denied`。

## 6. 平台端口（移植到新芯片） [已实现]

核心不含 Arduino/ESP-IDF/FreeRTOS 类型。新平台实现两个接口（`lib/BoboLua/include/BoboLua.h`）：
- `bobolua::System`：`heapRealloc/heapFree`（VM 堆，可整块回收）、`commit`、`requestFullRefresh`、`monotonicMs`、`utcSeconds`、`tzOffsetSeconds`、`entropy64`、`locale`、`log`、`readFile/writeFile`（应用私有目录，原子写）、`requestExit/exitRequested`，以及可选服务（`available`、`haptic`、`readerOpen`、`playback*`、`alarm*`）。
- `bobolua::Canvas`：图元、文字度量、缺字检测、屏幕信息。ESP32 两款板子与模拟器共用 `src/apps/lua/LuaGfxCanvas`（基于 `GfxRenderer`）。
- 驱动循环：`Vm::start` → 循环里 `dispatch(event)` / `nextTimerMs()` / `runTimers()` → `stop()`。线程、刷新和输入映射属于宿主（参考 `LuaAppActivity.cpp` 与 `app-sdk/tools/luasim/sim_main.cpp`）。

## 7. S4 服务的接入方式

S4 的 `ReaderService` / `PlaybackService` / `ButtonService` 在本文写成时尚未合入。合入时只需在 `LuaAppActivity.cpp` 的 `LuaSession`（`bobolua::System` 实现）里覆盖 `available()`、`readerOpen()`、`playbackPlay/Control/Query()`，用 `bobo::svc::api7Status()` 转错误码；owner = 本次会话（宿主分配，脚本拿不到）；结果用 `Event::Type::Reader/Playback` 投递到会话队列（只投给同一会话）。按键：`buttons.bind` 的前台改写可改为调用 `ButtonService::bind(owner, …)`，Lua 侧接口不变。

## 8. ELF 侧 API 7 增量 [已实现，4.7 真机验证过]

`app-sdk/include/bobo_app.h`（`BOBO_APP_API 7`）、`host_symbols.json`（144 个符号，新增 3 个，旧 141 个不变）：
- `int bobo_has_capability(const char* cap)`：`random.seed`、`locale`、`time`、`api7` 为 1；`audio` 视板子；服务类目前为 0。
- `uint64_t bobo_random_seed(void)`：硬件随机数 + 计时器，**断网可用**（`bobo_random_bytes` 仍按 API 2 语义：断网失败并清零）。
- `int bobo_locale(char* out, size_t size)`：`zh_CN`/`zh_TW`/`en`。
导入任一 API 7 符号的 ELF 须声明 `"api": 7`。ELF 侧的 canvas/ui/服务等价物**未做**。

## 9. 对照应用平台的 14 项 P0 能力

| # | 能力 | 状态 |
|---|---|---|
| 1 | `ui.canvas` 自绘 | 已实现（`bobo.canvas.*`；圆用位图） |
| 2 | 脏矩形 `commit{rects, mode}` | 已实现（无 `full`；`request_full` 由宿主批处理） |
| 3 | `ui.metrics` | 已实现（`bobo.screen()`） |
| 4 | CJK 字形保证 | 出厂设备一定装有 SD 系统字库（没有它系统无法启动），汉字都能显示；`bobo.has("font.cjk")` 保留为兼容用的能力名（出厂设备上总是 true），`canvas.missing()` 只剩 emoji 等少见符号会报；文字一律走系统字体 |
| 5 | tap / swipe / long_tap | 已实现 |
| 6 | 按键 + 长按 | 已实现（`e.long`；`buttons.bind` 可把长按↓映射为 confirm） |
| 7 | 生命周期 redraw/resume | 已实现（`resume`、`suspend`、`redraw`） |
| 8 | 存档删除 | 已实现（`set(k, nil)` / `delete`；未设置与读错可区分） |
| 9 | `timer.after(0)` + 单调时钟 | 已实现 |
| 10 | UTC 秒 + 时区 | 已实现（`time.now()`/`time.tz()`） |
| 11 | 离线随机种子 | 已实现（`random.seed()`；`math.random` 已播种） |
| 12 | `locale` | 已实现；繁中名称字段 `name_zh_hant` 已定 |
| 13 | 公布预算 | 已实现（`bobo.budget()`、§4；真机指令速度以实测为准） |
| 14 | `alarm.at` | 桩（`unavailable`），限制已写明 |

## 10. 未实现 / 已知限制

- 云端：app-check 与商店目录对轻应用的支持在 `cloud-26-apps`（L2，迁移 0040）完成并测过，**未部署**（§1、§2）；API 7 的首个正式构建号待 2.6 发布时填入云端 `API_MIN_BUILD`。设备不用增量同步（§2）。
- 存档的 S2 同步未接入（S2 库未合入本分支）；当前只存本机。
- 服务：`reader.open`、`playback.*`、`alarm.at` 为桩；`buttons.bind` 只做前台局部改写。
- 画布字体只有三档界面字号与两档大号数字（`digits`/`digits_large`，§5）；没有应用自带字体。
- 系统手势区（左缘 5% 右滑 = 返回、顶部下滑 = 控制中心、无 Home 键板子的底部上滑 = 主页，§3）覆盖在应用画面之上，应用不能关闭。
- ELF 侧没有与 Lua 对等的 canvas/ui/服务接口。
- 网络：没有（按 2.2 本地优先，后续只做批量同步作业）。
