# 轻应用 Lua API 参考（自动生成）

由 `app-sdk/tools/gen_lua_api.py` 从 `lib/BoboLua` 的代码生成，不要手改；说明文字在 `app-sdk/ai/lua-api.notes.json`。 API 级别 8，Lua 5.5.1，源码指纹 `36a414216b51ab3d`。
## 限制

| 项 | 值 |
|---|---|
| `source_bytes` | 65536 |
| `value_bytes` | 2048 |
| `keys` | 128 |
| `store_bytes` | 65536 |
| `timers` | 8 |
| `regions` | 64 |
| `text_bytes` | 4096 |
| `id_bytes` | 32 |
| `bindings` | 8 |
| `heap_bytes` | 1048576 |
| `instructions_per_callback` | 5000000 |
| `instructions_start` | 20000000 |
| `wall_ms_per_callback` | 4000 |

## 沙盒

- 开放的库：base, string, table, math, utf8
- 去掉：dofile, loadfile, load, require, warn, string.dump；没有：io, os, debug, package, coroutine, loadstring
- 改写：print, collectgarbage（print 写日志；collectgarbage 只接受 count/collect/step）

## 回调与事件

`key` 的 `gesture`、`claimed=true` 仅对借到的事件有保证；普通事件看 `long`，`source` 仅改写时存在。

- `start`：必须。main.lua 返回的表里的 start()：画首屏并 commit。加载 + start 共 2000 万条指令。
- `event`：event(e)：输入、计时器、重绘、文字输入结果等，e.type 见事件表。一次只运行一个回调，不重入。
- `stop`：stop()：离开、休眠、bobo.exit() 时尽力保存（125 万条指令，宿主退出请求不打断它）。
- `suspend`：可选：被控制中心等盖住。
- `resume`：可选：回到前台；之后还会收到 redraw 事件。

| e.type | 字段 |
|---|---|
| `key` | `source`: string, `key`: string, `gesture`: string, `long`: boolean, `claimed`: boolean |
| `action` | `id`: string, `index`: integer, `long`: boolean, `x`: integer, `y`: integer |
| `long_tap` | `x`: integer, `y`: integer |
| `tap` | `x`: integer, `y`: integer |
| `swipe` | `dir`: string, `x`: integer, `y`: integer |
| `redraw` | — |
| `resume` | — |
| `suspend` | — |
| `alarm` | `id`: integer |
| `reader` | `handle`: integer, `outcome`: string, `percent`: integer |
| `playback` | `handle`: integer, `state`: integer |
| `text` | `ok`: boolean, `value`: string |
| `timer` | `id`: integer |

能力名（`bobo.has`）：`canvas`, `ui`, `state`, `timer`, `time`, `random`, `locale`, `budget`, `input.key`, `input.key.long`, `ui.regions`, `input.touch`, `font.cjk`, `font.system`, `buttons.bind`, `reader.open`, `playback`, `alarm`, `haptic`, `input.text`, `api8`, `buttons.claim`, `reader.engine`, `reading.stats`, `home.books`, `book`, `key.up`, `key.down`, `key.confirm`

失败原因：`unavailable`, `denied`, `invalid`, `busy`, `io`, `limit`, `stale`（失败的调用返回 `nil, reason`）

别名：`bobo.clock` = `bobo.time`

- `bobo.api` = `8`：宿主运行时的 API 级别；不是应用声明的最低 api。
- `bobo.lua` = `Lua 5.5.1`：Lua 版本串。

## `bobo`

全局表 bobo。每次用前 bobo.has(cap) 查能力；失败的调用返回 nil, reason。

### `bobo.has(cap)`  （API 7）

能力是否可用（每次用前查，不要缓存）。未知能力为 false；没有 network。

- `cap`：string。能力名，见 capabilities
- 返回：boolean

### `bobo.screen()`  （API 7）

屏幕信息。scale：3.97 寸 1.0、4.7 寸 1.25；safe 去掉了 4.7 寸玻璃遮挡；顶部 status_h 留给系统状态栏；keys 是该宿主报告的键，不等于已出借；生成的应用只使用 up/down/confirm。

