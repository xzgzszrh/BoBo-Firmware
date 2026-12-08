# 微信读书（weread-skill）

把微信读书官方 Skill 网关（`POST https://i.weread.qq.com/api/agent/gateway`，`Authorization: Bearer wrk-…`）
包装成 BoBo 云端应用：工具在 BoBo Cloud 执行，AI（阶跃、小智）和安装后开启的设备阅读器都通过云端调用。

- 在支持该功能的固件上，设备商店只安装 `app.json` 和 `mcp.json` 两个文件。书架使用固件内的阅读器，无 ELF、Lua 或 `ui.json`。
- AI 使用 BoBo 网站「应用与连接」里同一应用的 `apiKey`（加密保存）。包 ID、设置名及工具名沿用原 Skill，已有连接不必重配；设备卸载不删除账号连接。
- `mcp.json`：由 `tools/gen_mcp.mjs` 根据网关自己的 API 目录（`{"api_name": "/_list"}` 的回包）生成，
  每个只读接口一个 HTTP 模板工具，不要手改：

  ```
  node tools/gen_mcp.mjs <_list 回包.json>
  python ../../pack.py . --out <输出目录>
  ```

## 工具命名（设备依赖这条规则）

工具名 = `api_name` 去掉开头的 `/`，其余 `/` 换成 `_`；全名再加连接前缀（通常是 `weread_`）：
`/book/info` → `weread_book_info`，`/readdata/detail` → `weread_readdata_detail`，`/store/search` → `weread_store_search`。
参数与网关完全相同（名称、类型、必填）；可选参数不传时云端不会把它放进请求体。请求体是平铺的
`{"api_name": "/book/info", "skill_version": "1.0.5", "bookId": "…"}`。

前缀以云端为准：`GET /api/device/v1/apps/cloud` 里 `app = "weread-skill"` 那条连接的 `prefix`
（用户已有同名前缀时会是 `weread2` 之类）。

## 安装后开启的设备阅读器

设备不保存 API Key，也不经过工具名：它把网关请求原样交给 BoBo，BoBo 用这个连接里加密保存的 Key 转发
（协议见 bobo-cloud `docs/API.md` §6.8）：

```
POST /api/device/v1/weread/skill   {"api_name": "/book/info", "params": {"bookId": "695233"}}
→ 200 网关回包原文（errcode 由设备判断）
→ 409 {"error": "weread_key_missing" | "weread_key_rejected", "setupUrl": "…/connections?app=weread-skill"}
GET  /api/device/v1/weread/skill   → {"configured": true, "keyHint": "1a2b", "setupUrl": "…"}
POST /api/device/v1/weread/key     {"apiKey": "wrk-…"}   旧固件留在设备上的 Key 迁移一次（云端已有 Key 时不覆盖）
```

只转发本应用 `mcp.json` 里出现过的只读接口和 `/_list`。

## 其它设备界面调用（工具）

```
POST /api/device/v1/apps/call
{"tool": "weread_book_info", "args": {"bookId": "695233"}, "select": ["title", "author", "intro"], "maxChars": 8000}
→ 200 {"ok": true, "text": "<网关回包 JSON，按 select 裁剪>", "truncated": false}
→ 200 {"ok": false, "message": "<网关 errmsg>", "text": "{\"error\": \"…\", \"code\": -2012}"}   网关 errcode ≠ 0
→ 404 unknown_tool（网页上还没添加或没填 API Key）· 409 auth_required · 429 rate_limited · 403 not_bound
```

设备路线不计费，拿完整回包（云端读取上限 256 KB），按设备给的 `select` 裁剪后最多 64K 字符。
`mcp.json` 里的 `response.select / max_chars / max_bytes` 只用于 AI 路线。
