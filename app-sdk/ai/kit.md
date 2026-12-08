# kit.lua 组件库参考

`app-sdk/luakit/kit.lua`（同一份也在 `tools/luasim-wasm/dist/kit.lua`）。打包时自动放在应用代码（`app.lua`）前面，代码里直接用 `kit`，习惯第一行写 `local K = kit`；不要把 kit 的代码复制进应用。
kit 统一了视觉（标题栏、按钮、行、对话框）、焦点与按键、局部刷新、存档。**能用 kit 的地方就用 kit**，只在画棋盘、表盘、图表这类自定义内容时直接调 `bobo.canvas`。

## 1. 尺寸与常量（都已按屏幕缩放）

| 名字 | 含义 |
|---|---|
| `K.px(n)` | n × scale，四舍五入（以 3.97 寸为基准写尺寸） |
| `K.c` | `bobo.canvas` |
| `K.scr` | `bobo.screen()` |
| `K.lh` | 行高表：`K.lh.small / body / title / digits / digits_large` |
| `K.x0, K.w` | 安全区左边与宽度 |
| `K.y0` | 状态栏下沿（标题栏从这里开始） |
| `K.y1` | 安全区底边 |
| `K.top` | 内容区顶（标题栏下面再留 14） |
| `K.bottom` | 内容区底（安全区底边上 14） |
| `K.cx, K.cw` | 内容区左边与宽度（左右各留 `K.m`） |
| `K.m` | 页边距 20 |
| `K.gap` | 元素间距 10 |
| `K.r` | 圆角 12 |
| `K.bar_h` | 标题栏高 |
| `K.btn_h` | 按钮高 62 |
| `K.row_h` | 列表行高 |

## 2. 页面

页面就是一张表：

```lua
local Page = {
  title = "标题",                                -- 标题栏粗体文字
  tools = {{text = "记录", on = function() K.go(Records) end}},  -- 标题栏右侧的小按钮（可选）
  draw = function(p) ... end,                    -- 画内容（K.top 到 K.bottom 之间）
  enter = function(p) ... end,                   -- 从下一页返回到这一页时（可选）
  key = function(p, e) return handled end,       -- 页面自己处理按键（游戏用，可选）
  swipe = function(p, e) return handled end,     -- 页面自己处理滑动（可选）
  tap = function(p, e) end,                      -- 点在任何控件之外（可选）
  action = function(p, e) end,                   -- 自己用 ui.region 登记的区域被点（可选）
}
```

| 函数 | 作用 |
|---|---|
| `K.open(pages [, mode])` | 设置页面栈并画最后一页，默认 `"half"` 清残影。`start()` 里用：`K.open({Main})` 或恢复到 `{Main, Detail}` |
| `K.go(page)` | 进入下一页（快刷） |
| `K.replace(page)` | 替换当前页 |
| `K.back()` | 回上一页；在第一页时退出应用。标题栏左上的箭头、长按上键、从屏幕中间右滑都会调用它 |
| `K.render([mode])` | 重画当前页（状态变了以后调用）；`"half"` 清残影 |
| `K.page()` | 当前页 |
| `K.event(e)` | 把 `event(e)` 整个交给 kit：点按、按键焦点、滑动返回、计时器回调、键盘结果、重绘 |
| `K.help(title, {段落, ...})` | 生成一个"说明"页（自动分页），用 `K.go(K.help(...))` 打开；`K.KEYS` 是按键说明的标准段落 |

## 3. 控件（在 `draw` 里调用；每个都自动登记命中区域、参与按键焦点）

```lua
K.button{x=, y=, w=, h=K.btn_h, text="开始", on=fn, primary=true, sel=false, dim=false,
         font="body", hold=fn, id="start", idx=1}
```
- `primary` / `sel`：黑底白字（每页只一个主按钮；`sel` 表示选中态）。`dim`：不可用的样子（`on` 仍会被调用，自己判断）。
- `id` / `idx`：命中区域的名字（试运行脚本用 `tap_id start` 点它）；不写时自动编号。
- `hold`：长按时调用（不写则长按 = 点按）。

```lua
K.buttons(x, y, w, h, {{text=, on=, primary=, sel=, dim=, id=}, ...} [, font])
```
一行等宽按钮（底部的"开始 / 重置"）。

```lua
K.seg(x, y, w, h, {"3×3", "4×4", "5×5"}, selectedIndex, function(i) ... end [, font, id])
```
分段选择（一眼看到全部选项）。

```lua
K.row{y=, text="提醒", sub="每天 21:00", detail="开", on=fn, hold=fn, check=true|false|nil,
      chevron=true, bold=false, id=, idx=}
```
列表行：左边文字（可带小字 `sub`），右边数值 `detail`，`chevron` = 进入下一页的 `›`，`check` = 左侧复选框（true 打勾）。行与行之间有点状分隔线，焦点时反色。

```lua
local y2 = K.list(p, rows, y, y1, "空的时候显示的话")
```
在 `[y, y1)` 里放一组 `K.row` 的参数表 `rows`，放不下时自动分页（底部"上一页 / 2/5 / 下一页"，上下滑也能翻页）。`p` 是当前页（记住翻到第几页）。
只给会增长的记录用；固定的一小组选项（单位、档位，≤ 8 项）用两列按钮或紧凑的行一屏放下——3.97 寸能放的行比 4.7 寸少，分页后第 2 页的行用户要翻才看得到，试运行脚本也点不到。