- 返回：{w, h, scale, status_h, touch, safe={x,y,w,h}, keys={...}, line_h={small, body, title, digits, digits_large}}

### `bobo.locale()`  （API 7）

系统语言。

- 返回："zh_CN" | "zh_TW" | "en"

### `bobo.budget()`  （API 7）

本次回调的预算与内存。长计算用 bobo.timer.after(0) 分片。

- 返回：{instructions, ms, used, elapsed_ms, heap, heap_used, heap_peak}

### `bobo.log()`  （API 7）

写日志（同 print，单条 ≤ 200 字节）。

- 返回：nothing

### `bobo.exit()`  （API 7）

结束应用（会调用 stop()）。

- 返回：nothing


## `bobo.canvas`

自绘。坐标是竖屏逻辑像素，只有 commit 才上屏。ink："black"（默认）/"white"/"light"/"dark"（后两者为有序抖动灰），也可传布尔。font："small"/"body"（默认）/"title" 为系统三档字号，"digits"/"digits_large" 为大号数字（只有空格、0–9、: . % / - + 与 ·）。

### `bobo.canvas.clear()`  （API 7）

整屏白，并清空命中区域。

- 返回：nothing

### `bobo.canvas.fill(x, y, w, h, [ink], [radius])`  （API 7）

实心或抖动灰填充，可圆角。

- `x`：integer
- `y`：integer
- `w`：integer
- `h`：integer
- `ink`：ink，可选，默认 `Ink::Black`
- `radius`：integer，可选，默认 `0`
- 返回：nothing

```lua
bobo.canvas.fill(20, 100, 200, 60, "black", 12)
```

### `bobo.canvas.rect(x, y, w, h, [{radius=, width=, fill=, ink=}])`  （API 7）

描边（width 1–16 px）或填充（fill=true）。

- `x`：integer
- `y`：integer
- `w`：integer
- `h`：integer
- `opts`：table，可选
  - `radius`：integer，默认 `0`
  - `width`：integer，默认 `1`
  - `fill`：boolean，默认 `false`
  - `ink`：ink
- 返回：nothing

```lua
bobo.canvas.rect(20, 100, 200, 60, {width = 2, radius = 12})
```

### `bobo.canvas.line(x1, y1, x2, y2, [{width=, ink=}])`  （API 7）

直线。

- `x1`：integer
- `y1`：integer
- `x2`：integer
- `y2`：integer
- `opts`：table，可选
  - `width`：integer，默认 `1`
  - `ink`：ink
- 返回：nothing

### `bobo.canvas.text(x, y, text, [{w=, bold=, align=, ink=, font=}])`  （API 7）

画一行文字，y 是行顶；有 w 时按 align 放在 [x, x+w) 里。不折行（折行用 ui.text 或 ui.wrap）。

- `x`：integer
- `y`：integer
- `text`：string
- `opts`：table，可选
  - `w`：integer，默认 `0`
  - `bold`：boolean，默认 `false`
  - `align`：string，取值 `left` / `center` / `right`
  - `ink`：ink
  - `font`：font
- 返回：integer（前进宽度）

```lua
bobo.canvas.text(0, 120, "25:00", {font = "digits_large", w = scr.w, align = "center"})
```

### `bobo.canvas.measure(text, [font], [bold])`  （API 7）

文字的前进宽度与行高。

- `text`：string
- `font`：font，可选，默认 `Font::Body`
- `bold`：boolean，可选
- 返回：w, h

### `bobo.canvas.line_height([font])`  （API 7）

某档字体的行高。

- `font`：font，可选，默认 `Font::Body`
- 返回：integer

### `bobo.canvas.missing(text, [font])`  （API 7）

第一个画不出来的字的码位（基础字形与系统字库都没有）；全部能画时返回 nil。出厂设备都装有系统字库，汉字都能显示；emoji 等少见符号可以先查。

- `text`：string
- `font`：font，可选，默认 `Font::Body`
- 返回：nil | integer

### `bobo.canvas.bitmap(bits, w, h, x, y, [{scale=, ink=}])`  （API 7）

1 位图：每行 (w+7)//8 字节、高位在前、1 = 墨；scale 1–16。

