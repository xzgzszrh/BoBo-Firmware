# API 8：权限、借用按键、阅读引擎、阅读时长与首页书籍

C 声明：`app-sdk/include/bobo_app.h` 的「API 8」一节；
规范条文：`spec.md` §3（app.json）、§5（等级）、§6（能力与权限、系统保留按键）、§9（启动参数与事件）。

示例应用：

| 目录 | 类型 | 演示 |
|---|---|---|
| `app-sdk/apps/comic-engine` | ELF | 本地漫画引擎：替系统打开 CBZ / ZIP，记位置、记阅读时长、借翻页键（§6.2） |
| `app-sdk/apps/home-books-demo` | ELF | 自带引擎的阅读应用：阅读时长、首页「最近阅读」、从首页条目直接回到书里（§6.1） |
| `app-sdk/apps/lua-keys` | 轻应用 | 借侧键、确认键的短按 / 长按 / 双击，显示本板可借的键与收到的事件（§6.3） |

状态：固件已有实现；首个带 API 8 的固件构建号待定（2.6 之后的首个构建）。商店一侧（云端 app-check、
详情页）的 API 8 规则不在这个分支；SDK 的 `pkgcheck.py` 已支持 API 8。在商店更新之前，API 8 的应用只能本地导入或 `bobo push` 到装了新固件的设备上测试
（spec §5.2 第 4 条）。

## 0. 一览

| 能力 | 权限名 | ELF（C） | 轻应用（Lua） | 节 |
|---|---|---|---|---|
| 借用系统按键（长按、双击、翻页键、确认键） | `buttons` | `bobo_buttons_claim` / `_available` / `_gestures`，事件 `BOBO_EV_KEY` | `bobo.buttons.claim` / `release` / `available`，`{type = "key", claimed = true}` | §2 |
| 当阅读引擎（替系统打开某种格式的书） | `reader.engine` + app.json `reader` 块 | `argv[2]` / `argv[3]`、`bobo_sd_*`、`bobo_book_position` | `start(ctx)` 的 `ctx.book`、`bobo.book.*` | §3 |
| 记录阅读时长 | `reading.stats` | `bobo_reading_begin` / `page` / `visible` / `finish` | `bobo.reading.*` | §4 |
| 首页「最近阅读」里的书 | `home.books` | `bobo_home_book_put` / `remove` / `clear` | `bobo.home.*` | §5 |

- 等级：固件 `apps::kApiLevel = 8`、`bobolua::kApiLevel = 8`；`BOBO_APP_API 8`；Lua `bobo.api == 8`。
- ELF 新增 11 个宿主符号（`host_symbols.json` 里全部 `since: 8`），旧符号一个不改。导入其中任何一个的应用必须写 `"api": 8`
  （`build.py` 会算出需要的等级）。
- 用到 API 8 能力（新权限名、`claim`、`bobo.book` / `bobo.reading` / `bobo.home`）的轻应用也写 `"api": 8`：旧固件看到 `api`
  高于自己就不装，而不是装上以后调用失败。
- 四项能力都要在 app.json `permissions` 里写对应的权限名。安装即授予，用户可以在「应用信息」里逐项关掉（§1）。

## 1. 权限

### 1.1 声明：权限名与说明文字

ELF 与轻应用都在 app.json 的 `permissions` 字符串数组里声明（最多 8 项，每项 ≤ 80 字符）。设备按**形状**区分两种条目：

| 形状 | 是什么 | 例子 |
|---|---|---|
| 以小写字母开头，只含小写字母、数字、`.`、`_`、`-`，≤ 32 字节 | **权限名**：安装时授予，宿主每次调用时检查 | `"reader.engine"`、`"buttons"` |
| 其他（有空格、中文、冒号、大写字母……） | **说明文字**：只在安装确认页、商店详情、「应用信息」里给人看，不授予任何东西 | `"网络：连接 api.example.com 下载书架与章节"` |

两种写在同一个数组里，顺序不限：

```json
"permissions": ["reader.engine", "reading.stats", "网络：连接 api.example.com 下载章节"]
```

API 1–7 的 ELF 一直把 `permissions` 当说明文字写，继续有效（审核照旧按它核对网络、账号、真实交易，spec §6、§12.2）。
轻应用（API 7）还接受 `{"name": "buttons"}` 对象写法。

注意：**单独一个小写英文单词**也是权限名的形状。API 8 的应用写 `"network"`、`"storage"` 这类条目会因为「未知权限」装不上；
说明文字请带中文或冒号（`"网络：……"`、`"存储：……"`）。

### 1.2 权限名

| 名称 | 运行时 | 安装确认页 / 应用信息里的说明 | 自 API |
|---|---|---|---|
| `reader.open`（旧别名 `reader`） | Lua | 用系统阅读器打开应用自带的内容 | 7 |
| `playback` | Lua | 播放音频 | 7 |
| `buttons` | ELF、Lua | 使用按键（不含电源键、返回长按、主页、AI 键长按） | 7（API 8 起 ELF 也能用，能借的键更多） |
| `alarm` | Lua | 设置提醒 | 7 |
| `haptic` | Lua | 振动反馈 | 7 |
| `reader.engine` | ELF、Lua | 作为阅读引擎打开你选择的书 | 8 |
| `reading.stats` | ELF、Lua | 记录阅读时长（计入阅读统计并同步到 BoBo 云端） | 8 |
| `home.books` | ELF、Lua | 在首页「最近阅读」显示书籍 | 8 |

只写真正用到的。审核会核对声明与代码（spec §12.2）。

### 1.3 安装时的检查

