# BoBo 应用规范 v1

本规范定义第三方 BoBo 应用（BoBoOS 固件，3.97 寸 ESP32-S3 与 4.7 寸 Plus ESP32-S31 墨水屏阅读器）的格式、
运行规则、资源上限、界面要求、审核标准与安全规则。人和 AI 编程助手都按它写应用、做检查。

- **用词**：「必须」= 不满足就会被设备拒绝、被商店拒绝或审核不通过；「应」= 强烈建议，审核会看；「可以」= 可选。
- **机器可读的部分**：`reference/app.schema.json`（app.json 的 JSON Schema）、`../host_symbols.json`（宿主符号表与
  API 等级）、`../tools/pkgcheck.py`（商店上传检查）、`../tools/elfcheck.py`（设备加载器对 ELF 的检查）。
  本文与它们冲突时，以它们为准，并请报告文档错误。
- **对应的实现**：设备 `src/apps/AppRegistry.cpp`、`AppStore.cpp`、`AppImport.cpp`、`ElfAppActivity.cpp`；
  网站 `src/lib/app-check/`。三处使用同一套规则与问题代码（§12）。
- 本文路径以 SDK 根目录为准（固件仓库里是 `app-sdk/`）。`bobo` 指 `python <SDK>/tools/bobo.py`（SDK 根目录的
  `bobo.cmd` / `bobo` 可以直接用）。

目录：1 应用类型 · 2 包结构 · 3 app.json · 4 应用 ID 与版本 · 5 API 等级与宿主符号 · 6 能力与权限 · 7 资源限制 ·
8 墨水屏界面 · 9 生命周期与事件 · 10 错误处理 · 11 本地导入 · 12 审核与验收 · 13 安全规则 · 14 规范的版本

---

## 1. 应用类型

| 类型 | 组成 | 界面 | 在哪运行 |
|---|---|---|---|
| ui.json 应用 | `app.json` + `ui.json`（+ `mcp.json`） | 系统按 `ui.json` 画菜单、列表、详情、表单 | 界面在设备；工具在 BoBo 云端 |
| 工具应用 | `app.json` + `mcp.json` | 系统生成的「工具面板」 | 工具在 BoBo 云端，也给 AI 助手用 |
| ELF 应用 | `app.json` + `src/*.c` 编译出的 `app.elf`（+ `mcp.json`） | 应用自己画（`bobo_draw_*`） | 设备上，打开时加载，退出即卸载 |
| 仅云端 | `app.json` + `mcp.json`，`"cloud_only": true` | 无 | 只在云端给 AI 用，不出现在设备商店 |

规则：

1. 能用 `ui.json` 做的必须优先用 `ui.json`；只有需要自绘界面、离线数据、音频、复杂交互时才写 ELF。
2. 只调用 BoBo 内置只读工具（`bobo.weather_get`、`bobo.places_list`）的 `ui.json` 应用不需要 `mcp.json`，
   不需要在网站添加连接，本地导入后即可运行（API 6 的固件起；更早的固件要求网站上有这个应用的连接）。
3. 带 `mcp.json` 的应用，工具只在**审核通过的版本**里由云端提供；本地导入的版本在审核通过前调用自己的工具会得到
   「请先在 BoBo 网站添加这个应用」。

## 2. 包结构

### 2.1 源码目录（开发者的工作目录）

```
<id>/
  app.json        清单（必需）
  ui.json         界面（ui.json 应用；文件名由 app.json "ui" 指定）
  mcp.json        云端工具（可选）
  src/**/*.c      ELF 源码（ELF 应用；可以有子目录）
  icon.png        启动器图标：正方形，白底黑线（可选，打包时转成 40 px 与 56 px 1-bit）
  files/          随包分发的只读数据，装到应用目录里（可选，规则见 2.4）
  README.md       功能、数据来源与许可、测试步骤、已知限制（应）
  NEEDS.md        缺少的平台能力（可选）
  dist/           构建输出，不进版本库
```

### 2.2 商店包（`bobo pack` 生成的 zip，上传与本地导入都用它）

| zip 内路径 | 装到设备应用目录 | 给谁 |
|---|---|---|
| `app.json` | `app.json` | 所有主板 |
| `mcp.json` | `mcp.json` | 所有主板 |
| app.json `"ui"` 指定的文件 | 同名 | 所有主板 |
| `icon-40.bin` / `icon-56.bin` | `icon.bin` | 3.97 寸 / 4.7 寸 Plus |
| `elf/s3/app.elf` / `elf/s31/app.elf` | `app.elf` | ESP32-S3 / ESP32-S31 主板 |
| `files/<路径>` | `<路径>` | 所有主板 |
| 其他（README、源码、`icon.png`） | 不安装 | — |

- `app.json` 必须在 zip 根目录，或在唯一的一层文件夹里（整个包包在一个文件夹里时自动去掉这一层）。
- zip 内路径必须只用 `A–Z a–z 0–9 . _ -`，每段以字母或数字开头，最多 4 层，不得含 `..`、`\`、绝对路径。
- 系统文件被忽略：`__MACOSX/`、`.DS_Store`、`._*`、`Thumbs.db`、`desktop.ini`。
- 不得加密；只用 deflate 或 stored 压缩。

### 2.3 设备上的应用目录

```
/.bobo/apps/<id>/        （设备内部路径；固件 sdpaths::kAppsDir，应用代码不要写死）
  app.json  ui.json  mcp.json  icon.bin  app.elf  <files/ 的内容>
  state.json   应用的键值存储（bobo_state_*），更新时保留
  user/        应用自己的数据，更新与重装时保留
  .source      本地安装标记（import / sideload / dev），商店安装没有这个文件