- `bits`：string。字节串
- `w`：integer
- `h`：integer
- `x`：integer
- `y`：integer
- `opts`：table，可选
  - `scale`：integer，默认 `1`
  - `ink`：ink
- 返回：nothing

### `bobo.canvas.icon(name, x, y, [{ink=}])`  （API 7）

系统图标（3.97 寸 32 px、4.7 寸 45 px，用 icon_size 取实际边长）：folder file file-text image book library blocks sun moon upload download bookmark refresh square home settings wifi more menu trash back notes。未知名字返回 false。

- `name`：string
- `x`：integer
- `y`：integer
- `opts`：table，可选
  - `ink`：ink
- 返回：boolean

### `bobo.canvas.icon_size(name)`  （API 7）

图标边长；未知图标返回 nil。

- `name`：string
- 返回：nil | integer

### `bobo.canvas.commit([{mode=, rects=}])`  （API 7）

上屏。不给 rects 时用自上次提交以来画过的范围；矩形是提示（最多 16 个），宿主可合并。mode="half" 在自然停顿处请求一次清残影（换页、开局、结果页）。

- `opts`：table，可选
  - `mode`：string，取值 `half` / `fast`
  - `rects`：table。{{x, y, w, h}, ...}
- 返回：nothing

```lua
bobo.canvas.commit{rects = {{x, y, w, h}}, mode = "fast"}
```

### `bobo.canvas.request_full()`  （API 7）

请求一次全刷，由宿主决定时机（下一次 commit 改为 half）。宿主另外每 30 次快刷自动补一次 half。

- 返回：nothing


## `bobo.ui`

语义组件与命中区域。命中区域每屏最多 64 个，canvas.clear() 清空；点在区域里时应用收到 {type="action", id=, index=}。推荐用 SDK 的 kit.lua 组件库（统一视觉、焦点、刷新），它建立在这些函数之上。

### `bobo.ui.region(id, x, y, w, h, [index])`  （API 7）

登记命中区域；点在区域里 → action 事件（后登记的优先）。满 64 个返回 nil, "limit"。

- `id`：string。≤ 31 字节
- `x`：integer
- `y`：integer
- `w`：integer
- `h`：integer
- `index`：integer，可选，默认 `0`。同一 id 下的序号，随 action 事件送回
- 返回：true | nil, "limit"
- 失败：`nil, reason`（limit）

### `bobo.ui.clear_regions()`  （API 7）

清空命中区域。

- 返回：nothing

### `bobo.ui.hit(x, y)`  （API 7）

某点落在哪个区域。

- `x`：integer
- `y`：integer
- 返回：id, index | nothing

### `bobo.ui.wrap(text, w, [font], [bold])`  （API 7）

折行（中文逐字、西文按词，识别 \n），最多 64 行。

- `text`：string
- `w`：integer
- `font`：font，可选，默认 `Font::Body`
- `bold`：boolean，可选
- 返回：{line, ...}

### `bobo.ui.text({x=, y=, w=, max_lines=, gap=, bold=, align=, ink=, font=, text=})`  （API 7）

画折行文字；超出 max_lines 时末行加「…」。

- `opts`：table
  - `x`：integer，默认 `si.safe.x`
  - `y`：integer，默认 `si.safe.y`
  - `w`：integer，默认 `si.safe.x + si.safe.w - x`
  - `max_lines`：integer，默认 `0`
  - `gap`：integer，默认 `0`
  - `bold`：boolean，默认 `false`
  - `align`：string，取值 `left` / `center` / `right`
  - `ink`：ink
  - `font`：font
  - `text`：string。必填
- 返回：height, lines

### `bobo.ui.button({h=, w=, x=, y=, index=, primary=, selected=, id=, text=, font=})`  （API 7）

系统样式按钮：主按钮/选中为黑色胶囊白字，其余为粗体字；有 id 时自动登记区域。kit.lua 的 K.button 是更完整的版本（描边、焦点环）。

- `opts`：table
  - `h`：integer，默认 `c.lineHeight(font) + px(si, 24)`
  - `w`：integer，默认 `c.measure(font, text, true) + px(si, 48)`
  - `x`：integer，默认 `si.safe.x`
  - `y`：integer，默认 `si.safe.y`
  - `index`：integer，默认 `0`
  - `primary`：boolean，默认 `false`
  - `selected`：boolean，默认 `false`
  - `id`：string
  - `text`：string
  - `font`：font