所有安装途径（商店、应用商店 › 导入、TF 卡侧载、`bobo push`）最后都经过同一个检查，导入页会提前显示结论：

- `api ≥ 8`：任何**未知权限名**都拒绝安装。导入页显示 `未知权限：xyz`，日志与 `bobo push` 报 `unknown permission "xyz"`。
- `api ≥ 8` 且有 `reader` 块：没写 `reader.engine`，或 `formats` 里有不支持的值，同样拒绝（§3.1）。
- `api ≤ 7`：未知权限名忽略（只记日志）。已经装着的 API 7 应用升级固件后照常运行。
- 设备扫描已装应用时用同一套规则：`api ≥ 8` 且有未知权限名的目录（只可能是手工拷进去的）不列出。

### 1.4 授予与关闭

- **安装即授予**：安装确认页（本地导入）与商店详情把每个已知权限名显示成 §1.2 的中文说明，说明文字原样列出；装上就授予全部声明的权限。
  **没有运行时弹窗。**
- **应用信息 › 权限**：每个声明了的已知权限一行开关。关掉立刻生效，下一次调用就被拒绝；打开同样立刻生效。
- 设备只记**用户关掉的**：`/.bobo/app-perms.json`

  ```json
  {"v": 1, "apps": {"comic-engine": {"off": ["home.books"]}}}
  ```

  生效权限 = 声明的已知权限 − `off`。所以更新、重装（包括卸载后再装）都保留用户的关闭选择；新版本**新增**的权限随安装授予
  （确认页会列出来）；卸载不删这条记录（只会让权限更少）。文件损坏时当作空（全部按声明授予）并记日志。

### 1.5 被拒绝时

每次调用都在宿主侧检查「声明了、并且没被用户关掉」：

| | 没有权限时 |
|---|---|
| ELF | 返回 `BOBO_ERR_DENIED`（-2）；`bobo_buttons_claim` 返回 0。什么也不发生，应用不会崩溃 |
| Lua | 返回 `nil, "denied"` |

被拒绝不是错误状态：应用照常运行，按结果调整界面（比如提示「首页书籍权限已关闭：在 应用信息 › 权限 里打开」）。
要提前知道就问一下，**每次用前问，不要缓存**（用户随时可以切换）：

| 名字 | ELF `bobo_has_capability` | Lua `bobo.has` | 为 1 / true 的条件 |
|---|---|---|---|
| `api8` | ✓ | — | 固件有 API 8（Lua 看 `bobo.api`） |
| `buttons` | ✓ | — | 声明了 `buttons`，且现在开着 |
| `buttons.claim` | — | ✓ | 声明了 `buttons` 且现在开着，并且本板有能借的键（Lua 的 `buttons` 权限对应 `buttons.bind` 与 `buttons.claim` 两个名字） |
| `reader.engine`、`reading.stats`、`home.books` | ✓ | ✓ | 声明了这个权限，且现在开着 |
| `key.<名字>`（如 `key.confirm`） | ✓ | ✓ | 本板能把这个键借给应用 |
| `book` | ✓ | ✓ | 这次是带着一本书打开的（§3.4），且 `reader.engine` 开着 |

## 2. 借用按键（`buttons`）

### 2.1 模型

- 应用在**前台**时可以向系统**借**一部分按键，并说明要哪些手势（短按 / 长按 / 双击）。宿主按本板的出借策略回答实际借出了什么：
  本板没有的键、系统保留的手势不报错，只是不在回答里。
- 借到的键只以「借用事件」送达（ELF `BOBO_EV_KEY`；Lua `{type = "key", claimed = true, gesture = …}`），**不再**同时送旧的
  `BOBO_EV_BUTTON` / 普通 `key` 事件。没借的键照旧。
- 新的借用**替换**旧的。`bobo_buttons_claim(0, 0)` / `bobo.buttons.release()` 全部归还；退出应用自动归还。
- 别的界面盖住应用（控制中心、键盘、AI 面板、休眠、出错页……）时宿主收回全部借用，丢掉还没读走的借用事件；按住的键在松开前
  不会变成一次新的按下。应用回到前台时宿主按原样**自动重新借出**，应用只需像平时一样处理 `BOBO_EV_REDRAW` / `redraw`。
- 手势时长：长按 500 ms（按住到时就送出，松开不再送短按）；双击是两次按下相隔 ≤ 350 ms。借了某个键的**双击**以后，这个键的每次
  短按都要等约 350 ms 才能确定不是双击，所以只在真的要用双击时才借。
- 后台播放时把侧键当音量键的映射只作用于没借走的键。

### 2.2 ELF

```c
enum { BOBO_KEY_UP = 1u << 0, BOBO_KEY_DOWN = 1u << 1, BOBO_KEY_LEFT = 1u << 2, BOBO_KEY_RIGHT = 1u << 3,
       BOBO_KEY_CONFIRM = 1u << 4, BOBO_KEY_PAGE_BACK = 1u << 5, BOBO_KEY_PAGE_FORWARD = 1u << 6 };
enum { BOBO_GESTURE_SHORT = 1u << 0, BOBO_GESTURE_LONG = 1u << 1, BOBO_GESTURE_DOUBLE = 1u << 2 };
#define BOBO_CLAIM_NARROW_BACK_EDGE (1u << 31)   /* 或进 keys：左缘返回手势只认最左 5 %（§2.6） */

uint32_t bobo_buttons_claim(uint32_t keys, uint32_t gestures); /* 实际借出的键；0 = 没有 / 没权限 */
uint32_t bobo_buttons_available(void);                         /* 本板能借的键（不看权限） */
uint32_t bobo_buttons_gestures(uint32_t key);                  /* 一个键能借的手势；0 = 不能借 */

enum { BOBO_EV_KEY = 8 };                                       /* button = BOBO_BTN_*，x = 一个 BOBO_GESTURE_* */
enum { BOBO_BTN_PAGE_BACK = 7, BOBO_BTN_PAGE_FORWARD = 8 };     /* 只出现在 BOBO_EV_KEY 里 */
```