```

商店安装、本地导入、`bobo push` 都先写进临时目录，校验完后整体替换旧目录；`state.json` 与 `user/` 从旧目录移入新目录。
所以包里必须不带 `state.json` 与 `user/`。

### 2.4 files/ 数据文件

- 必须：最多 16 个文件；设备路径（去掉 `files/`）不超过 64 个字符；最多一层子目录；每段以字母或数字开头。
- 必须不覆盖：`app.json` `app.elf` `mcp.json` `icon.bin` `state.json` `mcp-tools.json`、ui 文件名、`user/` 下的任何文件。
- 应用运行时只读这些文件（`bobo_file_read`）；要改的数据复制到 `user/` 下再改。数据大时合并成少数几个文件。

## 3. app.json

不超过 **8 KB**，UTF-8 JSON 对象。JSON Schema：`reference/app.schema.json`（与下表一致）。

| 字段 | 类型 | 必需 | 限制 / 默认 | 检查方 |
|---|---|---|---|---|
| `id` | string | 是 | `^[a-z0-9][a-z0-9-]{1,38}[a-z0-9]$`（3–40 位），非保留名（§4.1） | 设备、商店、pkgcheck |
| `name` | string | 应 | ≤ 40 字符；中文界面的名字。缺省时显示 `id` | 商店（警告 `name_missing`） |
| `name_en` | string | 可以 | ≤ 40 字符；非中文界面的名字 | — |
| `name_zh_hant` | string | 可以 | ≤ 40 字符；繁体中文界面的名字（API 7 起），缺省用 `name` | — |
| `version` | string | 是 | `X.Y.Z`，三段非负整数（§4.2） | 商店、设备导入 |
| `api` | integer | 应 | ≥ 1，默认 1；≤ 固件 API 等级（§5，当前最高 8） | 设备、商店、build.py |
| `runtime` | string | 轻应用必需 | `lua`（轻应用：包根目录一个 `main.lua`，`api` ≥ 7，同时写 `"type": "light"`，`"entry"` 只能是 `"main.lua"` 或不写；不能有 `elf` / `ui`，见 API7.md §1）、`elf`、`ui`，或不写（按 `elf` / `ui` 判断）；其他值拒绝安装（`runtime_unknown`） | 设备、商店、pkgcheck |
| `min_firmware_build` | integer | 可以 | 商店的固件构建号下限；默认取 API 等级的首个构建号 | 商店 |
| `description` | string | 应 | ≤ 600 字符，一两句话 | 商店截断 |
| `elf` | `"app.elf"` | ELF 应用必需 | 只能是 `"app.elf"` | 设备、商店 |
| `ui` | string | ui.json 应用必需 | 包根目录里的文件名（`^[A-Za-z0-9][A-Za-z0-9._-]*$`，≤ 64），通常 `"ui.json"` | 设备、商店 |
| `mcp` | `"mcp.json"` | 有云端工具时必需 | 只能是 `"mcp.json"` | 商店 |
| `settings` | array | 可以 | `[{key, label, secret?, hint?}]`，≤ 8 项；有 `mcp` 时在网站填写 | 商店 |
| `auth` | object | 可以 | `{"type": "oauth", "provider": "..."}`，OAuth 由云端完成 | 云端 |
| `cloud_only` | boolean | 可以 | 默认 false；true = 只在云端运行，设备商店与本地导入都拒绝 | 商店、设备导入 |
| `ai` | boolean | 可以 | 默认 true；false = 工具不提供给 AI 助手 | 云端 |
| `ai_note` | string | 可以 | `ai: false` 的原因 | — |
| `category` | string | 应 | `lifestyle` `reading` `efficiency` `tools` `smart-home` `study` `library` `fun` `other` 或中文名 | 商店 |
| `developer` | string | 应 | ≤ 40 字符 | 商店 |
| `details` | string | 可以 | ≤ 1200 字符，段落用 `\n` | 商店截断 |
| `features` | string[] | 可以 | ≤ 8 项，每项 ≤ 60 字符 | 商店截断 |
| `permissions` | string[] | 用到网络/账号/真实交易时必需；用到需要权限的能力时必需（§6.3） | ≤ 8 项，每项 ≤ 80 字符。形如标识符的条目（小写字母开头，只含 `a–z 0–9 . _ -`，≤ 32 字节）是**权限名**，其他是给人看的**说明文字**（§6.1）；`api` ≥ 8 时设备拒绝未知的权限名 | 设备（`api` ≥ 8）、人工审核 |
| `reader` | object | 阅读引擎必需 | `{"formats": [...], "name": "...", "description": "..."}`：`formats` 取自 `epub` `txt` `md` `cbz` `cbr` `zip` `pdf` `mobi` `azw3` `fb2`，1–8 个不重复；`name` ≤ 24 字符；`description` ≤ 80 字符。需要 `api` ≥ 8 与权限名 `reader.engine`（API8.md §3） | 设备 |
| `changelog` | string | 每次上传应写 | ≤ 400 字符 | 人工审核 |

未知字段被忽略（应避免，以免与以后的字段冲突）。

## 4. 应用 ID 与版本

### 4.1 应用 ID

- 必须匹配 `^[a-z0-9][a-z0-9-]{1,38}[a-z0-9]$`。它同时是商店 slug、设备上的目录名、`mcp.json` 工具在设备上的归属。
- 发布后不能改；改 ID 等于另一个应用（用户数据不会迁移）。
- 保留名不能用：内置应用 `weread boboread journal memory capsules pomodoro weather huabao moments readingstats
  assistant transfer store`，网站路由 `store-plugin bobo-store new docs admin api mcp sdk`。
- 商店里一个 ID 只属于一个开发者账号（`slug_taken`）。本地导入不检查归属：导入与商店同 ID 的包会替换已安装的应用。

### 4.2 版本号

- 必须是 `X.Y.Z`（例如 `1.4.0`），按数值逐段比较（`1.10.0 > 1.9.2`）；不支持预发布后缀。
- 应遵循语义化版本：不兼容的数据格式变化升 X，新功能升 Y，修复升 Z。
- **商店单调递增**：每次上传必须大于该应用已有的最高版本（`version_not_newer`）；被驳回或待审核的版本可以删除后重传。
- 设备「更新」只在商店版本大于已装版本时出现。本地导入不要求递增：同版本显示「重装」，低版本也可以装（降级）。
- `state.json` 与 `user/` 跨版本保留：新版本必须能读旧版本写的数据，或自己迁移。

## 5. API 等级与宿主符号

### 5.1 等级

| API | 新增 | 首个固件构建号 |
|---|---|---|
| 1 | 绘图、文字、事件、键盘、状态库、应用目录文件、HTTPS、日志、libc 子集 | 180 |
| 2 | `bobo_capabilities`、硬件随机数、本地 OAuth 收件箱 | 180 |
| 3 | `bobo_cloud_call_*`：经云端调用本应用 `mcp.json` 的工具 | 181 |
| 4 | TF 卡只读、音频输出、图片解码与保存、常亮、状态栏 | 193 |
| 5 | 日历时间与时区、`bobo_text_advance`、`bobo_file_rename`、`user/` 更新时保留 | 194 |
| 6 | 编译器辅助函数（double、int64 除法、位计数等 libgcc 符号） | 200 |
| 7 | 轻应用（Lua，`"runtime": "lua"`，`API7.md`）；ELF：`bobo_has_capability`、`bobo_random_seed`、`bobo_locale` | 2.6 |
| 8 | 权限框架（安装即授予、「应用信息」逐项开关，§6）；借用按键 `bobo_buttons_*` 与事件 `BOBO_EV_KEY`；阅读引擎（`reader` 块、`bobo_book_position`）；阅读时长 `bobo_reading_*`；首页书籍 `bobo_home_book_*`；通用错误码 `BOBO_ERR_*`（`API8.md`） | 待定（2.6 之后的首个带 API 8 的构建） |

每个函数属于哪一级：`reference/api.md`（由 `host_symbols.json` 生成）。

### 5.2 规则

1. app.json `api` 必须 ≥ ELF 导入的所有符号中最高的 `since`（`api_mismatch`）；`build.py` 会给出确切数字。
2. `api` 应**等于**这个最高等级，不要写得更高：固件 API 等级低于 `api` 的设备不显示、不安装这个应用。
3. 设备拒绝 `api` 高于自身等级的应用（注册表跳过、导入报「需要 API N」、`bobo push` 报 `needs_api`）。
4. 商店只接受不高于**已发布固件**最高等级的 `api`（`api_too_new`；网站的 `/llms.txt` 写着当前等级）。
   SDK 可能比已发布固件新一级：用到新等级的应用要等对应固件发布后才能上架，在这之前可以本地导入到装了新固件的设备上测试。
5. 不调用新等级函数时，可以用 `bobo_capabilities()`（API 2）在运行时判断可选能力。

### 5.3 宿主符号政策

- ELF 只能导入 `host_symbols.json` 列出的符号：`bobo_*`、libc 子集（`malloc` `free` `memcpy` `snprintf` `strtol` `qsort` 等，
  见 `include/bobo_app.h` 末尾）、API 6 的 libgcc 辅助函数。其他符号（`printf` `sqrt` `memchr` `time` …）必须不出现：
  链接时报 `undefined reference`，商店报 `elf_unknown_symbol`，设备报「程序用到固件没有的函数」。
- 固件只增不减：一个符号一旦在某个等级导出，以后的固件不会删除它或改变它的签名与语义；修改只以新函数、新等级的形式出现。
- 新符号只在新等级加入；同一等级发布后不再增加符号。
- 需要的能力不存在时，写进应用的 `NEEDS.md`（要什么、确切的 C 签名、为什么、现在的变通办法），不要绕过（不得自带汇编调用固件内部地址）。

## 6. 能力与权限

BoBoOS 没有运行时权限弹窗。一项能力能不能用，由三件事决定：

1. **API 等级**：函数在不在（§5）。
2. **`permissions` 声明**：说明文字告诉用户与审核者用到了什么（网络域名、账号、真实交易），审核按它核对代码与工具（§12.2）；
   **权限名**（轻应用自 API 7、所有应用自 API 8）在安装时授予，用户可以在「应用信息 › 权限」里逐项关掉。
3. **宿主检查**：每次调用都在宿主侧检查生效的权限；没有权限时返回 `BOBO_ERR_DENIED`（Lua `nil, "denied"`），不弹窗、不崩溃。

### 6.1 权限名与说明文字

`permissions` 的每一项按形状区分：以小写字母开头、只含小写字母、数字、`.`、`_`、`-`、不超过 32 字节的是**权限名**；其他
（有空格、中文、冒号、大写字母……）是**说明文字**，只在安装确认页、商店详情和「应用信息」里展示，不授予任何东西。
两种可以写在同一个数组里。

| 权限名 | 运行时 | 安装确认页 / 应用信息里的说明 | 自 API |
|---|---|---|---|
| `reader.open`（旧别名 `reader`） | Lua | 用系统阅读器打开应用自带的内容 | 7 |
| `playback` | Lua | 播放音频 | 7 |
| `buttons` | ELF、Lua | 使用按键（不含电源键、返回长按、主页、AI 键长按） | 7（ELF 自 8） |
| `alarm` | Lua | 设置提醒 | 7 |
| `haptic` | Lua | 振动反馈 | 7 |
| `reader.engine` | ELF、Lua | 作为阅读引擎打开你选择的书 | 8 |
| `reading.stats` | ELF、Lua | 记录阅读时长（计入阅读统计并同步到 BoBo 云端） | 8 |
| `home.books` | ELF、Lua | 在首页「最近阅读」显示书籍 | 8 |

1. 必须：`api` ≥ 8 的应用不得写未知的权限名：设备拒绝安装（导入页「未知权限：xyz」，`bobo push` 报 `unknown permission "xyz"`）。
   单独一个小写英文单词（`network`）也是权限名的形状，说明文字要带中文或冒号（`"网络：……"`）。`api` ≤ 7 的未知权限名被忽略。
2. 必须：用到 §6.3 里需要权限的能力时声明对应的权限名，否则调用一律被拒绝。
3. 应：只声明真正用到的权限。

### 6.2 授予、关闭与检查

- **安装即授予**：本地导入的确认页与商店详情把权限名显示成上表的中文说明（说明文字原样列出）；装上就授予全部声明的权限。
- **应用信息 › 权限**：每个声明了的已知权限一行开关，切换立刻生效。设备只记用户关掉的（`/.bobo/app-perms.json`）：更新、重装
  都保留用户的选择；新版本新增的权限随安装授予；卸载不删这条记录。
- **宿主检查**：每次调用检查「声明了且没被关掉」。应用在用前用 `bobo_has_capability("<权限名>")`（Lua `bobo.has`）判断，不要缓存答案。
- 应：权限被关掉时应用照常可用，并告诉用户原因和去哪里打开（§10）。

### 6.3 能力一览

| 能力 | 现在怎么提供 | 需要的 API / 条件 | 必须声明 |
|---|---|---|---|
| 网络 | `bobo_http`（只允许 `https://`，经设备 Wi-Fi，20 秒超时）；`bobo_wifi_connected` 按需开 Wi-Fi | 1 | 访问的域名与用途 |
| 云端工具 | `mcp.json` 工具在 BoBo 云端执行；ELF 用 `bobo_cloud_call_*` | 3（ELF） | 对接的服务；会真实下单/改数据的操作 |
| 账号与登录 | `settings`（网站填写，加密保存）、`auth` OAuth、本地 OAuth 收件箱 | 2（收件箱） | 需要哪个账号 |
| 应用存储 | `bobo_file_*`（相对应用目录，`[A-Za-z0-9._-/]`，≤ 96 字符，不得含 `..`）、`bobo_state_*` | 1；`user/` 保留为 5 | 不需要 |
| TF 卡 | `bobo_sd_*` **只读**，绝对路径；系统目录不可见 | 4 | 读哪些文件（如 `/Music`） |
| 音频输出 | `bobo_audio_*`；主板没有喇叭时 `BOBO_CAP_AUDIO` 为 0 | 4 | 不需要 |
| 图片 | `bobo_image_*`（JPEG/PNG/BMP 解码、抖动） | 4 | 不需要 |
| 常亮 | `bobo_keep_awake`（只在播放等确实需要时） | 4 | 应说明 |
| 相机、麦克风、蓝牙、定位传感器 | **不向第三方应用开放** | — | — |
| 后台运行 | **不提供**：应用只在前台运行，退出即停止 | — | — |
| AI 助手 | `mcp.json` 工具默认提供给语音助手；`"ai": false` 关闭 | — | 工具能做什么 |
| 轻应用的系统服务 | `bobo.reader.open`、`bobo.playback.*`、`bobo.alarm.at`、`bobo.haptic.pulse`、`bobo.buttons.bind`（API7.md §5.6） | 7 | 权限名 `reader.open` `playback` `alarm` `haptic` `buttons` |
| 借用系统按键（长按、双击、翻页键、确认键） | `bobo_buttons_claim`、事件 `BOBO_EV_KEY`；Lua `bobo.buttons.claim`；能借什么见 §6.4 | 8 | 权限名 `buttons` |
| 阅读引擎（替系统打开某种格式的书） | app.json `reader` 块；书从 `argv[2]` 来，用 `bobo_sd_*` 读，`bobo_book_position` 记位置；Lua `ctx.book`、`bobo.book.*` | 8 | 权限名 `reader.engine` |
| 阅读时长（计入阅读统计） | `bobo_reading_begin/page/visible/finish`；Lua `bobo.reading.*` | 8 | 权限名 `reading.stats` |
| 首页「最近阅读」里的书 | `bobo_home_book_put/remove/clear`；Lua `bobo.home.*` | 8 | 权限名 `home.books` |

