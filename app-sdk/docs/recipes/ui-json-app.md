# ui.json 应用（只写数据，不写代码）

规则：`../spec.md` §1、§8.10；完整规格：`apps-platform.md`「ui.json」（SDK 的 `docs/`；固件仓库在 `docs/`）；
写法：`../../GUIDE.md` 8.1。可以直接运行的例子：`../../examples/hello-ui/`（`bobo new <id> --ui` 生成同样的模板）。

只用 BoBo 内置只读工具（`bobo.weather_get`、`bobo.places_list`）、没有 `mcp.json` 的 ui.json 应用不需要在网站添加，
本地导入后就能运行（API 6 固件）。用自己 `mcp.json` 工具的应用，工具要等版本在网站审核通过后才可用。

## 最小例子

`app.json`：

```json
{"id": "wx-demo", "name": "天气示例", "version": "0.1.0", "api": 3, "mcp": "mcp.json", "ui": "ui.json",
 "description": "查天气"}
```

`ui.json`：

```json
{"schema": 1, "home": "home",
 "screens": {
   "home": {"kind": "menu", "title": "天气",
            "load": {"tool": "now", "args": {"city": "beijing"}, "cache": 600},
            "summary": [{"label": "气温", "value": "{{result.now.temp|suffix:°C}}"}],
            "items": [{"label": "原始数据", "view": "result"}]}}}
```

## 步骤

1. 先写 `mcp.json` 的工具（`cloud-tools.md`），在 BoBo 网站「应用与连接」里添加并「测试」调通。
2. 看真实返回再写路径：`bobo cmd "APPS:CALLRAW:<prefix>_<tool> {}" --wait 10`（USB）或网站的测试按钮。
3. 写 `ui.json`；`bobo push <app> --run`（USB）或 `bobo pack` + `bobo import`（本地导入）；`bobo shot` 看界面；改了再推。
4. 结构检查：`bobo check <app>`（JSON、文件名、大小）；设备上 `bobo cmd "APPS:UI:<id>"`（检查首页、`kind`、`open` 指向的屏）。

## 规则

- 改东西的动作（下单、领券、取消）一定写 `confirm`；花钱的工具不进 `ui.json`。
- 键盘不能输入中文：中文参数用 `choice` 给选项。
- 结果超过 64 KB 会被截断：用 `select` 只取需要的字段。
