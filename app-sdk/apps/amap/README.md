# 高德地图 · BoBo 清单应用

通过**高德开放平台的官方 MCP 服务**（`https://mcp.amap.com/mcp?key=…`，Streamable HTTP）查路线、搜地点、看天气；
同一套工具交给 BoBo 助手和接入 BoBo MCP 的外部 Agent，配合「画报」把路线做成锁屏。只有数据文件：

- `app.json`：清单（含商店详情字段），设置项只有高德 Web 服务 Key（secret，存 BoBo 服务器）
- `mcp.json`：远程 MCP，Key 填在地址里（`{{state.key|url}}`，云端展开）；高德工具都是只读的，所以不设白名单
- `ui.json`：设备界面（固件需支持 `minutes` / `km` 过滤器和 `bobo.` 内置工具，build 193 起）

**非高德官方客户端**；图标是原创的折叠地图 + 定位针。设备不读取定位，只用用户在 BoBo 网站「我的地址」保存的地点
（`bobo.places_list`，坐标 GCJ-02，与高德一致）或提问里的地址。

## 设备上的界面

| 页面 | 内容 | 工具（云端名 `amap_<工具>`） |
|---|---|---|
| 首页 | 家 / 公司两张卡片（城市）；家→公司、公司→家（有 `home` / `work` 种类的地点时出现）、路线、附近、天气、我的地址、使用说明 | `bobo.places_list` |
| 我的地址 → 地点 | 保存的地点（名字、地址、种类）；地点详情里“从这里出发”“附近” | `bobo.places_list` |
| 路线：起点 → 终点 | 从我的地址里选起点，再选终点（不列起点自己） | `bobo.places_list` |
| 公交方案 → 方案详情 | 每个方案的耗时、步行距离、票价；详情里逐段线路、上下车站、站数 | `maps_direction_transit_integrated` |
| 附近：地点 → 找什么 | 在任一保存的地点附近找地铁站、公交站、咖啡、便利店、药店…… | `maps_around_search` |
| 天气 | 「家」所在城市的预报 | `maps_weather` |

地点来自 BoBo 网站「我的地址」（`bobo.places_list` 的 `places[]`、`home`、`work`，用 `location` = “经度,纬度” 和 `city`）。
1.0.0 存在 `state.json` 的 `homeCity/homeLoc`、`workCity/workLoc` 仍作为家 / 公司的后备，1.0.1 不再写入。

## 和画报一起用

对 BoBo 助手说「从 A 到 B 坐公交要多久」→ 助手调用 `amap_maps_geo` + `amap_maps_direction_transit_integrated`；
再说「把这条路线放到锁屏，显示到今晚」→ 助手用画报 `commute-route` 模板（步骤：步行 / 地铁 / 公交、线路、上下车站、站数、分钟）
调用 `poster_render` + `poster_push`，阅读器在下次联网（开机或休眠前）领取，合上就是这张锁屏。

## 构建与测试

```
python app-sdk\apps\amap\tools\make_icon.py
python app-sdk\build.py app-sdk\apps\amap --target s3
python app-sdk\pack.py app-sdk\apps\amap --out dist
```

1. 网站添加并填 Key 后 `APPS:CLOUD` 列出 `app=amap status=ready`。
2. `APPS:CALLRAW:amap_maps_direction_transit_integrated {"origin":"121.475,31.233","destination":"121.32,31.194","city":"上海","cityd":"上海"}` 看真实字段，按需收紧 `ui.json` 路径。
3. `APPS:CALLRAW:bobo.places_list {}` 能列出网站上保存的地点；`APPS:UI:amap` 0 problems；家→公司 → 方案 → 详情；路线 → 起点 → 终点；附近 → 地点 → 地铁站。

## 已知限制

- 设备键盘不能输入中文，地点在 BoBo 网站「我的地址」添加（搜索地址、手机定位或经纬度）；任意地址的查询交给 AI。
- 高德没有公开 MCP 返回字段文档：路径写了多个候选，拿到真实返回后应收紧。
- 尚未用真实 Key 验证。
