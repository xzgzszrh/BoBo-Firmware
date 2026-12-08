# BoBo apps platform

The 应用 (Apps) tab replaces 发现. It is a launcher for three kinds of apps:

| Kind | Code | UI | Example |
|---|---|---|---|
| Built-in | compiled into the firmware | firmware activities | 手账, 记忆, 胶囊仓, AI 助手, 文件传输, 应用商店 |
| Manifest app | none | screens from `ui.json`, else a panel of its cloud tools | 麦当劳 |
| ELF app | `app.elf`, loaded on demand by `elf_loader` | drawn by the app | 米家 control panel |

WeRead is a manifest app with a firmware-provided UI: installing `weread-skill` enables the shelf, the device settings and the cloud Skill for this device. The old `weread` launcher id remains reserved; it is not a second store package. See [the WeRead lifecycle](weread-app.md).

An application may declare optional online tools. For supported runtimes, manifests, packaging and local testing, start with the [App SDK](../app-sdk/README.md). Hosting and publishing services are outside this source preview.

## SD layout

```
/.bobo/apps/<id>/
  app.json          manifest (required)
  mcp.json          MCP tools (optional)
  ui.json           screens driven by the cloud tools (optional, see "ui.json")
  icon.bin          launcher icon, see "Icons" (optional)
  app.elf           ELF UI for this board's CPU (optional)
  main.lua          light app source instead of app.elf ("runtime": "lua", API 7)
  state.json        values the app stored: tokens, hosts, device lists
  mcp-tools.json    cached tools/list of the app's remote MCP server
  user/             the app's own data (API 5; light apps keep user/lua/<account>/kv.txt)
```

`<id>` is the store slug: `[a-z0-9][a-z0-9-]{1,38}[a-z0-9]`. Normally uninstall removes just that folder. Use the on-device uninstall action for WeRead: it also signs out and clears reader data and pending sync. `state.json` and `user/` belong to the app and survive updates. Two API 8 files live next to the
apps folder: `/.bobo/app-perms.json` (permissions the user switched off) and `/.bobo/reader-engines.json`
(the reading engine chosen per format); see "API 8" below.

The data folder was `/.crosspoint/` before BoBoOS took its own name. The first start of a firmware
with `/.bobo/` renames the old folder and removes the apps installed under it, with their
`state.json`: they are installed again from the store. Their ids wait in `/.bobo/apps-reinstall.txt`
for the one-time 系统已更新 notice (`src/util/DataDirMigration.h`,
`src/activities/apps/AppsReinstallNoticeActivity.h`).

## app.json

```json
{
  "id": "mcd",
  "name": "麦当劳",
  "name_en": "McDonald's",
  "version": "1.0.0",
  "api": 1,
  "min_firmware_build": 180,
  "description": "点餐、查门店和优惠券",
  "elf": "app.elf",
  "mcp": "mcp.json",
  "ui": "ui.json",
  "settings": [
    {"key": "token", "label": "MCP Token", "secret": true,
     "hint": "在 open.mcd.cn/mcp 申请"}
  ]
}
```

- `api`: platform level this app was written for (manifest schema and ELF
  host API). The firmware refuses apps with a higher level.
- This source supports API levels 1 to 8 (`apps::kApiLevel`). Older levels remain compatible.
  Apps importing `bobo_capabilities`, `bobo_random_bytes`, or the
  `bobo_auth_inbox_*` functions must declare `api: 2`; apps importing the
  `bobo_cloud_call_*` functions (tools of their own `mcp.json` through BoBo
  Cloud, asynchronous) must declare `api: 3`; levels 4 to 6 (TF card, audio,
  images, time, compiler helpers) are listed in `app-sdk/docs/spec.md` §5.1,
  7 (light apps) and 8 (permissions, keys, reading engines) below. Older
  firmware rejects them at manifest validation. API support is not evidence
  that a device has received this firmware. See `app-sdk/include/bobo_app.h`
  for the contract.
- `runtime` (`lua` / `elf` / `ui`, API 7), `permissions` permission names and
  the `reader` block (API 8): `app-sdk/docs/spec.md` §3 and §6.
