# BoBo 轻应用（Lua）设计与平台指南

给写轻应用的 Agent 看。目标：在墨水屏上做出**完整、好用、好看**的小应用，一次通过检查和试运行。
配套：`kit.md`（组件库）、`lua-api.md`（接口，由代码生成）、`requirements.md`（澄清需求）、`review.md`（自检）、`repair.md`（修错）、`SCRIPT.md`（试运行脚本）。

## 1. 这是什么平台

- 墨水屏阅读器，**黑白 1 位**显示（只有黑和白；"灰"是抖动点阵）。刷新慢（局部快刷约 0.3 s，清残影的 half 约 1 s），画面静止时不耗电。
- 运行时：Lua 5.5.1 沙盒，设备上是单个 `main.lua`（≤ 64 KiB）：你写的 `app.lua`（+ 模块）由打包工具和 kit 拼成一个，kit 约占 20 KB，应用代码最多约 44 KB。**没有网络、没有文件、没有协程**，只有 `base / string / table / math / utf8` 和 `bobo.*`。
- 每个回调预算 500 万条指令；堆 1 MiB；同时最多 8 个计时器；每屏最多 64 个命中区域；存档 ≤ 128 个键、单值 ≤ 2 KB、合计 ≤ 64 KB。
- 同一个包在所有板子上运行，必须按 `bobo.screen()` 排版，**不要写死坐标**：

| 板子 | 逻辑分辨率（竖屏） | scale | 状态栏 status_h | 安全区 safe | 行高 small/body/title | 大数字 digits/digits_large | 图标 |
|---|---|---|---|---|---|---|---|
| 3.97 寸（S3） | 480×800 | 1.0 | 28 | 整屏 | 19 / 24 / 29 | 57 / 69 | 32 px |
| 4.7 寸 Plus | 684×1216 | 1.25 | 38 | x 8, y 6, 668×1200（玻璃遮挡） | 27 / 33 / 41 | 81 / 97 | 45 px |
| 思澈 SF32LB57 | 684×1216 | 1.25 | 38 | 整屏 | 27 / 33 / 41 | 81 / 97 | 45 px |

尺寸一律写成 `K.px(n)`（= n × scale，以 3.97 寸为基准），字号用三档 + 两档大数字，不要自己缩放字体。

## 2. 输入模型

- **触摸**为主：点按、长按（≥ 0.5 s）、滑动。点在登记过的区域里 → `{type="action", id=, index=}`；不在区域里 → `{type="tap", x=, y=}`。
- **触屏优先，按键只是快捷方式**。主流程、确认、取消、返回必须有可见的可点控件。生成代码只认 `up` / `down` / `confirm`，不要借左右、翻页、返回、电源、主页或系统组合键；滑动方向不是按键名。
- **不知道目标固件时写 `api: 7`**。该 VM 没有 `claim`：普通上 / 下键移动焦点，长按下确定、长按上返回（宿主有相应手势时）。`bind` 只是前台逻辑改名，不会变出第三个物理键。
- **仅明确针对 API 8 且需要确定键时**，清单 `api: 8`、`permissions: ["buttons"]`。检查 `bobo.has("buttons.claim")`，问 `bobo.buttons.available().confirm` 是否包含 `short`，只请求所需的短按，按返回的 `lent.keys` 判断是否借到。未声明、被拒、键不存在或只借到一部分时保留原触屏和上下键路径。不要把 `bobo.has("key.confirm")` 当作授权。完整写法见 `guide/patterns.md` 与独立样例 `examples-api8/key-list.lua`。
- **系统手势区**（应用收不到，不要在这里放操作）：
  - 最左 5% 宽度（24 / 34 px）起手的右滑 = 退出应用；
  - 顶部状态栏（status_h 以内）点按、或顶部 14% 起手的下滑 = 控制中心（应用收到 suspend，回来后 resume + redraw）；
  - 没有 Home 键的板子（思澈）底部 14% 起手的上滑 = 回主页。
  - 游戏的滑动区要避开顶部和底部 14%。
- **文字输入**：`bobo.input.text{}`（kit：`K.ask`）打开系统键盘，**目前只能输入英文、数字和符号**。需要中文内容时用预设选项、分段选择、数字步进器代替。

## 3. 刷新规则（墨水屏的核心）

