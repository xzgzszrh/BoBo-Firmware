# 瑞幸咖啡 · BoBo 清单应用

通过**瑞幸咖啡 AI 开放平台的官方 MCP 服务**在阅读器上找门店、搜饮品、看详情、算价、下单，
屏幕上显示付款二维码，付款后看取餐码和取餐二维码；同一套工具也交给 BoBo 的 AI 语音助手。本应用只有数据文件：

- `app.json`：清单（含商店详情页用的 `details`、`features`、`permissions`、`changelog`）
- `mcp.json`：远程 MCP 服务器 `https://gwmcp.lkcoffee.com/order/user/mcp`（Streamable HTTP，Bearer Token）的工具白名单，**在 BoBo 云端执行**
- `ui.json`：设备上的界面（1.0.1 起用 `bobo.places_list`，需要固件 build 193；规格见 `docs/apps-platform.md`「ui.json」）

**非瑞幸官方客户端**；图标是原创的线条外带杯，不含瑞幸商标图形。

## 设置（在 BoBo 网站上，一次即可）

1. 手机浏览器打开 <https://open.lkcoffee.com/mcp>，用平时点单的手机号登录，复制「个人 Token」（约 30 天有效）。
2. 打开 BoBo 网站「应用与连接」，添加「瑞幸咖啡」，粘贴 Token 保存。Token 加密保存在 BoBo 服务器，不在设备上。
3. 打开阅读器「应用」→「瑞幸咖啡」：设置位置 → 选择门店 → 点一杯。

## 设备上的界面

| 页面 | 内容 | 工具（云端名 `luckin_<工具>`） |
|---|---|---|
| 首页 | 门店、位置两张卡片；点一杯、最近订单、选择门店、设置位置、使用说明 | — |
| 设置位置 | 先列出 BoBo 网站「我的地址」的地点（点一下用它的坐标，GCJ-02）；按钮“选城市”（26 个城市的市中心）和“输入经纬度”；换位置会清空已选门店 | `bobo.places_list` |
| 附近门店 | 按经纬度列门店，点一下记住 `deptId`、门店坐标 | `queryShopList` |
| 点一杯 | 品类选择（键盘不能输中文）或英文/数字关键词 | — |
| 商品列表 → 详情 | 名称、参考价、规格说明 | `searchProductForMcp`、`queryProductDetailInfo` |
| 数量 → 确认订单 | 原价、优惠、应付；「下单」先确认 | `previewOrder`、`createOrder` |
| 订单 | 状态、取餐码、商品；扫码付款 / 取餐二维码 / 取消订单 | `queryOrderDetailInfo`、`cancelOrder` |

状态存在应用的 `state.json`：`cityName`（选我的地址时是地点的名字）、`placeId`、`lng`、`lat`、`deptId`、`shopName`、`shopAddr`、`shopLng`、`shopLat`、
`lastOrderId`、`lastOrderText`、`lastPayUrl`。

## 下单流程与约定

- 按官方建议：`queryShopList`（必须带经纬度）→ 用户选门店 → `searchProductForMcp` → `previewOrder`（只算价）
  → 用户确认 → `createOrder`（带 `previewOrder` 返回的 `couponCodeList` 和门店坐标）。
- 付款二维码编码的是 `createOrder` 返回的 `payOrderQrCodeUrl`；取餐二维码编码的是
  `queryOrderDetailInfo` 返回的 `takeMealCodeInfo.takeOrderId`，`takeMealCodeInfo.code` 是取餐号。
- 规格切换（`switchProduct`）有已知的参数问题，设备界面只按默认规格下单；该工具仍开放给 AI 助手。
- `createOrder` 会生成真实订单（需要用户自己付款，付款前可取消）。设备界面里每次下单都先确认；
  AI 助手同样能下单，付款仍需用户扫码。

## 构建与打包

```
python app-sdk\apps\luckin\tools\make_icon.py
python app-sdk\build.py app-sdk\apps\luckin --target s3
python app-sdk\pack.py app-sdk\apps\luckin --out dist
```

## 测试步骤

1. 侧载或商店安装后 `APPS:LIST` 能看到 `luckin ... mcp=1 ui=1`；`APPS:UI:luckin` 报告 0 problems。
2. 网站添加并填好 Token 后，`APPS:CLOUD` 列出 `app=luckin prefix=luckin status=ready tools=8`。
3. `APPS:CALLRAW:luckin_queryShopList {"longitude":121.4737,"latitude":31.2304}` 看真实字段，按 `SHAPE` 收紧 `ui.json` 路径。
4. 设置位置 → 选门店 → 点一杯 → 商品 → 选这杯 → 算价；下单与取消需要用户本人确认。

## 已知限制

- 官方没有公开返回字段文档：`ui.json` 的路径写了多个候选（`??`），拿到真实返回后应收紧。
- 价格按「元」显示（`yuan`）；若真实返回是分，需要改成 `fen`。
- 尚未用真实 Token 在设备上验证。

## 数据来源

- 瑞幸咖啡 AI 开放平台：<https://open.lkcoffee.com/mcp>
- 工具与参数：开放平台文档及社区整理（如 `my-coffee` Skill）