- 返回：{x, y, w, h}

### `bobo.ui.list({x=, y=, w=, row_h=, selected=, first=, rows=, id=, font=, items=})`  （API 7）

列表：选中行反色，每行登记 (id, 序号)。

- `opts`：table
  - `x`：integer，默认 `si.safe.x`
  - `y`：integer，默认 `si.safe.y`
  - `w`：integer，默认 `si.safe.x + si.safe.w - x`
  - `row_h`：integer，默认 `c.lineHeight(font) + px(si, 28)`
  - `selected`：integer，默认 `0`
  - `first`：integer，默认 `1`
  - `rows`：integer，默认 `fit`
  - `id`：string
  - `font`：font
  - `items`：table。{"文本" | {text=, detail=}, ...}
- 返回：height, rows

### `bobo.ui.dialog({title=, text=, buttons=})`  （API 7）

对话框：背景加网点（不擦原画面）+ 白色面板；清空旧区域，只登记自己的按钮（最多 3 个，最后一个为主按钮）。

- `opts`：table
  - `title`：string
  - `text`：string
  - `buttons`：table。{{id=, text=}, ...}
- 返回：{x, y, w, h}

### `bobo.ui.show({title=, lines=})`  （API 7，不推荐：新应用用 canvas + kit.lua）

M1 草案的整屏文字帧（兼容用）：清屏、标题、逐行折行、提交。

- `opts`：table
  - `title`：string
  - `lines`：table。字符串数组
- 返回：true


## `bobo.state`

本机键值存档：键 [a-z0-9][a-z0-9._-]{0,95}，值 ≤ 2048 字节，≤ 128 个键，合计 ≤ 64 KiB。写入落盘后才返回 true。

### `bobo.state.get(key)`  （API 7）

读一个键：未设置返回 nil（只有一个值）；读取失败 nil, "io"；键不合法 nil, "invalid"。

- `key`：string
- 返回：string | nil
- 失败：`nil, reason`（invalid, io）

### `bobo.state.set(key, [value])`  （API 7）

写一个键：值为字符串/数字/布尔（存为字符串），nil = 删除。返回 true 时已落盘；失败时内存中的值回滚。

- `key`：string
- `value`：string|number|boolean|nil，可选
- 返回：true
- 失败：`nil, reason`（invalid, io, limit）

### `bobo.state.delete(key)`  （API 7）

删除一个键。

- `key`：string
- 返回：true
- 失败：`nil, reason`（invalid, io, limit）

### `bobo.state.keys([prefix])`  （API 7）

排序后的键数组。

- `prefix`：string，可选，默认 `""`
- 返回：{key, ...}
- 失败：`nil, reason`（io）


## `bobo.time`

时钟。bobo.clock 是旧名（API 7 M1 草案），新代码用 bobo.time。

### `bobo.time.ms()`  （API 7）

单调毫秒（开机以来）。

- 返回：integer

### `bobo.time.now()`  （API 7）

UTC 秒；时钟从未校准时返回 nil（要处理）。

- 返回：integer | nil

### `bobo.time.tz()`  （API 7）

本地时区偏移秒（含夏令时）。本地日期 = (now + tz) // 86400。

- 返回：integer


## `bobo.timer`

单次计时器，同时最多 8 个；到点以 {type="timer", id=} 事件送达。

### `bobo.timer.after(ms)`  （API 7）

单次计时器，0–86400000 ms；after(0) = 下一轮继续（分片计算）。到点收到 {type="timer", id=}。满 8 个返回 nil, "limit"。

- `ms`：integer（0..86400000 ms）
- 返回：id
- 失败：`nil, reason`（limit）

### `bobo.timer.cancel(id)`  （API 7）

取消计时器。

- `id`：integer
- 返回：boolean


## `bobo.random`

离线随机种子（math.random 已用它播种）。

### `bobo.random.seed()`  （API 7）

64 位随机种子（硬件随机数 + 计时器，断网可用，不是密码学接口）。

- 返回：integer


## `bobo.alarm`