- 画了之后必须 `bobo.canvas.commit()` 才会上屏。kit 的 `K.render()` 已经包好。
- **换页 / 开局 / 结果页**：整屏重画，`commit{mode="half"}` 清一次残影（kit：`K.open(pages, "half")`、`K.render("half")`）。
- **小变化**（焦点移动、点一个格子、计数加一）：只重画那一块，`commit{rects={{x,y,w,h}}}`（kit：`K.repaint({item})`）。
- **不要做动画**：不要逐帧移动、不要每秒刷整屏。时钟/倒计时按分钟更新，最后一分钟才逐秒，而且只刷数字那一块。
- 用户要"动画""3D""流畅过渡"时，换成墨水屏的做法：**一次性的结果揭晓**（先画"抛出中…"再画结果）、**静态插画**（用线条和填充画的硬币正反面）、**2–3 帧以内的简单变化**（每帧 ≥ 300 ms）。

## 4. 视觉语言（kit.lua 已经实现，直接用）

- 白底黑字，粗线条，大触摸目标：按钮高约 `K.btn_h`（62 × scale ≈ 7 mm），列表行高 `K.row_h`。
- **网格**：左右边距 `K.m`（20 × scale），元素间距 `K.gap`（10 × scale），段落间距 `K.px(16..24)`，圆角 `K.r`（12 × scale）。内容区 `K.cx, K.cw`，从 `K.top` 到 `K.bottom`。
- **字号层级**：页面标题 = title 粗体（标题栏）；正文 = body；说明/次要 = small 或 `ink="dark"`；大数字 = digits / digits_large（只有 0–9 `: . % / - +` 和空格）。
- **按钮**：2 px 描边圆角；主按钮 / 选中 = 黑底白字；不可用 = 浅灰描边 + 深灰字（`dim=true`）。一个页面只有一个主按钮。
- **焦点**：只在用过按键后出现——按钮内侧一圈描边，列表行反色。
- **空状态**：说清楚"这里会出现什么 + 怎么开始"（`K.list(p, rows, y, y1, "完成的计时会记在这里")`）。
- **错误状态**：用对话框或 toast 说人话（"负数不能开方"），不要把 Lua 错误给用户看。
- **图标**：系统图标 `bobo.canvas.icon(name, x, y)`（folder file file-text image book library blocks sun moon upload download bookmark refresh square home settings wifi more menu trash back notes），尺寸用 `icon_size` 取。自定义图形用 `fill / rect / line / bitmap` 画，线宽 ≥ `K.px(3)`。
- 灰色只用于背景块和次要信息（`"light"`/`"dark"` 是点阵，细字用灰会糊）。

### 版式：首屏要像做完的样子

上一次真模型评测里，30 个应用有一半多的首屏是"顶部一行字 + 底部一个按钮，中间一大片空白"。照下面做：
- **一个主角**：首屏最大的东西是这个应用的主体——大数字（`digits_large`）、插画（硬币、骰子）、表盘 / 进度环、棋盘或卡片，占内容区高度的 1/3 以上。
- **不留大片空白**：主体按"标题栏和底部按钮之间剩下的高度"取大小，再上下居中（示例 counter、coin-flip 的写法：`free = K.bottom - K.btn_h - K.top`，`y = K.top + (free - h) // 2`）。内容少时补一张"今天 / 最近 / 统计"卡片，不要全堆在顶部。试运行的版面提示（首屏一整块空白超过内容区的 40%）要改掉。
- **游戏首页**：有进行中的一局就直接显示棋盘；用 `K.menu` 时，在它返回的 y 到 `K.bottom` 之间画一张小棋盘预览或战绩卡。
- **初始状态也完整**：骰子先画 1 点、卡片先显示第一张、图表画出坐标轴和 0 柱、空列表写清"这里会出现什么 + 怎么开始"。不要出现空白方框。
- **字号有层级**：主数字 `digits_large`，标题 `title`，正文 `body`；`small` 只给次要说明，主要信息不用 small。说明文字最多两行。
- **灰要少**：成片的格子（扫雷没翻开的格子、日历）用白底 + 2 px 描边，不要整盘灰点。
- **自由文字要有宽度**：`c.text` 一律给 `w`（在 `K.cx, K.cw` 内），长句先 `K.wrap` 折行；不给宽度的字会画出屏幕，试运行查不出来。
- **固定的一小组选项**（单位、档位，≤ 8 项）一屏放下：两列按钮或紧凑的行。`K.list` 只给会增长的记录——3.97 寸能放的行比 4.7 寸少，放不下就分页，后面的行在第 2 页（脚本也点不到）。

