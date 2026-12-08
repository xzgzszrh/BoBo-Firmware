# 轻应用 PC 模拟器（luasim）

在电脑上运行轻应用（Lua，API 7），按脚本输入按键/点按/滑动，输出两种屏幕的 1 位截图（PNG）和日志。**模拟器用的就是固件里的那份运行时和画布代码**，截图与真机按同样的规则排版、出字。

## 1. 用法

```powershell
# 在固件仓库根目录（有 app-sdk/ 与 lib/ 的那一层）
python app-sdk/tools/luasim/luasim.py <应用目录> <脚本> <输出目录> [--board s3|plus|sf57|both|all] [--locale zh_CN|zh_TW|en] [--seed N] [--keep-data]
# 例：
python app-sdk/tools/luasim/luasim.py app-sdk/apps/lua-2048 app-sdk/apps/lua-2048/sim/play.txt out/lua-2048
```

- 结果：`<输出目录>/<s3|plus|sf57>/<名字>.png`（竖屏 480×800 或 684×1216，黑白）和 `log.txt`（每次回调的日志、每次提交的刷新方式与矩形、错误、预算/堆统计）。
- 板子：`s3` = 3.97 寸；`plus` = 4.7 寸 Plus（玻璃遮挡安全区 6/8/10/8 px）；`sf57` = 思澈 SF32LB57 板——它的固件以 `FREEINK_DEVICE_METALIO_EINK4PLUS=1` 原样编译 `LuaAppActivity`/`LuaGfxCanvas`（同样 684×1216、状态栏 38、缩放 1.25、只有上 / 下键），区别是没有玻璃遮挡（`bobo-sifli` 的 `BoardConfig.h` 视区 0）、没有 Home 键（底部上滑回主页）。`both` = s3 + plus，`all` = 三块。模拟器仍按 1 位画（思澈面板本身是 16 级灰，界面经 `GfxRenderer` 同样是黑白规则）。
- 存档：`<输出目录>/<板>/data/kv.txt`。默认每次运行前清空；`--keep-data` 保留上次的存档。
- 退出码：脚本跑完且应用没有出错为 0；应用出错（运行错误、超预算、超内存、语法错误）为 1，错误写在日志里。
- 运行方式：默认用 WebAssembly 版（`app-sdk/tools/luasim-wasm/dist/`，需要 Node.js 18+，先从仓库根目录用 Emscripten 执行 `make -C app-sdk/tools/luasim dist`）；`--native` 改用原生版（`make -C app-sdk/tools/luasim native`，本机 g++ 或 WSL Ubuntu）。两者是同一份源码（`sim_core.cpp`），不能代替真机验收。除 PNG 外还写 `result.json`（每一步的刷新、日志、错误与 Lua 栈、预算、布局警告，格式见 `app-sdk/ai/SCRIPT.md`）。
- 板型在运行时选择：`plus` / `sf57` 用 4.7 寸的状态栏 38 px、112% 字形缩放、27/32 pt 大数字和 45 px 图标（与 4.7 寸固件一致）。
- 浏览器交互预览：`bobo preview`，或把 `dist/preview.html` 放到网页里（见 `app-sdk/ai/README.md`）。
- 多文件应用：把模块放在 `src/`，写 `src/bundle.json`，用 `python app-sdk/tools/luabundle.py <应用目录>` 生成单文件 `main.lua`（运行时只装载一个 `main.lua`，≤ 64 KiB）。

## 2. 脚本

每行一个命令，`#` 开头是注释：

| 命令 | 含义 |
|---|---|
| `key up\|down\|left\|right\|confirm\|back [long]` | 按键（`long` = 长按 ≥ 500 ms）。真机上只有 `up`/`down` 能到达应用（两款机器的音量键/盖板翻页键）。 |
| `tap X Y` / `long_tap X Y` | 点按 / 长按（逻辑像素，竖屏）。落在应用登记的区域里时，应用收到 `{type="action", id=…}`。 |
| `tap_id ID [INDEX]` | 点按应用登记的某个区域的中心（不用手算坐标）。 |
| `swipe left\|right\|up\|down [X Y]` | 滑动：从起点 X Y（不写 = 屏幕中心）滑出三分之一屏。与真机一样，从最左 5% 宽度内（3.97 寸 24 px、4.7 寸 34 px）起手的向右滑是系统返回：应用不收到这次滑动，而是 `stop()` 后结束（API7.md §3）。 |
| `wait MS` | 时钟前进 MS 毫秒，到期的计时器依次触发。 |
| `cover` / `uncover` | 被其他界面盖住（`suspend`）/ 回到前台（`resume` + `redraw` 事件）。 |
| `restart` | 停止（调用 `stop()`）再启动，用来检验存档。 |
| `shot NAME` | 把**面板上当前显示的内容**（最后一次 `commit` 之后的样子，不含尚未提交的绘制）写成 `NAME.png`。 |

