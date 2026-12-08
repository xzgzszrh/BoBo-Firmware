# lua-keys · 轻应用借键示例（API 8）

「按键实验室」用 `bobo.buttons.claim` 借 `up`（上一页）、`down`（下一页）和 `confirm`（确定）。这些是逻辑键，不是面板上的物理键名。应用只申请这三个名字；以 `bobo.buttons.available()` 查询每个逻辑键支持的手势，以 `claim` 的结果确认实际借到了什么。详见 `app-sdk/docs/API8.md` §2。

## 在模拟器上运行

```powershell
python app-sdk/tools/luasim/luasim.py app-sdk/apps/lua-keys app-sdk/apps/lua-keys/sim/keys.txt out/lua-keys
```

默认在 3.97 和 4.7 Plus 两种屏幕上运行，输出启动、输入、释放和恢复后的截图。可加 `--key-profile gyd7n6` 模拟只有翻页键的借键策略；这不改变屏幕型号。

## 在设备上核对

1. 打开应用，对照「本机可借的键」和「已借到」。某个逻辑键不存在时不应出现在列表里。即使上、下一页分别有不止一个物理键，也各只列一次。
2. 触发本机支持的短按、长按或双击，最近事件应显示对应的逻辑键名和「借用」。Metalio 触屏板的确定键仅借短按；长按 AI 键仍归系统。返回、电源和系统组合键不应记成借用事件。
3. 打开控制中心后再关闭，页面应重画，已借的键继续送达。
4. 在触屏板上点「释放按键」：侧键恢复为普通按键事件；再点「借用按键」恢复借用。
5. 在「应用信息 › 权限」关闭 `buttons` 后重开应用：应显示权限已关闭；借用不会生效。应用仍可查询这块板的能力，并接收普通侧键。

```powershell
python app-sdk/build.py app-sdk/apps/lua-keys --all
python app-sdk/tools/bobo.py push app-sdk/apps/lua-keys --run
```
