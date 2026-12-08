# ink-* 轻应用（API 7）· luaapps2

13 个离线轻应用：10 个重做的样例 + 3 个新应用。每个包只有一个 `main.lua`（由 `src/` 拼成），不联网，所有数据存在本机 `bobo.state`。三种屏幕通用：3.97 寸（480×800）、4.7 寸 Plus（684×1216，玻璃遮挡安全区）、思澈 SF32LB57（684×1216，无遮挡）。

| 目录 | 名称 | 页面 | 引擎（已有测试） |
|---|---|---|---|
| ink-2048 | 合成2048 | 首页（继续 / 新一局 / 3×3–6×6 / 最高分 / 规则）→ 棋盘（滑动、按键、撤销一步、重开）→ 成功 / 结束 | `apps/game-2048/engine.lua` |
| ink-pairs | 记忆配对 | 首页（4×4 / 5×4 / 6×6）→ 卡片（点翻、按键焦点）→ 结果（步数、用时、星级）/ 记录 | `apps/memory-match/engine.lua` |
| ink-slide | 数字推盘 | 首页（3×3 / 4×4 / 5×5）→ 盘面（点同行同列整排推、滑动、按键）→ 还原 / 记录（最短步数、最快） | `src/slide.lua`（新，测试） |
| ink-lights | 关灯 | 首页（3×3–6×6）→ 盘面（点灯、提示、撤销、重开）→ 成功 / 记录 | `src/lights.lua`（新，GF(2) 求解，测试） |
| ink-sudoku | 数独 | 首页（入门 / 进阶 / 高手）→ 出题（计时器分片）→ 9×9（数字行、笔记、清除、撤销、提示、冲突标记）→ 完成 / 记录 | `apps/sudoku/engine.lua` |
| ink-nim | 拿石子 | 首页（排法、规则、对手、先手、记录）→ 对局（点石子选中、拿掉、电脑应手、撤销）→ 结果 | `src/nim.lua`（新，穷举验证） |
| ink-24 | 二十四点 | 首页（数字范围、记录）→ 题目（点数、运算、数；撤销、重来、答案、换题）→ 结果 | `apps/game-24/engine.lua` |
| ink-calc | 计算器 | 计算器（实时结果、括号、%、乘方、开方）→ 历史（取回、长按删、清空） | `apps/calculator/engine.lua` |
| ink-units | 单位换算 | 换算（类别、从、到、键盘、交换）→ 类别 / 单位列表 / 全部单位 / 收藏与最近 | `apps/unit-converter/engine.lua` |
| ink-dice | 随机工具 | 点数 / 正反 / 随机数（系统键盘输入范围）/ 选一个 → 历史 | `apps/dice-draw/engine.lua` |
| ink-timer | 计时器（新） | 倒计时（预设、微调）/ 秒表（计次）/ 专注（设置）→ 记录（近 7 天） | `src/clock.lua`（新）+ `apps/focus-timer/engine.lua` |
| ink-habits | 习惯打卡（新） | 今天（打卡、连续、本周）→ 习惯（统计、月历补打）→ 新建 / 编辑 / 删除 | `src/habits.lua`（新）+ `apps/countdown/engine.lua`（日期） |
| ink-ledger | 记账本（新） | 月份（合计、分类条、明细）→ 记一笔 / 改一笔（支出收入、键盘、分类、日期、备注、删除） | `src/ledger.lua`（新） |

## 统一视觉与操作（`luakit/kit.lua`，SDK 的标准组件库；参考 `ai/kit.md`）