- `gestures` 对 `keys` 里的每个键都适用。一个键请求的手势在本板**全部**保留时，这个键不借；只保留一部分时，借出可借的那部分
  （Metalio 上请求 `CONFIRM` 的短 + 长 + 双，只借到短按）。用 `bobo_buttons_gestures(key)` 可以先问。
- `PAGE_BACK` / `PAGE_FORWARD` 是 `UP` / `DOWN` 这两个物理键按用户「侧键翻页」设置起的名字：用户把哪个键设成「下一页」，那个键
  就以 `BOBO_BTN_PAGE_FORWARD` 送来。两组名字指同一对键，**二选一**借：翻页用翻页名，移动光标用方向名。
- 事件的 `button` 是借到的键（`BOBO_BTN_UP` … `BOBO_BTN_DOWN`、`BOBO_BTN_PAGE_BACK` / `PAGE_FORWARD`），`x` 是一个
  `BOBO_GESTURE_*`。判断借到了哪些键用 `lent & BOBO_KEY_*`。

```c
uint32_t lent = bobo_buttons_claim(BOBO_KEY_PAGE_BACK | BOBO_KEY_PAGE_FORWARD, BOBO_GESTURE_SHORT | BOBO_GESTURE_LONG);
for (;;) {
  bobo_event_t ev;
  if (!bobo_wait_event(&ev, 60000)) continue;
  if (ev.type == BOBO_EV_EXIT) break;
  if (ev.type == BOBO_EV_KEY) {          /* 借到的键 */
    const bool hold = ev.x == BOBO_GESTURE_LONG;
    if (ev.button == BOBO_BTN_PAGE_FORWARD) hold ? next_chapter() : next_page();
    else if (ev.button == BOBO_BTN_PAGE_BACK) hold ? prev_chapter() : prev_page();
  } else if (ev.type == BOBO_EV_BUTTON) { /* 没借到（没权限、被关掉）时同一对键照旧以 UP / DOWN 送来 */
    if (ev.button == BOBO_BTN_BACK) break;
    if (ev.button == BOBO_BTN_DOWN) next_page();
    else if (ev.button == BOBO_BTN_UP) prev_page();
  }
}
```

### 2.3 Lua

```lua
local lent, why = bobo.buttons.claim{
  keys = {"up", "down", "confirm"},  -- 上一页、下一页、确定
  gestures = {"short", "long", "double"},
  back_edge = "narrow",                             -- 可选，§2.6
}
-- lent = {keys = {"up", "down", "confirm"}, gestures = {"short", "long", "double"}}
-- 或 nil, "denied"（没声明 / 关掉了 buttons 权限）、nil, "invalid"（参数不对）
bobo.buttons.release()      --> true：全部归还
bobo.buttons.available()    --> {up = {"short", "long", "double"}, down = {...}, confirm = {"short"}}   （Metalio 触屏板）
```

借到的键送来的事件：

```lua
{type = "key", key = "down", gesture = "double", long = false, claimed = true}
```

`long` 等于 `gesture == "long"`，只看 `long` 的旧代码照样能跑。没借的键照旧：`{type = "key", key = "up", long = false}`。

- 不写 `gestures` 时只借短按。`keys` / `gestures` 里有拼错的名字时整次调用返回 `nil, "invalid"`，什么也不借。
- `release()` 没有权限时也返回 `true`（本来就没借到什么）。
- `claim` 决定键是否借给应用，`bind` 可改写事件的 `key`（原名在 `e.source`）。API 7 应用的普通事件仍可绑定旧动作名；API 8 的绑定目标限于 `up`、`down`、`confirm`。借用事件不改写为旧别名，并保留实际的 `gesture` 和 `long`。
- 按应用清单的 `api` 区分：`api ≤ 7` 的 `bobo.screen().keys` 保留原来的键名和顺序；`api ≥ 8` 只列本板可用的 `up`（上一页）、`down`（下一页）、`confirm`（确定）。多个物理键可以对应同一逻辑键。
- 被盖住再回来时不用重新 `claim`：宿主自动重新借出，随后送 `redraw`。

### 2.4 各块板能借的键

