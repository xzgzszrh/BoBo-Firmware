# 麦当劳 · BoBo 清单应用

通过**麦当劳中国官方 MCP 服务**在阅读器上查门店、菜单和价格、优惠券、积分、积分商城和历史订单，
并一键领取可领的免费券；同一套工具也交给 BoBo 的 AI 语音助手。本应用只有数据文件：

- `app.json`：清单（`"ui": "ui.json"`）
- `mcp.json`：远程 MCP 服务器 `https://mcp.mcd.cn` 的工具白名单，**在 BoBo 云端执行**
- `ui.json`：设备上的界面（固件 build 181 起支持，规格见 `docs/apps-platform.md`「ui.json」）

**非麦当劳官方客户端**；图标是原创的线条汉堡，不含麦当劳商标图形。只读与领券：不会下单、取消订单或花积分。

## 设置（在 BoBo 网站上，一次即可）

1. 手机浏览器打开 <https://open.mcd.cn/mcp>，用手机号登录 → 控制台 → 「激活」申请 MCP Token，复制。
2. 打开 阅读器当前所用 BoBo 网站的「应用与连接」（路径 `/connections`，与阅读器登录同一个账号），
   添加「麦当劳」，粘贴 MCP Token 保存。Token 加密保存在 BoBo 服务器，不在设备上。
3. 网站上能看到工具列表并用「测试」调通后，打开阅读器「应用」→「麦当劳」。

设备还没登录 BoBo 账号、网站上还没添加或 Token 失效时，应用首屏会说明原因并显示二维码，
手机扫码直接打开网站对应页面，改好后点「刷新」。

## 设备上的界面

| 页面 | 内容 | 用到的工具（云端名 `mcd_<工具>`） |
|---|---|---|
| 首页 | 可用积分、点餐方式两张卡片；门店/外送地址、菜单、券、积分商城、订单、活动日历入口 | `query-my-account` |
| 点餐方式 | 到店自取（beType 1，orderType 1，不带 beCode）/ 得来速（beType 5，orderType 1）/ 外送（beType 2，orderType 2）；换方式会清空已选门店 | — |
| 收藏的门店 | 麦当劳 App 里收藏的门店（searchType 1），点一下记住 storeCode / beCode | `query-nearby-stores` |
| 搜索门店 | 选城市 + 关键词（searchType 2） | `query-nearby-stores` |
| 外送地址 | 已保存的外送地址，记住 addressId / storeCode / beCode | `delivery-query-addresses` |
| 菜单 → 餐品 → 详情 | 分类、餐品和价格（元）、套餐内容；菜单结果缓存 10 分钟 | `query-meals`、`query-meal-detail` |
| 门店可用券 | 当前门店 / 方式可用的券 | `query-store-coupons` |
| 我的优惠券 | 分页列表，点开看详情 | `query-my-coupons` |
| 领券中心 | 可领的券；「一键领取」先确认再领（免费） | `available-coupons`、`auto-bind-coupons` |
| 我的积分 | 可用、累计、冻结、即将过期 | `query-my-account` |
| 积分商城 → 商品 | 分类标签、商品、所需积分；只浏览 | `mall-points-products`、`mall-product-detail` |
| 我的订单 → 订单 | 分页订单、状态、取餐码、餐品 | `order-list`、`query-order` |
| 活动日历 | 本月活动 | `campaign-calendar` |

所选方式、门店和地址存在应用的 `state.json`（`mode`、`beType`、`orderType`、`storeCode`、`storeName`、
`beCode`、`addressId`……），重启后保留。点标题栏右边的刷新图标重新加载当前页；
详情页的「原始数据」显示工具返回的全部字段。

## 工具白名单

`mcp.json` 用 `include` **白名单**开放 17 个只读 / 无成本工具，服务器以后新增的工具（可能涉及交易）不会自动出现；
`exclude` 再列一遍交易类工具作为第二道保险。

| 开放 | 作用 |
|---|---|
| `now-time-info` | 服务器当前时间 |
| `query-nearby-stores` | 收藏门店（searchType 1）/ 按城市关键词搜索（searchType 2） |
| `delivery-query-addresses` | 已保存的外送地址（含 storeCode / beCode / addressId） |
| `query-meals` / `query-meal-detail` | 门店可售餐品（价格为元，字符串）/ 详情 |
| `calculate-price` | 计算价格（金额为分，整数），**不下单** |
| `list-nutrition-foods` | 营养信息 |
| `query-store-coupons` | 当前门店可用券 |
| `available-coupons` / `auto-bind-coupons` | 可领券 / 一键领取（免费，唯一的写操作） |
| `query-my-coupons` / `query-my-account` | 我的券 / 我的积分 |
| `campaign-calendar` | 本月活动日历 |
| `order-list` / `query-order` | 历史订单 / 订单详情 |
| `mall-points-products` / `mall-product-detail` | 积分商城商品 / 详情（只看不换） |

不开放：`create-order`（花钱）、`cancel-order`（不可逆）、`mall-create-order` / `draw-lottery`（扣积分）、
`party-order-create`、`delivery-create-address`，以及用处小的其余工具。

## 构建与打包

```
python app-sdk\build.py app-sdk\apps\mcd --target s3    # 侧载目录
python app-sdk\pack.py app-sdk\apps\mcd --out dist      # 商店包（含 ui.json）
```

没有 ELF，所以同一个包适用于所有板子（3.97 寸用 `icon-40.bin`，4.7 寸 Plus 用 `icon-56.bin`）。

## 测试步骤

1. 侧载或商店安装后 `APPS:LIST` 能看到 `mcd ... mcp=1 ui=1`；`APPS:UI:mcd` 报告 `OK:APPS ui 18 screens, 0 problems`。
2. `APPS:CLOUD` 列出 `app=mcd prefix=mcd ... status=ready tools=17`（网站上没添加时没有这一行，打开应用显示添加二维码）。
3. `APPS:CALL:mcd_query-my-account {}`、`APPS:CALL:mcd_query-nearby-stores {"searchType":1,"beType":1}` 返回 `OK:APPS call ...`，
   并打印结果结构（`SHAPE` 行）。若真实字段名与 `ui.json` 的候选都不一致，按 `SHAPE` 改 `ui.json` 的路径。
4. `APPS:OPEN:mcd`：首页显示积分；点「门店」选一家；「菜单与价格」→ 分类 → 餐品 → 详情；「领券中心」→「一键领取」→ 确认。
5. 在两种屏幕上截图检查。

## 已知限制

- 麦当劳 MCP 没有公开返回字段的文档：`ui.json` 的路径按常见字段名写了多个候选（`??`），并在路径找不到时
  显示原始结果。拿到真实返回后（`APPS:CALLRAW`）应收紧这些路径。
- 设备键盘不能输入中文：搜索门店时城市从列表选择，关键词只能输入拼音、英文和数字。
- 菜单结果用 `select` 只取 `categories`/`meals`；单次结果超过 64 KB 会被截断并以文字显示。
- 尚未用真实 Token 在设备上验证（本次只做了构建与打包）。

## 数据来源

- 麦当劳 MCP 平台：<https://open.mcd.cn/mcp>，文档 <https://open.mcd.cn/mcp/doc>
- 官方接入说明：<https://github.com/M-China/mcd-mcp-server>