- `settings`: values the user types once. For an app with `mcp.json` they are
  entered on the BoBo website (the cloud renders this list); a purely local app
  without `elf`/`mcp`/`ui` shows them on its 应用信息 page and keeps the values
  in `state.json`.
- `ui`: a file name in the app folder (normally `ui.json`) with the app's
  screens. Needs firmware with the cloud app runtime (build 181+); older
  firmware ignores the key.
- `ai` (default `true`) and `ai_note`: `"ai": false` marks an app whose tools
  can only run on the device (米家: the Xiaomi account is signed in on the
  device and controls it from there). BoBo Cloud then offers none of its
  `mcp.json` tools to the voice routes or external agents, the website cannot
  add it under 应用与连接 and shows the note, and the store catalog item carries
  `ai: false` and `aiNote`. The device app itself is unaffected; put the note
  in `permissions`/`details` too so the 应用信息 page shows it.
- Store page texts (optional): the store catalog carries them to the device's
  app page (see "App Store"), and 应用信息 shows `description`, `details` and
  `features` of an installed app.

  | Key | Type | Meaning |
  |---|---|---|
  | `category` | string | store category: a slug (`lifestyle`, `reading`, `efficiency`, `tools`, `smart-home`, `study`, `library`, `fun`, `other`) or its Chinese label (`生活`, `阅读`, `效率`, `工具`, `智能家居`, …); anything else is `other`. Wins over the category chosen on the website |
  | `developer` | string | shown under the name (default: the uploader's display name), ≤ 40 characters |
  | `description` | string | one or two sentences; the website's description of the app wins when set (≤ 600 characters in the catalog) |
  | `details` | string | the long 简介, paragraphs split by `\n` (≤ 1200 characters) |
  | `features` | [string] | 功能 bullets, ≤ 8 lines of ≤ 60 characters |
  | `permissions` | [string] | 需要: what the app uses or needs (network, accounts, side effects such as real orders), ≤ 8 lines of ≤ 80 characters |
  | `changelog` | string | 更新说明 of this version (≤ 400 characters); the upload form's changelog wins when filled in |

  Longer texts are cut with `…` by the server. Keep `app.json` under 8 KB
  (the upload and the device registry refuse larger manifests).

## mcp.json

```json
{
  "schema": 1,
  "prefix": "mcd",
  "requires": ["token"],
  "remote": {
    "url": "https://mcp.mcd.cn",
    "headers": {"Authorization": "Bearer {{state.token}}"},
    "include": ["query-nearby-stores", "query-meals"]
  },
  "tools": [
    {
      "name": "weather_now",
      "description": "查询城市当前天气",
      "parameters": {"type": "object",
                     "properties": {"city": {"type": "string"}},
                     "required": ["city"]},
      "request": {
        "method": "GET",
        "url": "https://api.example.com/now?city={{args.city|url}}&key={{state.key|url}}",
        "headers": {"Accept": "application/json"}
      },
      "response": {"select": ["now", "location.name"], "max_chars": 1500}
    }
  ]
}
```

- `prefix` (`[a-z][a-z0-9]{0,11}`) namespaces the tools: the model sees
  `<prefix>_<name>` (Xiaozhi adds its usual `self.`). Characters outside
  `[A-Za-z0-9_-]` become `_`.
- `requires`: state keys that must be set before any of the app's tools are
  offered (for example, not signed in yet means no tools).
- `remote`: proxy for a Streamable HTTP MCP server. The device is the MCP
  client: `initialize`, `tools/list` (cached in `mcp-tools.json`) and
  `tools/call`, with the `Mcp-Session-Id` it was given. `include`/`exclude`
  filter the remote tool names.
- `tools`: declarative HTTP tools. `request` is `GET` or `POST` with an
  optional `body` (a JSON template) and `headers`; the response JSON is
  trimmed to `select` (dot paths) and `max_chars` before going to the model.
- Templates: `{{args.x}}` (tool arguments), `{{state.x}}` (`state.json`),
  `{{device.id}}`, with an optional `|url` (percent-encode) or `|json`
  (JSON string escape) filter. Inside a JSON `body` template a string that is
  exactly one `{{...}}` keeps the argument's JSON type.
- Tool `description`s of `tools` entries may use `{{state.x}}` and
  `{{device.id}}` too, e.g. to tell the model the app's device list. They are
  expanded when the catalog is built (and rebuilt whenever `state.json`
  changes); `{{args.x}}` stays literal. The description as written is cut to
  600 bytes, the expanded text to 2000 bytes (UTF-8 safe). State keys that
  are `secret` settings in `app.json`, or whose name contains `token`,
  `secret`, `password`, `passwd`, `cookie`, `key`, `auth` or `session`,
  expand to nothing: descriptions go to the voice service, credentials must
  not. Descriptions from a `remote` server are never expanded.
- Only `https://` URLs are allowed.
- Local tools (reading data on the device) are a separate, later type.

## Declarative device screens

A manifest app can describe its screens in `ui.json`. Online actions require the corresponding service and a connection; the firmware does not host a gateway.

### ui.json

```json
{
  "schema": 1,
  "home": "home",
  "state": {"mode": "pickup"},
  "maps": {"mode": {"pickup": "到店自取", "delivery": "外送", "*": "?"}},
  "screens": {
    "home": {
      "kind": "menu", "title": "麦当劳",
      "load": {"tool": "query-my-account", "cache": 300},
      "summary": [{"label": "积分", "value": "{{result.**.availablePoint|num}}", "open": "account"}],
      "items": [
        {"label": "门店", "value": "{{state.storeName ?? '未选择'}}", "open": "stores"},
        {"label": "领券中心", "open": "available"}
      ]
    },
    "stores": {
      "kind": "list", "title": "门店",
      "load": {"tool": "query-nearby-stores", "args": {"searchType": 1, "beType": "{{state.beType|int}}"}},
      "items": "data.stores ?? *auto",
      "row": {"title": "{{item.storeName}}", "subtitle": "{{item.address}}", "value": "{{item.distance}}"},
      "tap": {"set": {"storeCode": "{{item.storeCode}}", "storeName": "{{item.storeName}}"},
              "message": "已选择：{{item.storeName}}", "back": true},
      "empty": "没有收藏的门店"
    },
    "available": {
      "kind": "list", "title": "领券中心",
      "load": {"tool": "available-coupons", "cache": 60},
      "row": {"title": "{{item.couponName ?? item.name}}"},
      "actions": [{"label": "一键领取", "confirm": "领取全部可领的券？",
                   "call": {"tool": "auto-bind-coupons"}, "message": "{{result.**.message ?? '已领取'}}"}]
    },
    "account": {
      "kind": "detail", "title": "积分",
      "load": {"tool": "query-my-account"},
      "fields": [{"label": "可用积分", "value": "{{result.**.availablePoint|num}}"}],
      "actions": [{"label": "原始数据", "view": "result"}]
    }
  }
}
```

**Document**

| Key | Type | Meaning |
|---|---|---|
| `schema` | `1` | format version |
| `home` | string | first screen (default `"home"`) |
| `state` | object of strings | defaults for `{{state.x}}` until an action stores a value |
| `maps` | object of objects | tables for `\|map:<name>`; key `"*"` is the fallback |
| `screens` | object | screen id → screen |

**Every screen**

| Key | Type | Meaning |
|---|---|---|
| `kind` | `menu` `list` `detail` `form` `text` `json` | (default `menu`) |
| `title` | template | header title (default: the app name) |
| `load` | Load | the tool call whose result is `result` on this screen |
| `requires` | [Gate] | checked first; the first gate whose `if` fails replaces the screen with its `text` and a button (`label`) running the gate as an action (e.g. `open` the screen that sets the value) |
| `actions` | [Action] | buttons at the bottom; `label` (template) and optional `if` |
| `empty` | template | message when there is nothing to show |

At most 3 buttons share the bottom band (paging buttons and Retry count).

**Load**: `{"tool", "args", "select", "cache"}`

- `tool`: template; the name without the prefix (`query-meals`), the runtime
  adds `<prefix>_` (from the connection, else `mcp.json`).
  A name starting with `bobo.` is one of BoBo's own read-only tools and is
  sent as it is, without the app prefix (build 193+; `cloud::isBuiltinTool`):
  `bobo.places_list` — the user's saved places (「我的地址」, managed on the
  website): `{coord: "GCJ-02", count, places: [{id, label, kind, kindLabel,
  address, city, adcode, lat, lng, location, note, default}], home, work}`,
  `location` is Amap's `"lng,lat"`, `home` / `work` the place of that kind
  (or `null`); `bobo.weather_get` — the weather of the user's cities. The
  cloud refuses any other `bobo.` tool (400 `tool_not_allowed`, shown as a
  failure) and an older cloud answers 404 (Retry). `args` are not filtered
  (no `inputSchema` on the device). Apps that need a location list
  `bobo.places_list` first and keep their own fallback (cities, typed
  coordinates): `app-sdk/apps/luckin` (设置位置), `app-sdk/apps/amap`.