`permissions` 写法示例：`"网络：经 BoBo 云端访问 api.example.com 查询天气"`、`"账号：需要 Example 账号令牌（在网站填写）"`、
`"真实交易：可以下单，下单前会确认"`；API 8 的阅读应用：`["reading.stats", "home.books", "网络：连接 api.example.com 下载书架与章节"]`。

### 6.4 每块板的逻辑键映射与系统保留按键

应用在前台时可以借一部分系统按键（API 8，权限名 `buttons`，`API8.md` §2）：借到的键以 `BOBO_EV_KEY`（Lua `{type = "key", claimed = true}`）
送达，别的界面盖住应用时系统收回、回到前台时自动重新借出。能借哪些键、哪些手势由每块板的策略决定，应用在运行时用
`bobo_buttons_available()` / `bobo_buttons_gestures()`（Lua `bobo.buttons.available()`）查询：

| 板型 | Lua `up`（上一页） | Lua `down`（下一页） | Lua `confirm`（确定） |
|---|---|---|---|
| Metalio 4.7 Plus | 上侧键、保护套上一页键 | 下侧键、保护套下一页键 | BOOT / AI 键，仅短按 |
| Metalio 3.97 | 上侧键、保护套上一页键 | 下侧键、保护套下一页键 | BOOT / AI 键，仅短按 |
| E39P1 | 侧键 PU1、前面板 Left（默认 K2） | 侧键 PD1、前面板 Right（默认 K3） | 前面板 Confirm（默认 K4） |
| 简书 Y1 | 上侧键、前面板 Left | 下侧键、前面板 Right | 前面板 Confirm |
| 思澈触屏 gyd7n6（移植约定） | KEY2（短按 / 双击，长按保留给 AI） | KEY3 | 无；电源不充当确定键 |