定时提醒（当前固件为桩：返回 unavailable）。

### `bobo.alarm.at(utc, [{title=}])`  （权限 `alarm`，**stub**，API 7）

定时提醒。应用不在前台时不运行脚本，只由系统提醒。当前固件返回 nil, "unavailable"。

- `utc`：integer
- `opts`：table，可选
  - `title`：string
- 返回：id
- 失败：`nil, reason`（busy, denied, io, unavailable）

### `bobo.alarm.cancel(id)`  （权限 `alarm`，**stub**，API 7）

取消提醒。

- `id`：integer
- 返回：true
- 失败：`nil, reason`（busy, denied, io, unavailable）


## `bobo.haptic`

振动。

### `bobo.haptic.pulse([ms])`  （权限 `haptic`，API 7）

振动一次（受用户「振动」设置约束），≥ 60 ms 为长振。

- `ms`：integer，可选，默认 `30`（1..500 ms）
- 返回：true
- 失败：`nil, reason`（busy, denied, io, unavailable）


## `bobo.buttons`

前台按键。API 7 的 bind 是改写上 / 下键，并不提供物理确认键。API 8 另可按实际能力借键；触屏操作不可依赖借键成功。

### `bobo.buttons.bind(source, gesture, [action])`  （权限 `buttons`，API 7）

把侧键 up/down 的短按或长按改写为另一个逻辑键（如 "confirm"），只在本应用前台时生效；action 为 nil 或 "none" 时解绑；gesture "double" 返回 unavailable。

- `source`：string，取值 `up` / `down`
- `gesture`：string，取值 `short` / `long` / `double`
- `action`：string，可选，默认 `nullptr`，取值 `up` / `down` / `left` / `right` / `confirm` / `back` / `none`
- 返回：true
- 失败：`nil, reason`（denied, invalid, limit, unavailable）

### `bobo.buttons.unbind(source, gesture, [action])`  （权限 `buttons`，API 7）

解绑。

- `source`：string，取值 `up` / `down`
- `gesture`：string，取值 `short` / `long` / `double`
- `action`：string，可选，默认 `nullptr`
- 返回：true
- 失败：`nil, reason`（denied, invalid, limit, unavailable）

### `bobo.buttons.claim({back_edge=, keys=, gestures=})`  （权限 `buttons`）

前台借键。请求前检查 bobo.has("buttons.claim") 及 available()；用返回的 keys 确认可选快捷键。生成的应用只用 up/down/confirm，以触屏为主，权限被拒或没有确认键都可完整使用。

- `opts`：table
  - `back_edge`：string，取值 `narrow`。不指定则保留系统默认返回区域
  - `keys`：table，元素：`up` / `down` / `confirm`。键名数组；生成应用仅用 up / down / confirm
  - `gestures`：table，元素：`short` / `long` / `double`
- 返回：{keys={...}, gestures={...}} | nil, reason
- 失败：`nil, reason`（busy, denied, invalid, io, unavailable）

### `bobo.buttons.release()`

归还本次借键，不移除触屏操作。

- 返回：true | nil, reason
- 失败：`nil, reason`（busy, io, unavailable）

### `bobo.buttons.available()`

查询每个可借逻辑键对应的手势数组，不表示已获准；未列出的键不可借。

- 返回：{[key] = {gesture, ...}}


## `bobo.reader`

用系统阅读器打开应用自带的内容（当前固件为桩）。

### `bobo.reader.open(ref)`  （权限 `reader.open`，**stub**，API 7）

用系统阅读器打开应用自带的内容（ref 为相对应用目录的路径）。结果事件 {type="reader", handle, outcome, percent}。当前固件返回 nil, "unavailable"。

- `ref`：string
- 返回：handle
- 失败：`nil, reason`（busy, denied, io, unavailable）


## `bobo.input`

系统输入法。

### `bobo.input.text([{max=, title=, initial=}])`  （API 7）

打开系统键盘（盖在应用上，不阻塞）；结果以 {type="text", ok=, value=} 事件送回，之后还会收到 resume / redraw。同一时间只能开一个（再调用返回 nil, "busy"）。系统键盘目前不能输入中文。