- `args`: JSON template (see Values). Keys the tool's `inputSchema` does not
  declare are dropped before the call, so a ui.json may name alternatives
  (`code`, `mealCode`) when the exact parameter is unknown.
- `select`: array of templates, passed to the cloud. When the pruned result
  is empty the call is repeated without `select`.
- `cache`: seconds the result is reused for the same tool+args+select
  (default 300, `0` = never).

**menu**: `summary` — up to 4 metric cards `{label, value, if}` (+ Action
keys to make them tappable); `items` — rows `{label, subtitle, value, if,
checked}` + Action keys. `checked` (condition) draws a checkbox.

**list**:

| Key | Meaning |
|---|---|
| `items` | path to the array (or object, iterated by value with `{{key}}`) in `result`; default `*auto` |
| `lookup` | path evaluated per scalar element (with `{{item}}`), e.g. `data.meals.{{item}}` for arrays of codes |
| `row` | `{title, subtitle, value, badge, checked}` templates per element; without `row` the runtime guesses a title/subtitle |
| `filter` | condition per element |
| `tap` | Action for a tapped row (`item`, `index`, `key` in scope) |
| `tabs` | `[{label, params}]`: tapping a tab merges its `params` into `params` (and reloads) |
| `tabsFrom` | `{items, label, params}`: tabs built once from the first result |
| `page` | `{start, size, more}`: server paging; `{{page}}` in `args`, 上一页/下一页 buttons; next is enabled while a page has `size` rows (or `more` holds) |