表中是出厂默认映射。Lua 的上一页、下一页不随阅读器侧键布局或旋转互换；按键板若重新设置前面板键，则按重新分配后的角色映射。没有相应物理输入就不报告该逻辑键；触屏手势不伪造成已借按键。

两款 Metalio 保护套的触点顺序不同：从左至右，4.7 Plus 是 HOME / 上一页 / 下一页，3.97 是 HOME / 下一页 / 上一页。驱动提供翻页触点的按住和释放状态，因此可申请短按、长按和双击；HOME 不出借。
E39P1 的映射可在主机测试中验证，但当前 BoBoLite 固件不运行已安装应用。思澈固件在另一个仓库，这张表不代表已移植或上板。

ELF 仍可以按 `BOBO_KEY_LEFT` / `RIGHT`、`PAGE_BACK` / `PAGE_FORWARD` 等独立键码申请；同一硬件不会因为 Lua 映射有别名而多发事件。Metalio 确定键的长按、双击均不可借。

永远不出借（申请不报错，只是不会借出）：

| 系统功能 | 为什么 |
|---|---|
| 电源键的所有手势（单击锁屏、长按关机、强制重启）、电源 + 下截图 | 用户必须随时能关屏、关机、救机 |
| 返回键短按 | 仍是应用自己的 `BOBO_BTN_BACK`（轻应用：退出）；「返回」在所有应用里意思一致 |
| 返回键长按 700 ms 回首页 | 逃生通道必须永远有效 |
| 主页键、底部上滑回首页 | 同上 |
| 顶部下滑打开控制中心、点状态栏 | 系统设置入口 |
| AI 键长按（闪念胶囊）、AI 键在标签页上的点按 | 系统级录音与助手 |
| 上 + 下同按（弧形快捷菜单） | 应用里本来就关闭；组合键不会作为应用手势送出 |
| 左缘返回手势 | ELF 应用默认认左侧 25 %、轻应用 5 %；应用可以申请缩窄到最左 5 %（`BOBO_CLAIM_NARROW_BACK_EDGE`，Lua `back_edge = "narrow"`），不能关掉 |