- `opts`：table，可选
  - `max`：integer，默认 `256`。1–1024 字节
  - `title`：string
  - `initial`：string。≤ 1024 字节
- 返回：true
- 失败：`nil, reason`（busy, io, unavailable）


## `bobo.playback`

系统播放服务（当前固件为桩）。

### `bobo.playback.play(refs)`  （权限 `playback`，**stub**，API 7）

播放应用自带的音频（一个或一组 ref，最多 8 个）。当前固件返回 nil, "unavailable"。

- `refs`：string|table
- 返回：handle
- 失败：`nil, reason`（busy, denied, io, unavailable）

### `bobo.playback.pause(handle)`  （权限 `playback`，**stub**，API 7）

暂停。

- `handle`：integer
- 返回：true
- 失败：`nil, reason`（busy, denied, io, unavailable）

### `bobo.playback.resume(handle)`  （权限 `playback`，**stub**，API 7）

继续。

- `handle`：integer
- 返回：true
- 失败：`nil, reason`（busy, denied, io, unavailable）

### `bobo.playback.stop(handle)`  （权限 `playback`，**stub**，API 7）

停止。

- `handle`：integer
- 返回：true
- 失败：`nil, reason`（busy, denied, io, unavailable）

### `bobo.playback.next(handle)`  （权限 `playback`，**stub**，API 7）

下一首。

- `handle`：integer
- 返回：true
- 失败：`nil, reason`（busy, denied, io, unavailable）

### `bobo.playback.query(handle)`  （权限 `playback`，**stub**，API 7）

播放状态。

- `handle`：integer
- 返回：{state="stopped"|"playing"|"paused"|"interrupted", index, count}
- 失败：`nil, reason`（busy, denied, io, unavailable）


## `bobo.book`

### `bobo.book.size()`

查询作为引擎打开的文件大小。

- 返回：bytes | nil, reason
- 失败：`nil, reason`（busy, io, unavailable）

### `bobo.book.read(offset, len)`

按偏移读取作为引擎打开的文件。

- `offset`：integer（offset 0..2^31-1）
- `len`：integer（length 0..65536）
- 返回：string | nil, reason
- 失败：`nil, reason`（busy, io, unavailable）

### `bobo.book.position(ref, [progress])`  （权限 `reader.engine`）

写书中位置。

- `ref`：string
- `progress`：integer，可选，默认 `-1`
- 返回：true | nil, reason
- 失败：`nil, reason`（busy, denied, invalid, io, unavailable）


## `bobo.reading`

### `bobo.reading.begin(key, [title])`  （权限 `reading.stats`）

开始阅读计时。

- `key`：string
- `title`：string，可选，默认 `""`
- 返回：true | nil, reason
- 失败：`nil, reason`（busy, denied, io, unavailable）

### `bobo.reading.page()`  （权限 `reading.stats`）

报告阅读活动。

- 返回：true | nil, reason
- 失败：`nil, reason`（busy, denied, io, unavailable）

### `bobo.reading.visible([visible])`  （权限 `reading.stats`）

报告正文是否可见。

- `visible`：boolean，可选
- 返回：true | nil, reason
- 失败：`nil, reason`（busy, denied, io, unavailable）

### `bobo.reading.finish()`  （权限 `reading.stats`）

结束阅读计时。

- 返回：true | nil, reason
- 失败：`nil, reason`（busy, denied, io, unavailable）


## `bobo.home`

### `bobo.home.put({progress=, key=, title=, author=, ref=, cover=})`  （权限 `home.books`）

向首页最近阅读提交本应用条目。

- `arg1`：table
  - `progress`：integer，默认 `-1`
  - `key`：string
  - `title`：string
  - `author`：string
  - `ref`：string
  - `cover`：string
- 返回：true | nil, reason
- 失败：`nil, reason`（busy, denied, io, unavailable）

### `bobo.home.remove(key)`  （权限 `home.books`）

移除本应用的一个首页条目。

- `key`：string
- 返回：true | nil, reason
- 失败：`nil, reason`（busy, denied, io, unavailable）

### `bobo.home.clear()`  （权限 `home.books`）

移除本应用的首页条目。

- 返回：true | nil, reason
- 失败：`nil, reason`（busy, denied, io, unavailable）