When `items` does not resolve to an array/object the result is shown in the
JSON viewer instead; a non-JSON result is shown as text.

**detail**: `fields` `[{label, value, if}]` and `text`, or `sections`
`[{title, if, fields, items, row, tap, text}]`. Fields whose value is empty
are skipped; short values sit beside the label, long ones under it (tap to
read in full). When nothing resolves, the whole result is shown in the JSON
viewer. `text` is reduced from markdown/HTML to plain text.

**form**: `description`, `fields`, `submit` (Action, `{{input.x}}` in
scope), `submitLabel`. Field:

| Key | Meaning |
|---|---|
| `key` | input name (`{{input.<key>}}`) |
| `label`, `hint`, `placeholder` | templates |
| `type` | `text` (keyboard), `number` (keyboard), `stepper` (− value +, with `min`, `max`, `step`), `bool` (yes/no), `choice` |
| `options` | for `choice`: `[{label, value}]` or plain values |
| `optionsFrom` | for `choice`: `{load, items, label, value}` loaded when the picker opens |
| `required`, `default`, `secret`, `if` | |

Inputs are strings; use `|int`, `|num`, `|bool`, `|parse` in `args`.

**text**: `text` (template) or, without it, the load result as text.
**json**: optional `path`; the generic viewer of `result`.

**Action** (rows, cards, buttons, gates, `submit`). Steps run in this order:

