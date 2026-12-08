# Lua 检查器

`sim.check({files | source, manifest})`（WebAssembly，Node 与浏览器）、`node tools/luasim-wasm/dist/cli.mjs check APP`、`bobo check`（Lua 应用）、本地 `luasim check main.lua app.json`。

## 怎么检查

1. **字节**：大小 1–65536、不是字节码、没有 NUL、UTF-8。
2. **语法**：用设备上同一份 Lua 5.5.1 源码的 `load(source, "=main.lua", "t")`。报错原文与设备一致，行号准确。
3. **分析**：检查器自带 Lua 5.5 解析器（含 5.5 的 `global` 声明）和作用域分析，结合 `lua-api.json`（由固件代码生成）检查下面各项。分析跟踪 `local c = bobo.canvas`、`local K = kit` 之后的 `K.c.text(...)` 这类别名。

**为什么编成 WebAssembly 而不是主机原生工具**：云端（Mastra、MCP 工具）跑在 Node 上，同一个 `.wasm` 在服务器、浏览器（二期的网页编辑）、开发者电脑上都能用，不需要给服务器装编译器或分发多平台二进制；它和无头渲染器是同一个模块（同一份 Lua），一次加载两种用途。原生构建（`make native`）只留给本地开发和 CI。

## 问题码

级别：error 必须修（运行时会出错或被商店拒绝）；warning 应该修；note 提示。

| 码 | 级别 | 含义 | 云端 `app-check/lua.ts` |
|---|---|---|---|
| `lua_invalid` | error | 大小不在 1–65536、字节码、NUL | 同码 |
| `lua_encoding` | warning | 不是 UTF-8 | 同码 |
| `lua_syntax` | error | 语法错误（设备解析器原话） | 同码（lua.ts 只做词法级） |
| `lua_forbidden` | error | io / os / debug / package / coroutine / load / loadfile / dofile / require / warn / loadstring、string.dump、collectgarbage 非 count/collect/step | 同码（本检查器按作用域判断，`local os` 不误报） |
| `lua_permission_undeclared` | warning | 用了需要权限的接口但 app.json 没声明 | 同码（lua.ts 按名字空间，这里按具体函数） |
| `lua_no_start` | warning | 返回的表里没有 start | 同码 |
| `lua_return` | error | main.lua 最后没有 return 一张表 | 新（lua.ts 把它并在 lua_no_start） |
| `lua_no_event` | note | 返回的表里没有 event（收不到输入） | 新 |
| `lua_callback_unknown` | warning | 返回的表里有系统不会调用的键（draw、update…） | 新 |
| `lua_api_unknown` | error | `bobo.*` 下不存在的名字（附最接近的建议） | 新 |
| `lua_api_args` | error / warning | 少参数、字面量类型错、字体 / 墨色取值错、用 `:` 调用；多参数为 warning | 新 |
| `lua_api_option` | warning | 选项表里不认识的键、取值不在允许范围（会被忽略） | 新 |
| `lua_api_level` | error | 用了高于 app.json `api` 的接口 | 新 |
| `lua_api_stub` | note | 当前固件为桩的服务（返回 unavailable） | 新 |
| `lua_api_deprecated` | note | 旧名（bobo.clock）、兼容接口（ui.show） | 新 |
| `lua_api_write` | warning | 往 `bobo.*` 表里赋值 | 新 |
| `lua_undefined` | error | 标准库里不存在的函数（math.round、table.getn、unpack…） | 新 |
| `lua_undefined_global` | error（调用）/ warning（读取） | 未定义的全局名字 | 新 |
| `lua_global_leak` | warning | 写了全局变量（忘了 local） | 新 |
| `lua_permission_unused` | note | 声明了没用到的权限 | 新 |
| `lua_no_commit` | warning | 从不 commit（画了不上屏） | 新 |
| `lua_budget_loop` | warning | `while true` 没有 break / return | 新 |
| `lua_budget_timers` | warning / note | 循环里开计时器；计时器调用点超过 8 处 | 新 |
| `lua_budget_regions` | note | 循环里登记命中区域（看试运行的 peaks.regions） | 新 |
| `lua_glyph_missing` | warning | 字符串里有连设备的系统字库也没有的字（emoji、✗ 等个别符号；附字和行，每个字只报第一次出现的行，`issues[].lines` 最多 6 行）。设备都装有系统字库，汉字不会报。不会画到屏幕上的串（内部键）在那一行写注释 `-- glyphs-ok`，或用 `-- glyphs-ok: begin` / `-- glyphs-ok: end` 包住一段 | 新（字表：`font-base-glyphs.txt` + `font-system-coverage.txt`） |
| `lua_checker` | note / error | 检查器自身没能分析（语法已通过时只是 note） | 新 |

包级问题码（`runtime_unknown`、`lua_type`、`lua_entry`、`lua_api`、`lua_name_missing`、`lua_names`、`lua_permission_unknown`、`lua_mixed`、`lua_missing`、`lua_multiple_sources`、`lua_files`、`lua_runtime_missing`）仍由 `pkgcheck.py` / 云端 `package.ts` 检查，与本检查器互补。

## 结果

```json
{"ok": false,
 "issues": [{"level": "error", "code": "lua_api_unknown", "message": "bobo.canvas.txt 不存在（bobo.canvas 里没有 txt）",
             "file": "main.lua", "line": 8, "hint": "是不是 bobo.canvas.text？"}],
 "summary": {"size": 691, "lines": 30, "permissions": ["haptic"], "uses": ["haptic"],
             "api": ["bobo.canvas.text", "..."], "globals": {"written": [], "read": []}},
 "checker": "luasim-check 1"}
```

kit.lua 内部的提示不会出现在结果里（打包时自动带上，单独检查过）。

API 8 的 `buttons.claim` 字面量键名和手势数组按所选固件 schema 检查。即使某个历史 API 8 快照接受更多键名，生成应用请求三键以外的键仍报 `lua_key_profile`；这不是固件缺接口。静态通过不等于借键成功；运行时仍须查权限、可借手势和返回值。