1. 必须：借来的键不是唯一入口。没有权限、用户关掉、板子没有这个键时，功能仍要能用触摸或普通按键完成（§8 第 7 条）。
2. 应：只借用到的手势。借了一个键的双击，这个键的每次短按都要等约 350 ms 才能确定。
3. ELF 应用可用翻页名（`page_back` / `page_forward`）翻页，它跟随用户的「侧键翻页」设置；`up` / `down` 与它们是同一对键，二选一借。Lua 只接受 `up`、`down`、`confirm`，不接受 ELF 的翻页别名。

## 7. 资源限制

| 项目 | 上限 | 超出时 |
|---|---|---|
| 商店包 zip | 2 MB | 上传被拒；导入「有 x MB，上限 2 MB」 |
| 每块主板安装的文件合计 | 2 MB | 设备商店忽略该应用；上传被拒 |
| `app.elf` | 512 KB | 设备拒绝加载 |
| `app.json` / ui 文件 / `mcp.json` | 8 KB / 64 KB / 32 KB | 拒绝 |
| `icon-*.bin` | 1024 字节（40×40 / 56×56 1-bit） | 拒绝 |
| `files/` | 16 个文件，路径 ≤ 64 字符，一层子目录 | 拒绝 |
| zip 内文件 | 200 个，解压后 8 MB | 拒绝 |
| 应用任务栈 | 12 KB（局部变量 ≤ 1 KB，大缓冲用 `static` 或 `malloc`） | 崩溃重启 |
| 堆 | `malloc` 优先 PSRAM；应用运行时 3.97 寸约 3.5 MB 空闲；`bobo info` 的 `heap.psram_free` | 分配失败（必须处理 NULL） |
| 事件队列 | 16 个，多余的丢弃 | — |
| `bobo_log` | 每条 1023 字节 | 截断 |
| `bobo_http` | 20 秒，GET/POST，不返回响应头，正文 ≤ `out_cap - 1` | 返回 -1 / 截断 |
| 云端工具调用 | 每分钟 60 次、每小时 600 次；结果 64 KB | `BOBO_CLOUD_ERR_RATE` / 截断 |
| TF 卡 | 同时 8 个文件 + 4 个目录 | 返回 -1 |
| 同时运行 | 一个 ELF 应用，前台 | — |
| CPU 与时间 | 不得在不等待事件的情况下连续占用 CPU 超过约 1 秒；长任务中每 100–200 ms 调用一次 `bobo_wait_event(&ev, 0)` | 看门狗重启 |
| 退出 | 收到 `BOBO_EV_EXIT` 后 3 秒内从 `app_main` 返回 | 系统强制停止 |