时钟从 2026-11-21 08:00 UTC 开始，时区 +8；`bobo.random.seed()` 由 `--seed` 决定，结果可复现。

## 3. 与真机一致的部分 / 不同的部分

一致（同一份源码在宿主机上编译）：
- `lib/BoboLua`：Lua 5.5.1、沙盒、预算钩子、内存上限（1 MiB 计数）、生命周期、计时器、存档格式、组件与命中区域、所有 `bobo.*` 绑定。
- `src/apps/lua/LuaGfxCanvas`：画布到渲染器的映射（字体角色、灰度抖动、图标、位图、缺字检测）。
- `lib/GfxRenderer` 的图元（矩形、圆角、线、抖动填充）与字形贴图（`drawGlyphBitmap`，黑白阈值）。
- 界面字体：固件内嵌的 `assets/fonts/BoBoSerifSC-Base.ttf`，经 `lib/EpdFont/TtfEpdFont` + FreeInkFont（FreeType）光栅化，字号与 `src/BuiltinFonts.cpp` 相同（3.97：8/10/12 pt；4.7：10/12/15 pt），2 位灰度按 UI 规则成黑白。
- 状态栏高度、4.7 寸玻璃遮挡的安全区（6/8/10/8 px）、按键掩码（只有 ↑/↓）、缩放（1.0 / 1.25）。

不同：
- SD 卡上的系统字库（BoBo 宋体 `BoBoSerifSC-Regular.ttf`）和出厂设备一样挂在 UI 字体后面（`src/BuiltinFonts.cpp` 的 `setUiSystemFallback`）：汉字都能显示，`bobo.has("font.cjk")` 为 true。这个 9.7 MB 的文件不在仓库里：`python app-sdk/tools/luasim/system_font.py install <SD 卡根目录或离线字体包>` 复制，或 `build` 从思源宋体 2.003R 重新生成（`scripts/generate_system_fonts.py --hosted`）；也可以用环境变量 `BOBO_SYSTEM_FONT` 指定。没找到时模拟器照常运行并提示，基础字形之外的字是空白（真机不会）。`--no-system-font` 专门模拟没有系统字库的板子，只作调试。
- 文本走法是生产代码的简化版：没有双向文字（阿拉伯/希伯来）重排、没有 SD 字体的分组预热；中英文与真机一致。
- 刷新只记录模式和矩形（日志里的 `commit fast/half [...]`），不模拟墨水屏残影与刷新时间；宿主“每 30 次快刷补一次 half”的策略只在真机上执行。
- 指令计数与真机相同，但**毫秒数不代表真机速度**（日志里 `0 ms`）：真机耗时以真机日志 `LUA ... max N instr / M ms` 为准。
- 服务（`reader.open`、`playback.*`、`alarm.at`）在模拟器和当前固件里都返回 `unavailable`；`haptic.pulse` 在模拟器里只打日志。

## 4. 内置测试

```powershell
python app-sdk/tools/luasim/luasim.py app-sdk/tools/luasim/tests/selftest app-sdk/tools/luasim/tests/selftest/script.txt out/selftest
python app-sdk/tools/luasim/luasim.py app-sdk/tools/luasim/tests/limits app-sdk/tools/luasim/tests/limits/script.txt out/limits
```
- `selftest`：沙盒（无 io/os/load/require/debug/package/coroutine/string.dump）、存档（未设置 vs 读错、超长、非法键、删除、重启后保留）、`timer.after(0)` 分片、缺字检测、按键绑定（长按 ↓ → confirm）、对话框命中、遮挡后重绘。日志里每项 `PASS`/`FAIL`。
- `limits`：死循环（即使包在 `pcall` 里）→ 预算错误；无限分配 → 内存错误（峰值不超过 1 MiB）；运行错误带 `main.lua:行号`；`bobo.exit()` 正常退出且 `stop()` 执行。日志里应有 3 个 ERROR（这是预期）和一次 `app exited`。
- `gesture`：系统返回手势区。从 x = 50（在旧的 25% 区内、5% 区外）和屏幕中心起手的右滑送到应用，从 x = 10 起手的右滑是系统返回（`system back`），应用在 `stop()` 里报告 `PASS`。
- 一次跑完全部（含 `storeio`、`bench` 与 `lua-2048`）：`powershell -File app-sdk/tools/luasim/run_all.ps1 <输出目录>`。