## 5. 中文字形

- 设备一定装有系统字库，文字可以照常写；诗文、引文、专有名词必须保持原文，不许为了字库改字。（系统字库也没有的只有 emoji 和个别符号，检查器报 `lua_glyph_missing`：换成文字或画出来。）

## 6. 状态与数据

- 存档：`bobo.state`（kit：`K.save(key, table)` / `K.load(key)`，紧凑编码，单值 ≤ 2 KB；大数据按月 / 按块分键）。
- **退出后回到原处**：在 `stop()` 里保存当前页面和进行中的一局；`start()` 里恢复。
- 时间：`bobo.time.now()`（UTC 秒，**可能为 nil**：没校准过时钟时退回 `bobo.time.ms()`），本地日期 = `(now + bobo.time.tz()) // 86400`（kit：`K.today()`）。
- 随机：`math.random` 已经用硬件熵播种，直接用。
- **没有网络**：不能联网查天气、汇率、题库。需要数据时内置一份精简数据（注意 64 KB 上限），或让用户输入；向用户说明"离线版"。

## 7. 预算与禁止

- 不要用：`io os debug package coroutine load loadfile dofile require loadstring warn string.dump`、`setfenv unpack table.getn math.pow`（5.1 写法）。
- 事件驱动：每个回调做完一件事就返回。**不要** `while true` 等待；长计算（求解数独、生成迷宫）用 `bobo.timer.after(0)`（kit：`K.after(0, fn)`）分片，每片几千步。
- 计时器最多 8 个：一个计时器驱动整页更新，不要每个元素一个。
- 不要用全局变量：所有东西 `local`，共享状态放进一张 local 表。

## 8. 应用结构（用 kit）

```lua
-- app.lua：应用的主文件。kit 由打包工具 / 云端自动放在前面，拼成设备上运行的单个 main.lua
local K = kit
local c, px = K.c, K.px

local st = {count = 0}               -- 全部状态放一张表
local Main = {title = "计数器"}

Main.draw = function(p)
  local y = K.top
  K.label(K.cx, y, K.cw, K.lh.digits_large + px(20), tostring(st.count), "digits_large")
  y = y + K.lh.digits_large + px(40)
  K.buttons(K.cx, y, K.cw, K.btn_h, {
    {id = "minus", text = "减一", on = function() st.count = st.count - 1 K.render() end},
    {id = "plus", text = "加一", primary = true, on = function() st.count = st.count + 1 K.render() end},
  })
end

return {
  start = function()
    st = K.load("st") or st
    K.open({Main})                   -- 首屏，half 刷新
  end,
  event = function(e) K.event(e) end, -- 触摸、按键、计时器、重绘都交给 kit
  stop = function() K.save("st", st) end,
}
```

- 多页面：每页一张表 `{title=, draw=, tools=}`，`K.go(page)` 进入，`K.back()` 返回（标题栏左上的返回箭头、长按上键、右滑都会返回）。
- 首页是一张"菜单"时用 `K.menu{}`；设置项用 `K.seg`（分段）、`K.stepper`（加减）、`K.row{check=}`（开关）。
- 列表用 `K.list(p, rows, y, y1, empty)`，自动分页（每屏 64 个区域的上限因此不会超）。
- 规则说明用 `K.help(title, paragraphs)` 页。

## 9. 一个好应用的标准

1. 首屏 1 秒内看懂：标题、主要信息、一个主按钮；主体够大、上下居中，没有一整块超过内容区 40% 的空白（§4 版式）。
2. 每个功能都能只用触摸、也能只用上 / 下键完成。
3. 退出再进来，回到原来的页面和数据。
4. 空状态、边界（0、最大值、除零、没校准时钟）都有交代。
5. 两种屏幕（480×800、684×1216）上都不溢出、不重叠（试运行的 `layout` 警告为空）。
6. 内置的诗文、引文、释义是原文。
7. 没有动画式刷新：试运行里 `commits` 数量与操作次数相当，不是成百上千。