## 8. 墨水屏界面规范

1. **两种屏幕都必须支持**：3.97 寸 480×800、4.7 寸 Plus 684×1216（竖屏逻辑像素）。尺寸从
   `bobo_screen_width()/height()` 取，不得写死；间距按 `px(n) = width > 600 ? n*5/4 : n` 缩放。提交前两种设备各截一张图。
2. **颜色**：1-bit 黑白。照片用 `bobo_image_*` 抖动；`BOBO_IMAGE_GRAY` 4 级灰每屏最多一张大图。
3. **刷新**：每帧以 `bobo_refresh` 结束。首屏和 `BOBO_EV_REDRAW` 后用 `BOBO_REFRESH_HALF`；翻页、点按反馈用
   `FAST`；不得使用 `FULL`（系统负责定期清残影）。不得做动画或每秒刷新；进度类界面最多每 1–2 秒刷新一次。
4. **绘制时机**：只在事件之间画，等网络、读大文件时不得占着帧（`bobo_clear` 到 `bobo_refresh` 之间要短）。
5. **字体**：`BOBO_FONT_SMALL` / `BODY` / `TITLE`（3.97 寸 8/10/12 pt，Plus 10/12/15 pt）。系统字体（出厂设备一定装有 SD 系统字库）有
   Latin-1、常用和生僻汉字与界面符号；没有 IPA、emoji 和扩展 B 区以后的极生僻字。
6. **触摸**：所有功能必须能只用触摸完成；点按区域 ≥ `px(48)`；列表用上下滑翻页，左右滑切换标签。
7. **按键**：`BOBO_BTN_BACK` 返回上一页，在第一页时退出；长按返回由系统处理（回首页，应用随之退出）。`BOBO_BTN_CONFIRM` 可能永远
   不会到达（触摸主板上它是 AI 键），不得作为唯一入口。`UP/DOWN` 翻页或移动光标，`LEFT/RIGHT` 切换。要用长按、双击、按用户设置
   命名的翻页键或确认键时，用 API 8 的 `bobo_buttons_claim` 借键（权限名 `buttons`，§6.4），借到的键以 `BOBO_EV_KEY` 送达；
   借不到（没权限、被用户关掉、板子没有这个键）时必须回落到触摸或普通按键。返回键短按、电源键、主页、AI 键长按永远归系统。
8. **页头**：用 `bobo_draw_header(title)`（状态栏、标题、触摸返回箭头）或 `bobo_draw_status_bar()`；不得遮挡状态栏
   （点它会打开控制中心）。
9. **文字**：中文界面写中文；英文名放 `name_en`。按钮文字是动词（「刷新」「下单」）。错误提示写原因和下一步（§10）。
10. **ui.json 应用**由系统绘制，自动满足以上规则；要遵守的是：每屏 ≤ 300 行、≤ 4 张卡片、≤ 3 个按钮，键盘不能输中文
    （中文选项用 `choice`），改东西的动作写 `confirm`。

## 9. 生命周期与事件

```
用户点图标 → 固件检查 app.json（id、api）→ 读入 app.elf（≤ 512 KB）→ 检查 CPU 与结构 → 重定位（导入符号逐个解析）
→ 在 12 KB 栈的任务里调用 app_main(argc, argv)：argv[0] = 应用 ID，argv[1] = 应用目录（API 8：带书 / 带 ref 时 argc = 4，见下）
→ 循环：bobo_wait_event → 画 → bobo_refresh
→ 从 app_main 返回（或系统要求退出）→ 卸载，释放应用打开的文件、音频、网络
```

| 事件 | 何时 | 应用必须做的 |
|---|---|---|
| `BOBO_EV_TAP` / `LONG_TAP` | 点按（x, y） | 命中检测，响应 |
| `BOBO_EV_SWIPE` | 滑动（dx, dy ∈ {-1,0,1}） | 翻页 / 切换 |
| `BOBO_EV_BUTTON` | 按键 `BOBO_BTN_*`（松开时；借走的键不再以它送达） | `BACK`：返回，首页时 `return` |
| `BOBO_EV_KEY` | 借到的键（API 8，只发给调用过 `bobo_buttons_claim` 的应用）：`button` = `BOBO_BTN_*`（含 `BOBO_BTN_PAGE_BACK` / `PAGE_FORWARD`），`x` = 一个 `BOBO_GESTURE_*` | 按键与手势响应；没借到时同一个键仍以 `BOBO_EV_BUTTON` 送达 |
| `BOBO_EV_REDRAW` | 键盘、弹窗、控制中心盖住过屏幕 | 用 `HALF` 重画整屏 |
| `BOBO_EV_EXIT` | 系统要关闭应用：主页手势、休眠、`bobo stop`、安装新版本 | 保存必要状态，3 秒内返回 |
| `BOBO_EV_AUDIO` | 音频被打断 / 可用（API 4） | 暂停 / 提示继续 |

