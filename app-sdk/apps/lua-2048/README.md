# lua-2048 · 轻应用示例（API 7）

官方轻应用样例：2048 规则引擎（`src/engine.lua`、`src/rng.lua`，复制自 `app-sdk/apps/game-2048` 与 `app-sdk/luakit`，未改动）+ 画布界面（`src/ui.lua`）。界面是**占位样式**（无边框、反色块、系统字体与大号数字字形），正式视觉另行设计。

- 构建 `main.lua`：`python app-sdk/tools/luabundle.py app-sdk/apps/lua-2048`
- 模拟器：`python app-sdk/tools/luasim/luasim.py app-sdk/apps/lua-2048 app-sdk/apps/lua-2048/sim/play.txt out/lua-2048`
- 安装目录：`python app-sdk/build.py app-sdk/apps/lua-2048 --all`（`app.json` + `main.lua` + `icon.bin`）；商店/导入包：`python app-sdk/pack.py app-sdk/apps/lua-2048 --no-check`
- 推送到开发机（需在设备上打开 设置 › 系统 › 开发者模式）：`python app-sdk/tools/bobo.py push app-sdk/apps/lua-2048 --run`

操作：任意方向滑动；↑/↓ 上下移；长按 ↑/↓ 左/右移；底部图标：撤销一步、新开一局。每步只重画变化的方块和分数并局部快刷；新局、胜负弹层用 half。存档（本机）：`game`、`best`、`undo`、`rng`，写失败时界面提示，不丢当前局。