```lua
local y2 = K.menu{cont="继续 第 3 关", on_cont=fn, new="新一局", on_new=fn,
                  settings={{label="难度", labels={"简单","普通","困难"}, sel=2, pick=function(i) end, id="lv"}},
                  cycles={{label="先手", labels={"我","电脑"}, sel=1, pick=fn, id="first"}},
                  rows={{id="rules", text="玩法", on=fn}, {id="stats", text="记录", detail="12 局", on=fn}}}
```
游戏首页：大号"继续 / 新一局"按钮、分段设置、一行一按就轮换的设置、进入下一页的行。首页下半部不要空着：
加 `card=function(x, y, w, h) ... end`，kit 把设置和行排到页底，主按钮随剩余高度变高，剩下的高度整块交给 `card`
（放在最上面，通常调用 `K.card` 画预览 + 战绩）。不写 `card` 时返回值 `y2` 是画到的位置，可以自己在下面画。

```lua
K.card(x, y, w, h, function(px, py, pw, ph) ... end, {{"128", "最高分"}, {"3:05", "最快"}, {"12", "局数"}})
```
战绩卡：圆角框，左（3.97 寸）或上（4.7 寸）是预览（回调在给定的框里画进行中的棋盘或示意图），旁边 / 下面是最多四个数。
数字只能用大号数字字体有的字符（空格、0–9、`: . % / - + ·`），没有记录写 `"-"` 或 `"--:--"`；字号按空间自动选。
- `K.num_font(h, w, {"2048", ...})`：放得进高 h、宽 w 的最大数字字体（`digits_large` → `digits` → `title` → `body`）。
- `K.mini_grid(x, y, w, h, cols, rows, function(i, cx, cy, s) ... end, gap)`：在框里居中画 cols × rows 个边长 s 的方格（预览棋盘）。

```lua
local y2 = K.stepper(y, "时长", "25 分", decFn, incFn)
```
`[−] 值 [+]` 一行（id 为 `dec` / `inc`）。

```lua
K.add{x=, y=, w=, h=, paint=function(it, focused) ... end, on=fn, hold=fn, id=, idx=}
```
自定义控件（棋盘格子、表盘、卡片）：`paint` 自己画（`focused` 为真时画焦点样子），kit 负责命中、焦点、局部刷新。
不写 `on` 的控件是"被动"的（状态行、表盘、由页面自己用按键驱动的棋盘）：照样能 `K.repaint`，但上 / 下键的焦点跳过它，
换页后焦点自动落在第一个能用的控件上。
- `K.repaint({item, ...})`：只重画这些控件并局部刷新（计时器每分钟更新表盘就用它）。
- `K.focused()`：当前焦点控件。

## 4. 绘图小工具

| 函数 | 作用 |
|---|---|
| `K.label(x, y, w, h, text, font, bold, ink)` | 在框里居中一行字（放不下时试运行会报 `FIT`） |
| `K.wrap(text, w, font)` | 折行，返回行数组 |
| `K.ring(x, y, w, h, white)` | 焦点环（自定义控件画焦点时用） |
| `K.clock(sec)` | `"m:ss"` |

## 5. 对话框与提示

```lua
K.dialog{title="时间到", text="倒计时 3:00 结束了。", buttons={
  {text="再来一次", on=function() ... end},
  {text="好", primary=true},
}}
```
盖在当前页上，只有它的按钮响应；按钮的 `on` 返回 true 表示它自己已经换页 / 重画了，否则 kit 关掉对话框并重画当前页。`K.modal()` 判断是否有对话框。

`K.toast("已保存")`：底部黑条提示，下次重画时消失。

## 6. 计时器、时间、存档、输入

| 函数 | 作用 |
|---|---|
| `K.after(ms, fn)` → id | 计时器到点调用 fn（经 `K.event`）；`K.after(0, fn)` = 下一轮继续（分片计算） |
| `K.cancel(id)` | 取消 |
| `K.today()` | 本地日期序号（天）；时钟没校准时为 nil |
| `K.save(key, value)` / `K.load(key)` | 存 / 读任意表（数字、字符串、布尔、嵌套表）；单个键编码后 ≤ 2 KB |
| `K.ask(title, initial, max, function(ok, value) end)` | 系统键盘（只能英文、数字、符号） |

## 7. 按键与焦点（kit 自动处理）

- 先提供可见的点按入口。上 / 下移动焦点；`confirm` 短按与长按下都激活当前焦点，没有焦点时第一次只显示焦点；长按上返回。双击和长按确认不会误触。kit 处理已送达的事件，不会自动要权限或借键。
- API 7 没有物理确认键借用。API 8 应用按需声明 `buttons`，在 `start` 查询能力并只借短按确认；没借到仍可完整触控。参见 `examples-api8/key-list.lua`（或 guide 的 patterns）。
- 有对话框时焦点只在对话框按钮间移动。
- 游戏要自己用按键时在页面里写 `key = function(p, e) ... return true end`（返回 true 表示已处理）。

## 8. 常见写法

```lua
-- 数据变了：存档 + 重画当前页
local function changed() K.save("st", st) K.render() end

-- 计时器每分钟更新一块表盘
local face
local function tick()
  K.after(60000, function() K.repaint({face}) tick() end)
end
Main.draw = function()
  face = K.add{x = K.cx, y = K.top, w = K.cw, h = px(200), paint = paint_face, on = function() end}
end

-- 结果页：清残影
K.go(Result)          -- 快刷进入
K.render("half")      -- 需要时再清一次残影
```