- 设备自动休眠前系统发送 `BOBO_EV_EXIT`（除非应用 `bobo_keep_awake(true)`）。应用不会在后台继续运行，也不会被唤醒。
- 启动参数：通常 `argc = 2`。API 8 起有两种 `argc = 4` 的启动：系统把应用当阅读引擎带书打开时，`argv[2]` = 书的 TF 卡路径，
  `argv[3]` = 应用上次用 `bobo_book_position` 存的 ref（没有为 `""`）；从应用自己放进首页「最近阅读」的条目打开时，`argv[2] = ""`，
  `argv[3]` = 条目的 ref。必须不假定 `argc == 2`。轻应用对应 `start(ctx)` 的 `ctx.book` / `ctx.open_ref`（`API8.md` §3.4）。
- 每次打开都是冷启动：需要恢复的位置、选择存进 `bobo_state_set` 或 `user/` 文件（阅读位置也可以放在 ref 里，由系统经 `argv[3]` 送回）。
- 安装新版本、卸载时应用已停止；卸载删除整个应用目录（包括 `state.json` 与 `user/`）。
- ui.json 应用：系统打开 `home` 屏；结果按 `cache` 秒数缓存；一次只有一个云端请求。

## 10. 错误处理

1. 每个可能失败的调用都必须检查返回值：`bobo_http` < 0 或非 2xx、`bobo_file_read` = -1、`malloc` = NULL、
   `bobo_cloud_call_poll` 的 `BOBO_CLOUD_ERR_*`、`bobo_sd_open` = -1、`bobo_audio_open` < 0。
2. 断网、未登录/未设置、接口出错、空数据，每种都必须在屏幕上显示**原因 + 下一步**（「没有网络：连上 Wi-Fi 后点刷新」），
   并提供重试；不得空白屏、不得卡死在「加载中」。
3. 不得因为一次失败退出应用或崩溃；网络与解析错误降级显示。
4. 日志：用 `bobo_log` 记录可诊断的信息（状态码、步骤）；不得记录令牌、密码、个人数据。
5. 崩溃后用 `bobo crash --symbolize` 定位；发布的每个版本保留 `dist/symbols/`。
6. 报错与修改对照：`errors.md`（构建、安装、运行）与网站「报错与修改」（上传问题代码）。

## 11. 本地导入（不经商店安装）

用于开发测试、内部分发、给自己的设备装应用。设备上：**应用商店 › 导入**。

1. **放入包**（二选一）：
   - TF 卡：把 `bobo pack` 生成的 zip（或解开的应用文件夹，`dist/<s3|s31>/<id>/` 或商店包布局）放进 TF 卡的
     `/apps-import/`（读卡器、U 盘模式、`bobo import <zip> --sd <盘符>`）。
   - 网页：在「导入」里点「网页导入 › 开启」，电脑浏览器打开屏幕上的地址（二维码）`http://<设备 IP>/apps`，拖入 zip；
     或 `bobo import <zip> --to <设备 IP>`。「传输」页面的网页也有同一个「Apps」页。网页只把 zip 放进 `/apps-import/`，
     **从不安装**；zip 必须 ≤ 2 MB、文件名只用 `A–Z a–z 0–9 . _ -`。
2. **检查**：「导入」列出每个包和本机的检查结论。检查与商店上传、`pkgcheck.py`、`elfcheck.py` 相同，并针对**这块主板与固件**：
   app.json（id、version、api ≤ 本机等级、cloud_only）、本机型的 ELF 是否存在、CPU / 浮点 ABI / 重定位 / 导入符号 /
   ELF 需要的 API、ui 与 mcp 文件、图标格式、files/ 规则、安装大小 ≤ 2 MB。不能装的包显示原因。
3. **安装**：点「安装 / 更新 / 重装」并确认（提示「本地导入的应用没有经过商店审核」）。安装方式与商店相同：临时目录写完、
   zip 条目校验 CRC、整体替换，保留 `state.json` 与 `user/`。
4. **标记与卸载**：本地安装的应用在启动器图标上有「本地」角标，「应用信息」里「来源：本地导入」，并列在「导入 › 本地导入的应用」。
   卸载：长按图标，或「应用信息 › 卸载应用」。之后从商店安装或更新同一应用会替换它并去掉标记。
5. `bobo push`（USB 开发者模式）和手工复制到 TF 卡 `/apps/<id>/` 的旧侧载方式同样标记为本地安装；后者不做检查，只建议给旧固件用。

## 12. 审核与验收

### 12.1 自动检查（上传、`bobo check`、`/api/apps/check`、设备导入）

任何 error 级问题都会被拒绝。问题代码（与网站「报错与修改」表一致）：

- 包：`zip_invalid` `package_too_large` `bad_path` `missing_app_json` `plugin_format`
- app.json：`app_json_invalid` `bad_id` `reserved_id` `slug_mismatch` `slug_taken` `bad_version` `version_not_newer`
  `bad_api` `api_too_new` `name_missing`(注意)