**[板级映射及保留键完整表](spec.md#64-每块板的逻辑键映射与系统保留按键)**。Lua 只使用 `up`、`down`、`confirm`；多个物理键对应同一个逻辑键时，事件的 `key` 相同。ELF 仍可按板子能力独立申请 `LEFT` / `RIGHT` 和翻页别名。在触屏板上，不用滑动手势补齐不存在的物理键。

在运行时问（`bobo_buttons_available()` / `bobo_buttons_gestures()`，Lua `bobo.buttons.available()`、`bobo.has("key.confirm")`），
不要按板子名写死。

### 2.5 永远不出借的系统功能

| 系统功能 | 为什么 |
|---|---|
| 电源键的所有手势（单击锁屏、长按关机、强制重启）、电源 + 下截图 | 用户必须随时能关屏、关机、救机 |
| 返回键短按 | 仍是应用自己的 `BOBO_BTN_BACK`（轻应用：退出），所有应用里「返回」的意思一致；不能借成别的手势 |
| 返回键长按 700 ms 回首页 | 逃生通道必须永远有效 |
| 主页键、底部上滑回首页 | 同上 |
| 顶部下滑打开控制中心、点状态栏 | 系统设置入口 |
| AI 键长按（闪念胶囊）、AI 键在标签页上的点按 | 系统级录音与助手 |
| 上 + 下同按（弧形快捷菜单） | 应用里本来就关闭；组合键不会作为应用手势送出 |
| 左缘返回手势 | 只能**缩窄**到 5 %（§2.6），不能关掉 |

申请这些不会报错，只是不会出现在借出的结果里。

### 2.6 左缘返回手势

从屏幕左缘起手向右滑是系统的「返回」。ELF 应用里默认认屏宽左侧 25 % 内起手的右滑；轻应用从 API 7 起就只认最左 5 %（`API7.md` §3）。
全屏滑动翻页的 ELF 应用可以在借键时或进 `BOBO_CLAIM_NARROW_BACK_EDGE`，把它缩窄到最左 5 %（3.97 寸 24 px、4.7 寸 34 px），
从 5 %–25 % 起手的右滑就归应用。只能缩窄，不能关掉。轻应用写 `back_edge = "narrow"` 与默认相同，写上可以表明意图。

### 2.7 兼容

- API 1–7 的应用不会调用 `bobo_buttons_claim`，永远只收到 `BOBO_EV_BUTTON` 与按钮码 1–6（松开时），行为不变。
- `BOBO_EV_KEY` 只发给调用过 `bobo_buttons_claim` 的应用；`bobo_event_t` 结构不变。
- 借键不能是唯一入口：没权限、用户关掉、板子没有这个键时，应用必须照样能用（触摸，或旧的 `BOBO_EV_BUTTON`）。spec §8 第 7 条。

## 3. 阅读引擎（`reader.engine`）

### 3.1 声明

```json
{
  "api": 8,
  "permissions": ["reader.engine", "reading.stats"],
  "reader": {"formats": ["cbz", "zip"], "name": "极速漫画", "description": "大图预解码，翻页更快、更省电"}
}
```

| `reader` 的字段 | 规则 |
|---|---|
| `formats` | 必填。小写扩展名，取自 `epub` `txt` `md` `cbz` `cbr` `zip` `pdf` `mobi` `azw3` `fb2`；1–8 个，不重复。其他值拒绝安装 |
| `name` | 可选，≤ 24 字符：设置里显示的引擎名；缺省用应用名 |
| `description` | 可选，≤ 80 字符：设置里引擎名下的一行说明 |

- 必须同时声明权限 `reader.engine`，且 `api ≥ 8`；否则拒绝安装（§1.3）。
- 书库照常列出系统支持的书（EPUB、TXT、MD、CBZ 和图片文件夹）。普通 `.zip` 不等于 `.cbz`：`zip`、`cbr`、`pdf`、`mobi`、`azw3`、`fb2` 只有存在已安装、可运行、已获 `reader.engine` 授权且声明该格式的引擎时才列出；这不代表系统阅读器支持了这些格式。
- BoBoLite（没有 PSRAM 的构建）本来就不开放已装应用，不变。

### 3.2 用户怎么选

- **设置 › 阅读 › 阅读引擎**：系统原生支持的格式默认「系统」，也可以选已装的引擎。仅引擎支持的格式没有「系统」选项：有有效的已选引擎就用它；否则只剩一个引擎时直接打开，多个时让用户选，没有时不打开。
  选择存在 `/.bobo/reader-engines.json`：`{"v": 1, "formats": {"cbz": "comic-engine"}}`。
- **BoBo 阅读书库长按一本书 › 打开方式**（有可用引擎时才出现）：这一次用选中的引擎打开，不改设置。只有系统支持的格式才能选「系统」。
- **从首页「最近阅读」点开**：用这本书上次打开时用的引擎。
- 引擎被卸载、停止声明该格式、权限关闭或没有本机可运行的程序时不再参与选择。仅系统支持的格式可以回落到系统阅读器。

### 3.3 永远走系统阅读器的书

- 图片文件夹漫画（不是单个文件）；
- 微信读书的私有书（`reader.bobo`）；
- 应用经 `ReaderService` 请系统打开的书（轻应用 `bobo.reader.open`）。

### 3.4 启动参数

| | 带书打开（引擎） | 从本应用放的首页条目打开（§5） | 其他（启动器等） |
|---|---|---|---|
| ELF `app_main(argc, argv)` | `argc = 4`；`argv[2]` = 书的 TF 卡路径，`argv[3]` = 上次存的 ref（没有为 `""`） | `argc = 4`；`argv[2] = ""`，`argv[3]` = 条目的 ref | `argc = 2` |
| Lua `start(ctx)` | `ctx.book = {path = …, ref = …}` | `ctx.open_ref = ref` | 两者都没有 |

- `argv[0]` 仍是应用 ID，`argv[1]` 仍是应用目录。用 `argc >= 4` 判断，不要假定 `argc == 2`。官方音乐应用的选择器参数不变。
- 旧的轻应用 `start()` 不接参数，多出来的参数被忽略。
- 引擎也可能被用户从启动器直接打开（没有书）：显示一页说明（怎么在设置里选它），不要报错退出。

### 3.5 读书

- ELF：用已有的只读 `bobo_sd_*`（API 4）打开 `argv[2]`：`bobo_sd_open` / `bobo_sd_seek` / `bobo_sd_read` / `bobo_sd_size`。
- Lua：仍然没有通用 TF 卡访问，只能读**这次打开的这一本**：

| 函数 | 返回 |
|---|---|
| `bobo.book.size()` | 字节数；或 `nil, err` |
| `bobo.book.read(offset, len)` | 从 `offset` 起最多 `len` 字节的字符串（到文件末尾时更短）；或 `nil, err` |
| `bobo.book.position(ref [, progress])` | `true`；或 `nil, err`（§3.6；`progress` 不写为 -1） |

- 不是带书打开时，这几个函数返回 `nil, "unavailable"`；`bobo.has("book")` 为 true 时才有书可读。
- `bobo.book.read` 的 `offset` 要在 0..2^31-1、`len` 在 0..65536：超出是参数错误（抛出 Lua 错误，和传错类型一样），不是 `nil, err`。
  大文件分多次读。

### 3.6 位置

```c
int bobo_book_position(const char* ref, int progress);   /* BOBO_OK 或 BOBO_ERR_* */
```
```lua
bobo.book.position(ref, progress)                          --> true | nil, err
```

- `ref`：≤ 255 字节，应用自己的位置格式（页序号、章节 + 偏移……）；下次打开这本书时原样回到 `argv[3]` / `ctx.book.ref`。
- `progress`：0–100，不知道写 -1；显示在首页「最近阅读」。`ref` 超长或 `progress` 越界返回 `BOBO_ERR_INVALID` / `nil, "invalid"`。
- 需要 `reader.engine`。写回的是这次打开的那本书的最近阅读条目。
- 什么时候调用：每次翻页或跳转后、退出前（`BOBO_EV_EXIT` / `stop()`）。调用只是排队，代价很小。

### 3.7 最近阅读

引擎打开的本地书照常进首页「最近阅读」：标题取书库信息或文件名，封面取书库的缩略图，条目记住打开它的引擎；从首页再点开时还用它
（原引擎不可用时按 §3.2 重新分发）。引擎不需要 `home.books` 就有这一条。系统阅读器打开过的书，条目不记引擎，从首页点开时
跟随该格式当前的设置。引擎是压在当前页面之上打开的：退出引擎回到书库或首页；开机恢复上次的书只走系统阅读器。

## 4. 阅读时长（`reading.stats`）

```c
int bobo_reading_begin(const char* key, const char* title);
int bobo_reading_page(void);
int bobo_reading_visible(bool visible);
int bobo_reading_finish(void);
```
```lua
bobo.reading.begin(key, title)   bobo.reading.page()   bobo.reading.visible(true)   bobo.reading.finish()
-- 都返回 true 或 nil, err
```

- `key`：应用自己的书 id，1–64 字节，只含 `A–Z a–z 0–9 . _ - : /`；同一本书每次用同一个 key。`title` ≤ 63 字节 UTF-8
  （更长的在字符边界上截断；Lua 可以不写）。
- 计时规则与系统阅读器相同（`ReadingStatsCore`）：只在应用在前台（画面在屏上、没被控制中心等盖住）**并且**应用说正文可见
  （`visible(true)`）时计时；5 分钟没有操作封顶；翻页（`page()`）和按键算活动；按账号分开；时钟还没校准时先挂起。
- 一个应用同时只开一本：书开着时再 `begin()` 会先结束上一本。应用退出、被换下前台时宿主自动 `finish()`。
- 统计里的键由宿主加命名空间：`app:<应用 ID>:<key>`；超过统计文件 39 字节的键长时改用 `app:#<应用 ID 的 16 位哈希>:<key 的 16 位哈希>`
  （确定性，统计页反查已装应用来显示名字）。应用不用关心。
- 阅读统计页的书目行显示「书名 · 应用名」，和本地书一样上传 BoBo 云端（键、书名、秒数）。
- 推荐顺序：打开一本书 `begin` → 正文画出来 `visible(true)` → 每次翻页 `page()` → 菜单、目录、设置页盖住正文时 `visible(false)`，
  回到正文 `visible(true)` → 离开这本书 `finish()`。

## 5. 首页书籍（`home.books`）

```c
typedef struct {
  const char* key;    /* 必填：1..64 字节，规则同 bobo_reading_begin */
  const char* title;  /* 必填：≤ 120 字节 UTF-8 */
  const char* author; /* NULL 或 ≤ 80 字节 */
  const char* ref;    /* NULL 或 ≤ 255 字节，点开时作为 argv[3] 送回 */
  const char* cover;  /* NULL 或应用目录里的 1 位 BMP（"user/c1.bmp"） */
  int progress;       /* 0..100，-1 未知 */
} bobo_home_book_t;
int bobo_home_book_put(const bobo_home_book_t* book);  /* 同时移到最前 */
int bobo_home_book_remove(const char* key);
int bobo_home_book_clear(void);                        /* 只清本应用的条目 */
```
```lua
bobo.home.put{key = "b42", title = "书名", author = "作者", progress = 37, ref = "b42:3:120", cover = "user/c42.bmp"}
bobo.home.remove("b42")
bobo.home.clear()
-- 都返回 true 或 nil, err；put 的 author、ref、cover 可以不写，progress 不写为 -1
```

- 条目和本地书一起排在首页「最近阅读」，总数仍是 10 条；**每个应用最多 3 条**，放第 4 条会挤掉这个应用自己最旧的一条。
- 点开条目：启动应用，ELF `argc = 4`、`argv[2] = ""`、`argv[3] = ref`；Lua `ctx.open_ref = ref`。应用应直接回到那本书的那个位置。
- `cover`：应用目录里 1 位 BMP 的相对路径（`bobo_file_*` 的命名规则，放 `user/` 下才会在更新时保留；可以用 `bobo_image_save[_mem]`
  从 JPEG / PNG 生成）；缺省画空白封面。
- 卸载应用：删掉它的全部条目；它当引擎打开过的本地书条目去掉原引擎，后续打开时按 §3.2 重新分发；不支持该格式的系统阅读器不会接手。
- 什么时候调用：离开一本书时（回书单、退出应用）放一次，带上最新的 `ref` 和 `progress`；不需要每页都放。
- 线程：调用只做参数和权限检查，然后排队，由系统主循环写进最近阅读；退出时排着的操作照样写完。

## 6. 完整示例

### 6.1 自带引擎的阅读应用：`app-sdk/apps/home-books-demo`

场景：一个在线阅读服务的客户端（比如自己做的某个读书平台的应用），书架、排版、翻页都是自己的。要联网，所以只能是 ELF。它不替系统
打开任何文件，所以**不需要** `reader.engine`；要的是 `reading.stats`（阅读时长进系统统计）和 `home.books`（读过的书出现在首页）。
示例不联网：书是内置的三篇短文（`src/books.c`），`src/main.c` 开头的注释写明在线应用在哪里调用 `bobo_http`。

`app.json`：

```json
{
  "id": "home-books-demo",
  "name": "书摊示例",
  "name_zh_hant": "書攤示例",
  "name_en": "Home Books Demo",
  "version": "0.1.0",
  "api": 8,
  "category": "reading",
  "developer": "BoBo",
  "description": "自带引擎的阅读应用示例（API 8）：书单、分页阅读，阅读时长计入阅读统计，读过的书放进首页「最近阅读」。不联网，书是内置的三篇短文。",
  "features": ["书单与分页阅读，点按、滑动或按键翻页", "阅读时长计入系统的阅读统计", "离开一本书时放进首页「最近阅读」，点开直接回到那一页"],
  "elf": "app.elf",
  "permissions": ["home.books", "reading.stats", "存储：在本机保存每本书读到的页数"],
  "changelog": "0.1.0：首个版本，API 8 首页书籍与阅读时长示例。"
}
```

在线版本还要加一行说明文字，例如 `"网络：连接 api.example.com 下载书架与章节"`。

代码走读（`src/main.c`）：

1. **启动**：从本应用的首页条目点开时 `argc == 4`、`argv[2]` 为空，`argv[3]` 是离开时存的 ref（`"<key>:<页序号>"`），直接打开那本书：

   ```c
   const bool from_home = argc >= 4 && argv[2][0] == '\0' && argv[3][0] != '\0';
   if (!(from_home && open_ref(argv[3]))) draw_list(BOBO_REFRESH_HALF);
   ```

   `open_ref()` 按冒号拆开、找到书、`open_book(i, atoi(colon + 1))`；页序号超出（屏幕不同、分页不同）时夹到最后一页。

2. **打开一本书**：开始计时。被拒绝（用户关掉了阅读时长）不影响读书：

   ```c
   const int rc = bobo_reading_begin(kBooks[index].key, kBooks[index].title);
   stats_on = rc == BOBO_OK;
   ```

3. **画正文**：分页（`paginate()`，用 `bobo_text_advance` 逐字折行）后画当前页；刷新之后告诉宿主正文是否可见——菜单盖住正文时不计时：

   ```c
   bobo_refresh(mode);
   if (stats_on) bobo_reading_visible(!menu_open);
   ```

4. **翻页**：快刷，并报告一次活动：

   ```c
   page = next;
   draw_reader(BOBO_REFRESH_FAST);
   if (stats_on) bobo_reading_page();
   ```

5. **离开一本书**（回书单、或退出时还开着书）：把位置写进首页条目，结束计时：

   ```c
   snprintf(ref, sizeof(ref), "%s:%d", b->key, page);
   const bobo_home_book_t entry = {.key = b->key, .title = b->title, .author = b->author,
                                   .ref = ref, .cover = NULL, .progress = progress()};
   const int rc = bobo_home_book_put(&entry);   /* BOBO_ERR_DENIED：提示去 应用信息 › 权限 打开 */
   if (stats_on) bobo_reading_finish();
   ```

6. **移除**：阅读菜单「从首页移除这本书」调 `bobo_home_book_remove(key)` 并离开（这一次不再 put）；书单「清空首页上的书」调
   `bobo_home_book_clear()`。

7. **退出**：收到 `BOBO_EV_EXIT`（Home、长按返回、休眠……）时如果还开着书，照样走第 5 步，再从 `app_main` 返回。

联网的位置（在线应用）：书单界面在绘制帧之外 `bobo_wifi_connected()` + `bobo_http("GET", …/shelf)`，解析成书单（key = 服务的书 id）；
打开书或读到章节末尾时下载章节正文再分页，ref 写成 `"<书 id>:<章>:<页>"`；封面下载一次后 `bobo_image_save_mem(…, "user/c-<id>.bmp", …)`，
把这个路径填进 `cover`。断网、未登录、接口出错、空数据都要有提示（spec §10）。

测试步骤见 `app-sdk/apps/home-books-demo/README.md`。

### 6.2 本地漫画引擎：`app-sdk/apps/comic-engine`

场景：一个比系统漫画阅读器更快、更省电的 CBZ / ZIP 引擎。用户在设置里把格式交给它，书库与首页打开这些书时系统就启动它。
示例只显示 ZIP 里**未压缩（stored）**的 JPEG / PNG 页面，压缩的页显示说明。

`app.json`：

```json
{
  "id": "comic-engine",
  "name": "极速漫画",
  "name_zh_hant": "極速漫畫",
  "name_en": "Comic Engine",
  "version": "0.1.0",
  "api": 8,
  "category": "reading",
  "developer": "BoBo",
  "description": "本地漫画阅读引擎示例（API 8）：替系统打开 CBZ / ZIP 漫画，直接显示包里的 JPEG / PNG 页面。",
  "elf": "app.elf",
  "permissions": ["reader.engine", "reading.stats", "buttons", "存储：只读打开你选择用本应用打开的漫画文件，不访问其他文件"],
  "reader": {"formats": ["cbz", "zip"], "name": "极速漫画", "description": "直接显示 ZIP 里未压缩的 JPEG / PNG 页面（示例引擎）"},
  "changelog": "0.1.0：首个版本，API 8 阅读引擎示例。"
}
```

（仓库里的文件还有 `details`、`features`。）`buttons` 是可选的：有了它才能按用户的「侧键翻页」设置区分上一页 / 下一页，并缩窄左缘
返回手势；没有它侧键照旧以上 / 下键到达。

代码走读（`src/main.c`、`src/zip.c`）：

1. **没有书**：从启动器打开时 `argc == 2`（或 `argv[2]` 为空），显示说明页：设置 › 阅读 › 阅读引擎、书库长按 › 打开方式，并用
   `bobo_has_capability("reader.engine")` 等显示三项权限现在是否开着。

   ```c
   const char *path = argc >= 4 ? argv[2] : "";
   const char *ref = argc >= 4 ? argv[3] : "";
   if (!path[0]) return show_help();
   ```

2. **打开书**：`zip_open()` 用 `bobo_sd_open` / `seek` / `read` 读文件尾部的目录结束记录和中央目录，留下图片条目并按自然顺序排序
   （`p2` 在 `p10` 前）。打不开、不是 ZIP、没有图片都显示原因和下一步，不崩溃。

3. **恢复位置**：ref 是上次存的页序号：

   ```c
   page = ref[0] ? (int)strtol(ref, NULL, 10) : 0;
   if (page < 0 || page >= book.count) page = 0;
   ```

4. **借翻页键**（只借短按，借双击会让每次翻页晚 350 ms），并缩窄左缘返回手势，让从左边起手的右滑也能翻回上一页：

   ```c
   bobo_buttons_claim(BOBO_KEY_PAGE_BACK | BOBO_KEY_PAGE_FORWARD | BOBO_CLAIM_NARROW_BACK_EDGE, BOBO_GESTURE_SHORT);
   ```

5. **开始计时**：key 用路径的短哈希（`cbz-1a2b3c4d`），书名用文件名：

   ```c
   stats_on = bobo_reading_begin(key, title) == BOBO_OK;
   ```

6. **画一页**：先在绘制帧外把这页的字节读进 `malloc` 的缓冲（`zip_read_page`），再 `bobo_image_draw_mem(…, BOBO_IMAGE_FIT)`；
   画不出来（压缩的页、坏图）时显示原因。页面真的显示出来才算正文可见：

   ```c
   const bool shown = n > 0 && bobo_image_draw_mem(image, (size_t)n, 0, top, w, h - top - foot, BOBO_IMAGE_FIT);
   ...
   bobo_refresh(mode);
   if (stats_on) bobo_reading_visible(shown);
   ```

7. **翻页**：点左 / 右半屏、滑动、借到的翻页键（`BOBO_EV_KEY`，`BOBO_BTN_PAGE_*`）、没借到时的上 / 下 / 左 / 右键（`BOBO_EV_BUTTON`）。
   每次翻页报告活动并写位置：

   ```c
   draw_page(BOBO_REFRESH_FAST);
   if (stats_on) bobo_reading_page();
   snprintf(ref, sizeof(ref), "%d", page);
   bobo_book_position(ref, book.count > 1 ? page * 100 / (book.count - 1) : 100);
   ```

8. **退出**（返回键或 `BOBO_EV_EXIT`）：再写一次位置，`bobo_reading_finish()`，`bobo_buttons_claim(0, 0)`（不写宿主也会收回），关文件、释放缓冲。

这本书自动进首页「最近阅读」（§3.7），从那里点开时 `argv[3]` 就是第 7 步存的页序号。测试步骤（做测试用的 stored CBZ、选引擎、
权限开关、卸载回落）见 `app-sdk/apps/comic-engine/README.md`。

### 6.3 借键（轻应用）：`app-sdk/apps/lua-keys`

```lua
local function claim()
  local lent, why = bobo.buttons.claim{keys = {"up", "down", "confirm"},
                                       gestures = {"short", "long", "double"}, back_edge = "narrow"}
  granted, status = lent, why        -- nil, "denied" 时界面写明原因
end

event = function(e)
  if e.type == "key" then          -- e.claimed、e.gesture
    record(e)
    draw()
  elseif e.type == "redraw" then   -- 回到前台：宿主已经自动重新借出
    draw("half")
  end
end
```

屏幕显示 `bobo.buttons.available()`、借到的键与手势、最近 8 个事件，「释放按键」调 `bobo.buttons.release()`。各板测试步骤见 `app-sdk/apps/lua-keys/README.md`。

## 7. ABI、数据与兼容

- 新增 ELF 符号（全部 `since: 8`）：`bobo_buttons_claim` `bobo_buttons_available` `bobo_buttons_gestures` `bobo_book_position`
  `bobo_reading_begin` `bobo_reading_page` `bobo_reading_visible` `bobo_reading_finish` `bobo_home_book_put` `bobo_home_book_remove`
  `bobo_home_book_clear`。旧符号的签名与语义不变（spec §5.3）。
- 新的通用错误码 `BOBO_OK` … `BOBO_ERR_LIMIT`（§8），与 Lua 的错误字符串一一对应。旧接口的错误码（`BOBO_AUDIO_*`、`BOBO_CLOUD_*` 等）不变。
- `bobo_event_t` 结构不变；`BOBO_EV_KEY = 8` 只发给调用过 `bobo_buttons_claim` 的应用；`BOBO_BTN_PAGE_BACK = 7` /
  `BOBO_BTN_PAGE_FORWARD = 8` 只出现在 `BOBO_EV_KEY` 里。
- `app_main` 的 `argc` 只在系统带书 / 带 ref 启动时为 4，其他启动仍是 2（§3.4）。轻应用 `start` 多一个可忽略的 `ctx` 参数。
- 只在应用任务里调用（ELF 的 `app_main` 所在任务；轻应用的回调）。宿主在调用里只做检查和排队，实际写入在系统主循环。
- 设备上的数据：

  | 文件 | 内容 | 兼容 |
  |---|---|---|
  | `/.bobo/app-perms.json` | `{"v":1,"apps":{"<id>":{"off":[...]}}}`：用户关掉的权限 | 新文件；缺失 = 全部按声明授予 |
  | `/.bobo/reader-engines.json` | `{"v":1,"formats":{"<ext>":"<appid>"}}`：每种格式的引擎 | 新文件；缺失 = 无显式首选；见 §3.2 |
  | `/.bobo/recent.json` | 每本书多了可选的 `app`、`ref`、`progress`（-1 未知）；应用条目的 `path` 是合成的 `app:<appid>/<key>`（只作身份，不是文件） | 双向兼容：旧固件忽略新字段，新固件读旧文件得到空值 |
  | 阅读统计 `.bin` | 格式不变；应用的书键是 `app:…` | 无格式变化 |

- 旧固件（API ≤ 7）不装 `api: 8` 的应用（导入页「需要 API 8」、`bobo push` 报 `needs_api`）。

## 8. 错误码

| ELF | 值 | Lua | 含义 |
|---|---|---|---|
| `BOBO_OK` | 0 | `true`（或返回值） | 成功 |
| `BOBO_ERR_UNAVAILABLE` | -1 | `"unavailable"` | 这块板、这个场合没有这项功能（例如不是带书打开时读书或写位置） |
| `BOBO_ERR_DENIED` | -2 | `"denied"` | 没声明这个权限，或用户在 应用信息 › 权限 里关掉了 |
| `BOBO_ERR_INVALID` | -3 | `"invalid"` | 参数不对：`key` 为空、超长或有不允许的字符，`title` 为空，`ref` 超过 255 字节，`progress` 不在 -1..100，键名 / 手势名拼错…… |
| `BOBO_ERR_BUSY` | -4 | `"busy"` | 宿主正忙，稍后再试 |
| `BOBO_ERR_IO` | -5 | `"io"` | 读写失败（TF 卡） |
| `BOBO_ERR_LIMIT` | -6 | `"limit"` | 超过上限 |

- `bobo_buttons_claim` / `_available` / `_gestures` 返回掩码（0 = 没有），不返回错误码；Lua 的 `claim` 失败时返回 `nil, err`。
- 每个返回 `int` 的 API 8 函数都要检查返回值（spec §10）；`DENIED` 不是故障，按 §1.5 调整界面。

## 9. 从 API 7 迁移

ELF：

1. 只有导入了 API 8 符号才把 `api` 改成 8（`build.py` 会报出需要的等级，spec §5.2）。
2. 改成 8 之前检查 `permissions`：长得像权限名的说明文字（单个小写英文词）会让安装失败，改成带中文或冒号的说明。
3. `app_main` 不要假定 `argc == 2`；不需要书的应用忽略 `argv[2]` / `argv[3]` 即可。
4. 借了键就处理 `BOBO_EV_KEY`，同时保留 `BOBO_EV_BUTTON` 的处理作为没借到时的回落。
5. 阅读类应用：`begin` / `visible` / `page` / `finish`（§4），离开一本书时 `bobo_home_book_put`（§5）。

轻应用：

1. `start` 可以接一个 `ctx` 参数（旧代码不用改）。
2. 升级到 API 8 时，将 `bobo.buttons.bind` 的目标改为 `up`、`down` 或 `confirm`；要取得逻辑键的借用事件，用 `claim`（同一个 `buttons` 权限）。
3. 事件表里新增 `gesture` 与 `claimed`，`long` 不变。
4. 用到 API 8 的能力就写 `"api": 8`，权限名照 §1.2 写。

商店：云端检查与商店目录接受 `api: 8` 之前，API 8 应用先本地导入测试。

## 10. 刻意保守的决定

1. Metalio 上确认键（AI 键）只借短按，不借长按和双击：长按是闪念胶囊；借双击要让每次 AI 键点按多等 350 ms。
2. 卸载应用不删用户的权限关闭记录。
3. 没有可用引擎时不列引擎专属格式，也不交给系统阅读器。
4. 首页的应用条目与本地书共用 10 条上限，每个应用最多 3 条。
5. 装上引擎不会替换原生格式的系统默认值；引擎专属格式按 §3.2 选择。
6. 图片文件夹漫画、微信读书私有书、应用经 `ReaderService` 请系统打开的书，永远用系统阅读器。
7. 返回键短按、电源键、主页、控制中心、AI 键长按、上 + 下组合键永不出借；左缘返回手势只能缩窄（§2.5、§2.6）。
