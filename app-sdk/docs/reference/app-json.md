# app.json reference

The rules (types, limits, who checks what) are in **`../spec.md` §3** (《BoBo 应用规范 v1》); this page is the
short version. Machine-readable: `app.schema.json` (JSON Schema, kept equal to the spec).

```json
{
  "id": "bobo-notes", "name": "便签", "name_en": "Notes", "version": "1.0.0",
  "api": 1, "description": "一句话说明", "category": "tools", "developer": "我",
  "elf": "app.elf", "mcp": "mcp.json", "ui": "ui.json",
  "permissions": ["网络：经 BoBo 云端访问 api.example.com"], "changelog": "1.0.0：首个版本"
}
```

| Key | Required | Meaning | Checked by |
|---|---|---|---|
| `id` | yes | `[a-z0-9][a-z0-9-]{1,38}[a-z0-9]`. Store slug and the folder name on the device. Built-in ids (`weread`, `store`, `assistant`, `transfer`, ...) and site routes are reserved. | device, store, `bobo check` |
| `version` | yes | `X.Y.Z`; every store upload must be newer. Local import may reinstall or downgrade. | store, device 导入 |
| `name`, `name_zh_hant`, `name_en` | `name` recommended (required for light apps) | Launcher label (Simplified Chinese / Traditional Chinese, API 7 / other UI languages), ≤ 40. | store (warning) |
| `api` | – (1) | The highest `since` of the imported symbols (`api.md`), not higher; build.py prints the number. A device with a lower level refuses the app (`needs_api`). Light apps: ≥ 7; 8 when they use API 8 permissions or calls. Highest level today: 8. | build.py, device, store |
| `runtime`, `type`, `entry` | light apps | `"runtime": "lua"` + `"type": "light"` (+ optional `"entry": "main.lua"`): a light app, one `main.lua`, no `elf`/`ui` (`API7.md` §1). `runtime` may also be `elf` or `ui`, or absent; any other value is refused. | build.py, device, store |
| `min_firmware_build` | – | Store filter for the oldest firmware build. Prefer `api`. | store |
| `description` | – | One or two sentences (≤ 600). | |
| `elf` | ELF apps | `"app.elf"`: an ELF UI built from `src/`. | build.py, device |
| `ui` | ui.json apps | ui.json file name (no folders). | build.py, device |
| `mcp` | with tools | `"mcp.json"`: cloud tools. | store |
| `settings` | – | `[{key, label, secret?, hint?}]` values the user enters (on the website for apps with mcp.json). | |
| `auth` | – | `{"type":"oauth","provider":"..."}` OAuth sign-in handled by BoBo Cloud. | |
| `cloud_only` | – | `true`: cloud only; the device store and 导入 refuse it. | store, device |
| `ai`, `ai_note` | – | `false`: tools only on the device (never offered to AI routes). | |
| `permissions` | see right | ≤ 8 entries of ≤ 80 characters. An identifier-shaped entry (a lowercase letter, then `a–z 0–9 . _ -`, ≤ 32 bytes) is a **permission name**: `reader.open` `playback` `buttons` `alarm` `haptic` (API 7) and `reader.engine` `reading.stats` `home.books` (API 8), granted on install, each one can be switched off by the user in 应用信息; with `api` ≥ 8 an unknown name refuses the install. Anything else (Chinese, spaces, a colon) is **free text** for people, required for review when the app uses the network, an account or real orders. `spec.md` §6, `API8.md` §1. | device (`api` ≥ 8), review |
| `reader` | reading engines | `{"formats": [...], "name": "...", "description": "..."}`: the formats the app opens for the system (engine-only files appear in the library only while a runnable, authorized engine exists), 1–8 of `epub txt md cbz cbr zip pdf mobi azw3 fb2`; `name` ≤ 24, `description` ≤ 80. Needs `api` ≥ 8 and the `reader.engine` permission (`API8.md` §3). | device |
| `category`, `developer`, `details`, `features`, `changelog` | – | Store page texts (limits in the schema). | store, review |

API levels: 1 base (screen, input, files, http) · 2 OAuth inbox, capabilities, random · 3 cloud tool
calls · 4 SD read, audio, images, keep-awake · 5 time, text advance, rename, `user/` · 6 compiler
helpers (double, int64, bit counting) exported by the firmware · 7 light apps (Lua), `bobo_has_capability`,
`bobo_random_seed`, `bobo_locale` (`API7.md`) · 8 permissions, borrowed keys, reading engines, reading time,
home page books (`API8.md`).