| Key | Meaning |
|---|---|
| `confirm` | template: ask first (use it for every tool that changes something) |
| `call` | Load: run a tool; failures show their message and stop here |
| `set` | `{state key: value template}` stored in `state.json`; an empty value removes the key |
| `message` | template shown in a banner (`result` = the call's result); a call without `message`/`open`/`view` shows 已完成 |
| `back` | `true` or a number: close that many screens |
| `open` | screen id (template), with `params` (Values template) |
| `view` | path (`result`, `item`, `params.x`): open the JSON viewer on it |
| `url` | template: show a QR code of it |
| `label`, `title` | confirmation heading / title of the viewer or QR screen |

**Templates** — `{{expr}}` in any string. `expr` is
`alternative ?? alternative … | filter[:arg] | …`; the first alternative
that is not null/empty wins.

- Alternatives: a namespaced path, `'literal'`, a number, `index`, `key`, `page`.
- Namespaces: `params` (passed by `open`), `state` (`state.json`, then
  `ui.json` `state`), `input` (form), `item` (row element), `result`
  (the screen's tool result, or the action's call result), `app` (`id`, `name`).
- Path segments: member names, array indexes (`data.list.0.name`),
  `**.name` (the first `name` at any depth), `*auto` (the first array).
- Paths in `items`, `lookup`, `tabsFrom.items`, `sections[].items` and `json`
  `path` without a namespace are relative to `result`; they may contain
  `{{…}}` (`data.categories.{{params.ci}}.meals`).

Filters: `minutes` (seconds → "N 分钟" / "H 小时 M 分", build 193+), `km` (meters → "800 米" / "1.2 公里", build 193+),
`default:x`, `yuan` (¥ from yuan), `fen` (¥ from fen), `money`
(integers fen, decimals/strings yuan), `num`, `int`, `bool`, `date`,
`datetime`, `time` (ISO strings or epoch s/ms, device time zone),
`trunc:N`, `map:<name>`, `len`, `strip` (markdown/HTML → text), `json`,
`parse` (JSON text → value), `prefix:x`, `suffix:x` (only when not empty),
`first`, `join[:sep]`.

**Values** (`args`, `params`, `set`): objects and arrays are copied with each
string expanded; a string that is exactly one `{{expr}}` keeps the value's JSON
type (number, object…) and is left out when empty;
`{"if": cond, "then": x, "else": y}` picks a branch (no branch: left out).

**Conditions** (`if`, `checked`, `filter`, `more`): `expr`, `!expr`,
`expr == literal`, `expr != literal` (the right side is a literal, `'quoted'`,
or a namespaced path). Truthy: non-empty text other than `0`/`false`, non-zero
numbers, `true`, non-empty arrays/objects.

**Limits**: ui.json ≤ 64 KB; 300 rows per screen; 4 cards; 3 buttons; 12 tabs
(4 visible, 更多 for the rest); one request at a time; results over 64 KB of
text arrive cut and are shown as text. The keyboard has no Chinese input: offer
`choice` fields for Chinese values. Device fonts lack rare glyphs.

Serial (`CMD:` prefix): `APPS:CLOUD` lists the connections, `APPS:CALL:<tool>
<json>` calls a tool through the cloud and logs status, size and the result's
shape (keys and types, no values), `APPS:CALLRAW:` also logs the first 4000
characters, `APPS:UI:<id>` checks an installed ui.json (home, kinds, `open`
targets), `APPS:OPEN:<id>` opens the app.

## Icons

`icon.bin` is a 1-bpp bitmap for the launcher (8-byte header `BOBOICN1`,
then `uint16 w, uint16 h`, then rows MSB-first, bit 0 = ink). The store
converts the app's PNG to the size the board asks for. Without an icon the
launcher draws the first character of the name.

## ELF apps

The ELF is relocated into PSRAM by `elf_loader` and runs `app_main` on its own
task while `ElfAppActivity` owns the screen. It links only against the BoBo
host API (`bobo_*` symbols plus a small libc subset); anything else fails at
load time with the missing symbol logged. See `app-sdk/` for the header,
the build script and a sample app.

## Light apps (API 7)

A light app is a single `main.lua` source file (`"runtime": "lua"`, `"type": "light"`, `api` ≥ 7): one
package for every board, no ELF. It runs in the firmware's Lua 5.5 VM (`lib/BoboLua`) inside
`LuaAppActivity`, sandboxed (no `io`, `os`, `load`, `require`, `debug`, bytecode or network), with a 1 MiB
VM heap in PSRAM and per-callback instruction budgets; an error ends only that app and shows an error page.
The app gets the `bobo.*` table (canvas and ui widgets with hit regions, a key-value store in
`user/lua/<account>/kv.txt`, timers, time, random seed, locale, the system keyboard, `buttons.bind`,
`haptic`). The registry marks it `AppInfo::light()`; the launcher draws a 轻 badge, the store catalog
offers light apps to firmware that asks with `lua=1`. ELF apps got `bobo_has_capability`,
`bobo_random_seed` and `bobo_locale` at the same level. PC simulator: `app-sdk/tools/luasim`.
Contract: `app-sdk/docs/API7.md`.

## API 8: permissions, keys, reading engines

Developer guide: [App SDK](../app-sdk/README.md); samples
`app-sdk/apps/comic-engine`, `home-books-demo`, `lua-keys`. Both runtimes share one host side
(`src/apps/AppServices.*`, used by `ElfAppActivity` and `LuaAppActivity`): calls from the app task are
checked and queued, the activity's `loop()` / `onExit()` applies them on the main task.

- **Permissions** (`src/apps/AppPermissions.*`, `AppGrants.*`): an identifier-shaped entry of app.json
  `permissions` is a permission name (`reader.open` `playback` `buttons` `alarm` `haptic` `reader.engine`
  `reading.stats` `home.books`), anything else is text for people. `apps::installStaged` (store, import,
  side-load, dev protocol) refuses unknown names when `api` ≥ 8 and ignores them up to 7. Installing grants
  every declared permission; 应用信息 › 权限 switches each one; `/.bobo/app-perms.json`
  (`sdpaths::kAppPermsFile`, `{"v":1,"apps":{"<id>":{"off":[...]}}}`) keeps only what the user switched
  off, across updates, reinstalls and uninstalls. Every host call checks the effective set; a denied call
  returns `BOBO_ERR_DENIED` / `nil, "denied"`.
- **Key claims** (`src/services/ButtonService`, `MappedInputManager`): ButtonService's App scene is the
  only arbiter. Lua claims three logical keys: `up` (previous), `down` (next), `confirm`. Boards may map multiple physical inputs to one logical key. ELF keeps its extended key codes. Each board fixes at boot which keys and gestures it lends; every frame the foreground
  activity's claim `(owner, keys, gestures)` is entered, and dropped as soon as another screen is in front
  (control center, keyboard, AI panel, sleep), then claimed again when the app is back. Claimed keys reach
  the app as `BOBO_EV_KEY` / `{type = "key", claimed = true}` with a short, long (500 ms) or double
  (350 ms) gesture and are hidden from the old queries. Never lent: the power key, Back (short stays the
  app's own Back, hold = home), Home and the bottom swipe, the control center gestures, the AI key's hold,
  the Up+Down chord; the left-edge back swipe can only be narrowed to 5 %.
- **Reading engines** (`src/apps/ReaderEngines.*`, `AppEngines.*`, `ReaderEnginesActivity`): an app with a
  `reader` block (`formats` out of `epub txt md cbz cbr zip pdf mobi azw3 fb2`) and `reader.engine`.
  设置 › 阅读 › 阅读引擎 stores the per-format choice in `/.bobo/reader-engines.json`
  (`sdpaths::kReaderEnginesFile`, `{"v":1,"formats":{"cbz":"<app id>"}}`); BoBo阅读's long-press 打开方式
  picks one for a single opening. `ActivityManager::goToReader(path)` uses `apps::engines::pick` to select among eligible handlers
  and starts the engine with the book (ELF `argv[2]` path, `argv[3]` ref; Lua `ctx.book`). Only native formats can fall back to the system reader. Image folders, WeRead private books and books opened through `ReaderService` always
  use the system reader; engine-only formats (`zip cbr pdf mobi azw3 fb2`) are listed only with an eligible engine. Without a valid preference, use the sole engine or ask the user to choose among several.
- **Reading time** (`reading.stats`): `bobo_reading_*` / `bobo.reading.*` feed the reading stats with the
  key `app:<appid>:<key>`, only while the app is in front and says its text is visible.
- **Home page books** (`home.books`) and `/.bobo/recent.json` (`RecentBooksCore`): each entry may carry
  `app`, `ref` and `progress` (-1 unknown), written only when set, so older firmware reads the file
  unchanged. An app's own entries have `path` = `app:<id>/<key>` (an identity, not a file), at most 3 per
  app within the 10; tapping one starts the app with `argv[2] = ""`, `argv[3] = ref` (Lua
  `ctx.open_ref`). A local book an engine opened remembers the engine. Uninstalling an app removes its
  entries and clears its saved engine choices.

## App Store

Build and check packages locally using the [App SDK](../app-sdk/README.md). The firmware implements the device-side store UI and local import, not a publishing service.

### Device store

`AppStoreActivity` (header 应用商店) has four tabs: 推荐 (the catalog in
server order — featured, then downloads — followed by 系统应用, the
built-ins), 分类 (sections per category in the order 生活, 阅读, 效率, 工具,
智能家居, 学习, 书库与同步, 趣味, 其他, then 系统应用), 更新 (installed apps
whose catalog version is newer; the tab shows the count) and 导入 (local
import, below). A row is the app's
icon, name, summary, `category · size` (or the last install error) and a pill:
获取 / 更新 (black) or 打开 / 下载中 n% / 等待中 (outlined). Tapping the pill
installs, updates or opens; the rest of the row opens the app page.
Vertical swipes and the side keys page, horizontal swipes and Left/Right
switch tabs; button boards move a cursor with Up/Down and open with Confirm.

`AppStoreDetailActivity` is the app page: icon, name, developer,
`category · version`, the primary button and 卸载 (installed store apps),
a strip with version, size and date, then 简介 (`description`, `details`),
功能, 需要 (`permissions`; with `needsSetup` also "需要在 BoBo 网站设置" and a
QR code of `<cloud>/connections?app=<id>`, drawn with a HALF refresh), 更新说明
and 信息 (version, installed version, size, developer, category, date,
downloads, rating, minimum firmware, API level, id). The page is laid out once
and paged with swipes or the side keys. Built-ins open the same page with
their texts from `apps::builtinAbout()` (`kBuiltinAbout` in
`src/apps/AppRegistry.cpp`: a description, up to 4 feature lines and a
category per built-in id; a new built-in only needs an entry there). Opening
an app goes through `apps::makeAppActivity`.

### Local import (应用商店 › 导入)

App packages the user puts in `sdpaths::kAppImportDir` (`/apps-import/` on the
card: a store zip as `pack.py` makes it, an unpacked store-layout folder, or an
install folder from build.py) are listed with the checks of the store's upload
validator for this board and firmware (`apps/AppImport.cpp`, the same rules as
bobo-cloud `src/lib/app-check` and `app-sdk/tools/pkgcheck.py` / `elfcheck.py`):
app.json (id, version, `api` ≤ `kApiLevel`, `cloud_only`), this chip's ELF
(machine, ilp32f, ET_DYN, section table, relocation types, every import in the
export table via `elfhost::exportedSymbolApi`, the imports' level ≤ `api`), the
ui and mcp files, the icon format, the `files/` rules, and at most 2 MB
installed. The tab shows, top to bottom:

- **网页导入**: 开启 starts `CrossPointWebServer` in `Mode::AppImport` (only
  `/apps`, `/api/apps/import`, `/api/status`) on the store's Wi-Fi; the card
  then shows `http://<ip>/apps` and its QR code. Leaving the tab or the store
  stops it. The 传输 web server serves the same page (nav link "Apps").
  `GET /api/apps/import` lists the folder with each package's check;
  `POST /api/apps/import` (multipart `package`, a `.zip` of at most 2 MB with
  a safe name) writes `<name>.part`, then renames it over `<name>`;
  `POST /api/apps/import/delete?file=<name>` deletes. Nothing installs from
  the web; an upload or delete makes the tab rescan.
- **TF 卡 /apps-import**: one row per package (at most 24): name and version,
  file and size, the verdict (可以安装 · size · 已装 x, or the first problem).
  The pill installs (安装 / 更新 / 重装, after a confirmation that local apps
  are not reviewed) or says 不能装; the rest of the row shows every problem
  and offers to delete the package. Installing runs on a worker
  (`AppImportSession`): the files are copied (zip entries CRC-checked) into
  `/.bobo/apps/.imp-<id>/` and swapped in by `apps::installStaged`
  (the shared commit of store installs, imports and the dev protocol), which
  carries `state.json` and `user/` over and writes the `.source` marker
  (`import`; side-loads from `/apps/` write `sideload`, `app.install` `dev`).
- **本地导入的应用**: installed apps with the marker (`AppInfo::localInstall`):
  打开, or the row opens 应用信息 (来源 本地导入, uninstall). The launcher
  draws a 本地 badge on their tiles. A store install or update replaces the
  folder and drops the marker.