- **标题栏**：左边返回箭头（上一页；第一页上 = 退出应用），粗体标题，右边是触摸快捷（`?`、`+`、`历史`……），下面 2 px 黑线。内容从 `status_h` 下面开始，避开 4.7 寸玻璃遮挡（`screen().safe`）。
- **控件**：按钮 2 px 圆角描边；主按钮 / 已选中 = 黑底白字。列表行：左文字（可带小字说明），右边数值，`›` 表示进入下一页，点状分隔线。分段选择（棋盘大小、级别）一眼看到全部选项。字号用系统三档（3.97：8/10/12 pt，4.7：10/12/15 pt）和大号数字，尺寸全部按 `screen().scale` 换算，按钮高约 7 mm。
- **首页不留白**（2.0.1）：七个游戏的首页用 `K.menu{card=}`：设置和行排到页底，主按钮随剩余高度变高，最上面一张战绩卡（`K.card`）——进行中的一局（或示意盘）的预览加该档的记录，数字字号按空间选；3.97 寸左图右数，4.7 寸上图下数。习惯打卡的今天页在习惯少时把打卡行加高，下面是本周卡（周一到周日每天完成几项 + 本周打卡、最长连续、今天完成率）；记账本在明细不满一页时放大合计、多列出分类，并加一张每日支出柱状卡；两者的空状态居中给出说明和主按钮。计时器三页是按剩余高度定大小的 60 格刻度表盘（走过的刻度加粗）；骰子按区域定大小居中；计算器空算式时结果区显示大号 0。
- **按键**（三个侧键：上一页 = 上，下一页 = 下，确定；API 7 的轻应用收不到确定键，宿主自己留着用，所以长按下 = 确定，长按上 = 返回上一页）：上 / 下移动焦点。焦点只在用过按键后出现：按钮内侧描一圈，列表行反色；不写 `on` 的控件（状态行、表盘、显示区）不进焦点顺序，换页后焦点落在第一个能用的控件上。游戏自己接管按键：2048、推盘里上 / 下 = 上下移，长按 = 左右；数独上 / 下在空格间走，长按下打开数字行。
- **返回**（API7 §3）：系统返回（返回键、最左 5% 右滑）结束应用，应用在 `stop()` 里存档；页面内返回用标题栏箭头、长按上键，或从屏幕中间向右滑（滑动游戏除外）。
- **刷新**：换页 = 一次快刷；焦点移动、点一个格子、计时数字只提交变了的矩形（超过 16 个合成一个）；启动和被盖住后重画请求一次 half 清残影。倒计时 / 专注每分钟变一次，最后一分钟才逐秒；只有秒表运行时逐秒。
- **存档**：每个应用把设置、记录和进行中的一局存进 `bobo.state`（`K.save` / `K.load` 的紧凑编码；超过 2048 B 的内容分键：数独 5 个键，记账按月分块），退出后回到同一页同一局。

## 构建、检查、测试（在固件仓库根目录）

```text
python app-sdk/tools/ink-apps/build.py                 # src/ -> main.lua，catalog.json -> app.json，icons.py -> icon.png
python app-sdk/tools/ink-apps/build.py --check         # 生成物是否最新
python app-sdk/tools/ink-apps/build.py --pack <目录>    # 经 pack.py 打包，并跑 pkgcheck（商店上传检查）
python app-sdk/tools/ink-apps/glyphs.py                # main.lua 里内置字体缺的字
lua5.5 app-sdk/luakit/run_tests.lua app-sdk            # 引擎测试 + tests/ink/test_apps.lua（13 个包 × 两种屏幕的随机驱动）
python app-sdk/tools/luasim/luasim.py app-sdk/apps/<id> app-sdk/apps/<id>/sim/play.txt <输出> --board all
python app-sdk/tools/luasim/luasim.py app-sdk/apps/<id> app-sdk/apps/<id>/sim/keys.txt <输出> --board both   # 只用三个侧键走主流程
```
`sim/keys.txt` 只用侧键（上 / 下、长按下 = 确定、长按上 = 返回）走一遍每个应用的主流程；2048、关灯、记忆配对另有
`sim/store.txt`，用固定种子打出一局进行中的盘面作商店截图。模拟器从 `src/` 打包时用的是
`tools/luasim-wasm/dist/kit.lua`（`luakit/kit.lua` 的副本，改 kit 后一起更新它和 `SHA256SUMS`）。

回归（WebAssembly 模拟器，三块板，含截图）：`node app-sdk/tools/ink-apps/regress.mjs <输出目录> --boards s3,plus,sf57`；
给 Agent 的示例：`python app-sdk/tools/ink-apps/examples.py` → `ai/examples/`；引擎测试：`make -C app-sdk/tools/luasim hostlua` 后用 `.build/native/lua luakit/run_tests.lua .`（在 app-sdk 目录）。
`src/bundle.json` 直接引用 `apps/<引擎>/engine.lua`、`luakit/rng.lua` 和 `luakit/kit.lua`，引擎只有一份。`sim/play.txt` 覆盖每个页面（包括输赢、对话框、按键、遮挡重画、重启恢复）；模拟器里 kit 对放不下的文字打 `FIT`、超出屏幕的控件打 `OFF` 日志。

## 已知限制

- 文字以简体中文为主；三语只在 app.json 名称里。出厂设备都装有 SD 系统字库，汉字都能显示（这批应用写于这之前，界面用词避开了基础字形之外的字；单位名缺字时退回符号的写法留着，不影响）。
- 计时器只在前台提醒：`alarm.at` 是桩；轻应用不阻止自动休眠（`LuaAppActivity` 没有覆盖 `preventAutoSleep()`），休眠会结束应用。计时按结束时刻存档，再打开时补算并提示“在应用关闭时结束”，但到点那一刻不会振动。
- 系统键盘目前只能输入英文和数字：习惯名称、记账备注里的中文只能从预设选。