- ui / mcp：`ui_bad_name` `ui_missing` `ui_invalid` `ui_undeclared`(注意) `mcp_missing` `mcp_invalid` `mcp_undeclared`(注意)
- ELF：`elf_missing` `elf_undeclared`(注意) `elf_unknown_target` `elf_too_large` `elf_not_elf` `elf_corrupt` `elf_machine`
  `elf_type` `elf_no_text` `elf_reloc` `elf_reloc_none`(注意) `elf_rel` `elf_unknown_symbol` `elf_float_abi`(注意)
  `elf_section`(注意) `api_mismatch` `elf_data_refs`(说明)
- 图标与数据：`icon_invalid` `icon_missing`(注意) `files_bad_path` `files_reserved` `files_too_many`
- 主板：`install_too_large` `board_not_installable` `no_board` `min_build_low`(注意) `cloud_only`(说明) `ignored_files`(说明)
- 轻应用（Lua，API 7）：`runtime_unknown` `lua_runtime_missing`(注意) `lua_missing` `lua_invalid` `lua_mixed` `lua_api` `lua_type`
  `lua_entry` `lua_name_missing` `lua_names` `lua_permission_unknown` `lua_permission_undeclared`(注意) `lua_forbidden` `lua_syntax`
  `lua_encoding`(注意) `lua_no_start`(注意) `lua_multiple_sources` `lua_files`(注意)
- API 8：`permission_unknown`（权限名不在固件表内，或超过 8 项 / 80 字）`reader_invalid`；轻应用 `lua_claim_key`
  （`bobo.buttons.claim` 的字面键名不是 `up` `down` `confirm`）`lua_bind_key`（`bind` / `unbind` 的来源不是 `up` `down`，
  或映射目标不是三键与 `"none"`）；`api` 低于 8 却用了 API 8 接口也报 `lua_api`。ELF 按设备开放的键申请，不做此检查。
- 架构：`elf_arch_reserved`(注意)（`elf/sf32lb57/` 占位，只保存不下发）

### 12.2 人工审核

1. **能用**：两块主板都试过（或上传时只选测试过的主板）；第一屏、返回、长按返回退出正常；§10 的四种状态都有提示。
2. **界面**：符合 §8；两种屏幕截图无截断、无重叠、无残影（未用 FULL、未高频刷新）。
3. **声明属实**：`permissions` 覆盖实际用到的网络域名、账号与真实交易；`description` / `features` 与功能相符；
   会改动数据或花钱的操作有确认（ui.json 的 `confirm`）。
4. **内容**：名称、图标不冒用其他品牌或 BoBo 系统应用；不含违法、色情、赌博内容；第三方代码与数据的许可写在 README。
5. **版本**：版本递增，`changelog` 写清本次改动。
6. **安全**：符合 §13。

### 12.3 完成标准（开发者自查）

- `bobo check` 通过（两块主板均可装，无 error，编译无警告）；
- 在设备上 `bobo push --run`（或本地导入）走通主流程，只用触摸；`bobo stop` 报 `clean: true`、`stack_left` > 2000；
- 两种屏幕截图正确；断网、未登录、接口出错、空数据都有提示；
- README.md、NEEDS.md、`changelog` 已更新。

## 13. 安全规则

1. 必须不在包、源码、日志里放密钥、令牌、密码或真实用户数据；需要令牌时用 `settings`（网站加密保存）或 OAuth（`auth`）。
2. 网络必须只用 `https://`；必须校验服务端返回的数据（长度、类型），不得信任它去拼接文件路径。
3. 文件只写在自己的应用目录（`bobo_file_*` 的相对路径；必须不含 `..`）；TF 卡只读；不得尝试访问系统目录。
4. 必须不下载并执行代码（不得把网络数据当机器码运行、不得自行替换 `app.elf`）；更新只经商店或本地导入。
5. 必须不收集与功能无关的数据；不得追踪用户；发往第三方服务的数据在 `permissions` 里说明。
6. 第三方代码只用 MIT / BSD / zlib / Apache-2.0 / 公有领域许可，放在 `src/third_party/<库>/` 并附 LICENSE。
7. 不得混淆代码或隐藏功能；审核可以要求提供源码。
8. 本地导入的应用未经审核：设备在安装前提示；网页上传只能放入包、不能安装；`/apps-import/` 里的包可以随时删除。
   只导入自己构建或信任来源的包。
9. 发现安全问题请联系 BoBo（网站「开发者」页），不要公开利用。

## 14. 规范的版本

- 本文是 v1（2026-11）。对应 SDK API 8（轻应用见 `API7.md`，API 8 的权限、按键、阅读引擎见 `API8.md`）、商店 `/api/store/v2`、包布局 v1（§2.2）。
- 兼容承诺：v1 的包布局、app.json 字段含义、已发布 API 等级的符号在以后的固件里保持有效；新增内容以新字段（被旧固件忽略）
  或新 API 等级的形式出现。不兼容的变化会发布 v2 并保留过渡期。
- 修改记录：v1 — 首个版本（整理现有规则，新增 §11 本地导入、§6 能力声明、§8 界面规范）。
  2026-11-25 — §3 增加 `name_zh_hant`、`runtime`、`reader`，`permissions` 分为权限名与说明文字；§5.1 增加 API 7、8；
  §6 改为权限框架（安装即授予、应用信息逐项开关、宿主检查）并增加 §6.4 系统保留按键；§8 第 7 条借键；§9 启动参数与 `BOBO_EV_KEY`。
