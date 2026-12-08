# BoBo 应用开发指南

第一次上手看 `docs/quickstart.md`，具体任务看 `docs/recipes/`，报错查 `docs/errors.md`。

先选路线：`docs/development.md`（轻应用与应用的区别和选择）。本文讲「应用」（ELF、ui.json）；轻应用（Lua，API 7）看
`docs/lua-apps.md` 和 `docs/API7.md`。本地安装见 `docs/recipes/local-import.md`。

本文再读：

- `docs/spec.md`：应用规范（包结构、`app.json`、API 等级、审核与安全规则）；字段参考 `docs/reference/`
- `include/bobo_app.h`：ELF 应用能调用的全部宿主接口（以它为准）；按 API 级别列出的总表是
  `docs/reference/api.md`（由 `host_symbols.json` 生成）
- `examples/`：`notes`（ELF 界面）、`weather`（HTTP 工具）；远程 MCP 的正式例子是 `apps/mcd`（麦当劳）

接口的实现以共享固件 `src/apps/ElfHostApi.cpp` 和 `src/activities/apps/ElfAppActivity.cpp` 为准。

---

## 1. 应用是什么

应用在「应用」页里像手机图标一样排列。本文讲的「应用」有下面几种写法（另一类是轻应用，见 `docs/lua-apps.md`）：

| 类型 | 内容 | 用户看到 |
|---|---|---|
| 清单应用 | `app.json` + `mcp.json` + `ui.json` | `ui.json` 描述的界面（列表、详情、表单……），数据来自云端工具 |
| 清单应用（无 ui.json） | `app.json` + `mcp.json` | 自动生成的「工具面板」：选工具 → 填参数 → 看结果 |
| ELF 应用 | 另有 `src/*.c` 编译出的 `app.elf` | 应用自己画的界面 |
| 两者兼有 | ELF 界面 + `mcp.json` | 界面里登录/浏览/操作；AI 助手不打开应用也能调用工具 |

**原则：先写 `mcp.json`，再写 `ui.json`**——`mcp.json` 把服务的接口作为工具放到 BoBo 云端
（密钥、OAuth 在 BoBo 网站「应用与连接」里配置，加密存在服务器），AI 语音助手和设备上的界面用的是同一套工具。
`ui.json` 只是数据（第 8.1 节），不写代码就能在设备上做出浏览、查询、领券这类界面；
需要复杂交互（动画、画图、本地硬件、离线数据）时才写 ELF。

ELF 只在用户打开应用时才加载进 PSRAM，退出即卸载；MCP 工具是数据，不运行应用代码。

## 2. 源码目录

正式应用放在 `apps/<id>/`（`examples/` 只放示例）：

```
apps/<id>/
  app.json        清单（必需）
  mcp.json        工具（可选；在 BoBo 云端执行，AI 和界面共用）
  ui.json         设备端界面（可选；app.json 里写 "ui": "ui.json"，见 8.1）
  icon.png        启动器图标，正方形黑白线条图，构建时转成 40/56 px 1-bit
  src/            C 源码，子目录也会编译（第三方库放 src/third_party/）
  tools/          数据生成脚本等（不进设备）
  files/          需要和应用一起放到设备上的数据文件（见 7.3）
  README.md       功能、数据来源与许可、测试步骤、已知限制
  NEEDS.md        需要平台/固件补的能力（见第 9 节）
```

`<id>` 是商店 slug：`[a-z0-9][a-z0-9-]{1,38}[a-z0-9]`，也是装到设备后的文件夹名（固件的应用目录 `sdpaths::kAppsDir/<id>/`；开发协议里写作 `apps/<id>/`）。

`app.json` 关键字段（完整说明见 `docs/reference/app-json.md`）：

```json
{
  "id": "bubei", "name": "不背单词", "name_en": "Words", "version": "0.1.0",
  "api": 1, "min_firmware_build": 177,
  "description": "一句话说明", "elf": "app.elf", "mcp": "mcp.json"
}
```

本 SDK 的宿主符号表（`host_symbols.json`）到 API 7；旧应用继续兼容。API 7 给 ELF 新增 `bobo_has_capability`、
`bobo_random_seed`、`bobo_locale`（`docs/API7.md` §8），同时带来轻应用的 Lua 运行时。代码里用到 `double` 或 64 位整数的乘除、取模、转换时，编译器会调用
固件导出的 libgcc 函数，需要声明 `api: 6`（构建会告诉你需要的级别）。用到 TF 卡只读访问、音频输出、图片解码或常亮（`bobo_sd_*`、`bobo_audio_*`、`bobo_image_*`、`bobo_keep_awake`、`bobo_draw_status_bar`）时必须声明 `api: 4`。使用本地 OAuth 收件箱、能力查询或硬件随机数时必须声明 `api: 2`，
调用云端工具（`bobo_cloud_call_*`）时必须声明 `api: 3`，旧固件会在清单检查时拒绝加载，而不是到 ELF 重定位才缺符号。各等级的首个固件构建号见 `docs/spec.md` §5.1；不要用猜测的构建号代替 `api`。

## 3. 硬件与显示

| | 3.97 寸（ESP32-S3） | 4.7 寸 Plus（ESP32-S31） |
|---|---|---|
| 竖屏逻辑分辨率 | 480 × 800 | 684 × 1216 |
| 像素密度 | ~235 PPI | ~297 PPI（同样物理尺寸约 1.25 倍像素） |
| 字体 SMALL / BODY / TITLE | 8 / 10 / 12 pt | 10 / 12 / 15 pt |
| PSRAM | 8 MB，应用运行时约 3.5 MB 空闲（`bobo info` 的 `heap.psram_free`） | 8 MB |
| 输入 | 触摸为主，实体键因机型而异 | 触摸为主，实体键因机型而异 |

- 只有黑白两色（`black` 参数），没有灰度。图标在构建时转成 1-bit 位图，用 `bobo_draw_bitmap` 画；运行时的 JPEG/PNG（封面、照片）用 API 4 的 `bobo_image_*`，固件抖动成黑白（和系统书架封面一样）。
- **坐标从 `bobo_screen_width()/height()` 推算，不要写死 480/800。** 尺寸（行高、按钮、边距）按密度缩放：

  ```c
  static int px(int n) { return bobo_screen_width() > 600 ? n * 5 / 4 : n; }  /* 以 3.97 寸为基准 */
  ```

- 触摸目标至少 `px(48)` 高。墨水屏没有滚动动画：长列表用分页（上下滑、翻页键、页码），不要逐行滚动。
- 刷新模式和系统界面一致：**换页、翻页、点按后的结果都用 `BOBO_REFRESH_FAST`**（只改变化的像素，不闪）。
  `HALF`（闪一下，清残影）只用于：应用的第一屏、屏幕被键盘或控制中心盖过之后（`BOBO_EV_REDRAW`）、
  二维码和大面积图片、以及大约每 20 次 FAST 一次。**不要用 `FULL`**（连闪几下），也不要每点一下就整屏重画再刷新。
- 等网络时不要把整页换成「加载中」：在当前页上画一个小提示条（例如底部一个圆角框）并 FAST 刷新，
  结果出来后重画本页再 FAST 刷新。只有屏幕上还不是本应用的画面（刚启动、刚关键盘）时才画整页加载。

### 字形覆盖

系统字体（方正中雅宋子集）只有：ASCII、Latin-1（U+0020–U+00FF）、常用汉字和标点、全角符号、UI 文案用到的字。
**没有国际音标（U+0250–U+02FF）、ŋ（U+014B）等**，缺字画不出来。需要特殊字形时，在构建时从许可宽松的字体
（OFL：Noto Sans、Charis SIL 等）生成 1-bit 位图字形表放进应用，自己拼着画。

## 4. 宿主接口要点（API level 1）

完整签名见 `bobo_app.h`。下面是源码里的实际语义和限制：

**语言与链接**
- 只编译 C（gnu11，`-Os`），没有 C++。只能调用 `bobo_*` 和头文件末尾列出的 libc 子集：
  `malloc/calloc/realloc/free`、`mem*`、`str{len,cmp,ncmp,chr,rrchr,str,cpy,ncpy,cat}`、
  `snprintf/vsnprintf`、`atoi/strtol/strtoul/strtod`、`abs`、`qsort`。
- **没有** `printf`、`sscanf`、`memchr`、`strcasecmp`、ctype（`isdigit` 等的宏会引用缺失符号）、
  math（`sqrt/floor/pow/sin`…）、`time`。用到任何其他符号，应用会加载失败，日志里有
  `ELF needs unknown symbol <名字>`。缺的自己写，或按第 9 节申请。
- 整数、`float`、`double`、`int64_t` 运算都可以直接写。编译器为它们调用的 libgcc 函数（`__divdf3`、`__muldf3`、
  `__udivdi3`、`__clzsi2` 等）由固件导出（API 6，见 `docs/reference/api.md`），应用不再自带：以前 S31 上
  `divdf3.o` / `_clzsi2.o` 的非 PIC 重定位（`R_RISCV_HI20`）和 S3 上 64 位除法的链接器断言都不会再出现，
  `udiv64`、`compat_fp.c` 这类绕法也不再需要。代价：用到它们的应用要声明 `"api": 6`。
  `double` 在两块板上都是软件实现（S3 的 `float` 有硬件），循环里优先 `float` 或定点数。

**内存**
- `malloc` 优先从 PSRAM 分配。应用代码和数据也在 PSRAM。`app.elf` 不能超过 512 KB。
- 应用任务的栈只有 12 KB（内部 RAM）：局部变量控制在 1 KB 以内，大缓冲用 `malloc` 或 `static`。

**屏幕**
- 绘图写进帧缓冲，`bobo_refresh()` 之后才显示。从第一次绘图到 `bobo_refresh()` 期间应用独占显示锁，
  系统什么都画不了：这段时间只做绘图，网络和文件操作放在前面或后面。
- `bobo_draw_header(title)` 画系统标题栏（状态行、标题、触摸板上的返回箭头），返回内容区的起始 y。
- `bobo_draw_text` 的 y 是文字行的顶部。`bobo_text_width` 用来测量和换行（参见 `examples/notes` 的 `draw_wrapped`）。

**输入**（`bobo_wait_event`）
- `BOBO_EV_TAP / LONG_TAP`（x, y）、`BOBO_EV_SWIPE`（dx/dy 取 -1/0/1）、`BOBO_EV_BUTTON`（`BOBO_BTN_*`）。
- 点击标题栏左上角的返回区域、从屏幕左边缘向右滑，都会以返回键事件送来，而不是 TAP/SWIPE。
  应用里的横向滑动手势不要从最左边开始。
- **触摸设备在开启 AI 语音后，确认键会全局打开 AI 助手，应用收不到 `BOBO_BTN_CONFIRM`。** 所有操作都要能用触摸完成；
  实体键只作补充（上下/左右翻页，返回）。
- `BOBO_EV_REDRAW`：屏幕被系统遮挡过（键盘、控制中心），要重画。
- `BOBO_EV_EXIT`：系统要关闭应用，必须在 3 秒内从 `app_main` 返回。长按返回键 1.5 秒也会发出 EXIT。
- 事件队列 16 条，满了会丢：不要长时间不调用 `bobo_wait_event`。长任务里用 `bobo_wait_event(&ev, 0)` 轮询，
  看到 EXIT 就收尾。

**键盘**：`bobo_keyboard(title, initial, out, size, password)`，最多 1024 字符，取消时返回 false。
用于输入 token、验证码、搜索词；避免让用户敲很长的内容。

**状态库**（`bobo_state_get/set`）
- 存在应用目录的 `state.json`（混淆存储，网页文件管理/WebDAV 读不到），更新应用时保留。
- `mcp.json` 的 `{{state.x}}` 读的就是这里：token、服务器地址、用户选项放这里。
- 每次 `set` 都会重写整个文件：只存小而少的值（几 KB 以内），不要存学习进度、设备列表这类大数据。

**文件**（`bobo_file_read/write`）
- 名字是应用目录里的相对路径，只允许 `[A-Za-z0-9._-/]`，最长 96 字符，不能有 `..`；
  `app.json`、`mcp.json`、`app.elf`、`state.json` 不能用文件接口读写。
- `bobo_file_read` **只能从文件开头读**，最多 `size` 字节。大文件就整体读进 PSRAM 缓冲（几 MB 没问题）。
- `bobo_file_write` 截断后整体重写，不是原子操作：重要数据先写到另一个文件名，读回校验，再用它。
  不能创建目录：子目录必须随应用一起装好（第 7 节）。

**网络**（`bobo_http`）
- 只支持 `https://`，只支持 GET 和 POST。证书用系统 CA 包校验，HTTP 头可自定义。
- 同步阻塞，超时 20 秒。响应体最多 `out_cap - 1` 字节，超出部分截掉；**拿不到响应头**。
- 返回 HTTP 状态码；Wi-Fi 未连接、TLS 失败、内部 RAM 不足（语音会话占用时）都返回 -1。
  先 `bobo_wifi_connected()`（Wi-Fi 按需开启：没连时它会自动连上，最多等 10 秒），失败给用户可读的提示和重试按钮。
- 调用前先画「加载中」并 `bobo_refresh`，让用户知道在等。

**其他**：`bobo_millis`、`bobo_delay`、`bobo_log`（进串口日志，前缀 `[APP] <id>:`，每条最多 1023 字节，
`bobo logs` 收到完整一条）、
`bobo_battery_percent`。**目前没有日历时间**（见第 9 节）。

### API level 2：局域网 OAuth 与能力查询

API 2 只追加入口，不改变 API 1 的事件、结构体或函数签名：

- `bobo_capabilities()`：查询宿主实际支持的安全能力。处理含凭据 URL 的应用必须同时检查 `BOBO_CAP_HTTP_LOG_PRIVACY` 与 `BOBO_CAP_MCP_LOG_PRIVACY`，不得用编译宏假定设备已经修复。
- `bobo_random_bytes(out, size)`：STA Wi-Fi 已连接时取得 1–64 字节硬件随机数；失败不使用计时兜底。
- `bobo_auth_inbox_open/poll/close`：应用私有、十分钟的 OAuth 收件箱，固定回跳地址 `http://homeassistant.local:8123`。临时 mDNS 名称不改变永久 DHCP 主机名；已有名称或服务占用时拒绝自动接收。
- 收件箱在应用任务中约每 100 ms `poll`，不新建服务任务。只消费通过 state 校验的一次性 code；缓冲不足不消费结果。离开登录页、打开手工键盘、取消或退出时应主动 `close`，宿主在应用任务结束后也会兜底清理。
- 这些调用必须在绘图帧外执行。收件箱仅解决本地回调，不使原有同步 `bobo_http` 变为可取消，也不证明小米服务接受裸 redirect。

完整参数、错误码和上限以 `bobo_app.h` 为准。

### API level 3：经 BoBo 云调用自己的工具

ELF 应用可以调用自己 `mcp.json` 里的工具（在 BoBo 云端执行，用的是用户在 BoBo 网站上填的设置和授权，
和 `ui.json` 界面同一条路，不计费）。用到这些函数的应用必须声明 `"api": 3`；运行时可用
`bobo_capabilities() & BOBO_CAP_CLOUD_CALLS` 检查。

```c
int  bobo_cloud_call_start(const char *tool, const char *args_json, const char *select_json);
int  bobo_cloud_call_poll(int handle, char *out, size_t out_size, size_t *out_len);
void bobo_cloud_call_cancel(int handle);
```

- `tool` 不带前缀（`"query-meals"`），宿主补上本应用 `mcp.json` 的 `"<prefix>_"`：应用只能调用自己的工具。
  `args_json` 是 JSON 对象（NULL 即 `{}`），`select_json` 是 NULL 或点路径数组（云端裁剪结果）。
- 请求在宿主的任务里进行，应用任务不阻塞：每 100–200 ms `bobo_wait_event(&ev, 100)` 一次、处理事件
  （尤其 `BOBO_EV_EXIT`），再 `poll`。同一时间只有一个调用（第二个返回 `BOBO_CLOUD_ERR_BUSY`）。
- `poll` 返回 `BOBO_CLOUD_PENDING`（进行中）、`BOBO_CLOUD_DONE`（`out` 是工具返回的文本，多半是 JSON）或错误：
  `NETWORK`、`NOT_SET_UP`（网站上没添加/没设置，或设备没登录 BoBo 账号）、`AUTH`（授权过期）、`RATE`、
  `TOOL`（工具报错，`out` 是说明）、`BUFFER`（`out` 太小，`*out_len` 是需要的大小，换大缓冲再 `poll`）。
  除 `BUFFER` 外，返回结果后句柄即失效。结果最长 64 KB，缓冲从 PSRAM `malloc`。
- `NOT_SET_UP`/`AUTH` 时提示用户到 BoBo 网站「应用与连接」处理（可以画二维码指向 `https://<BoBo 网站>/connections`）。

### API level 4：TF 卡只读、音频、图片、常亮

API 4 只追加入口，不改 API 1–3 的签名。用到这些函数的应用必须声明 `"api": 4`；运行时可查
`BOBO_CAP_SD_READ`、`BOBO_CAP_AUDIO`（板子有扬声器）、`BOBO_CAP_IMAGE`、`BOBO_CAP_KEEP_AWAKE`。
正式例子：`apps/music`（本地音乐播放器）。

**TF 卡（只读）**

```c
int bobo_sd_open(const char* path);                   /* 句柄 > 0，或 -1 */
int bobo_sd_read(int handle, void* buf, size_t size); /* 读到的字节数，到结尾为 0，出错 -1 */
bool bobo_sd_seek(int handle, uint32_t offset);       /* 从文件开头算 */
int32_t bobo_sd_size(int handle);
void bobo_sd_close(int handle);
int bobo_sd_dir_open(const char* path);
bool bobo_sd_dir_next(int handle, bobo_sd_entry_t* entry); /* name、is_dir、size；没有了返回 false */
void bobo_sd_dir_close(int handle);
```

- 路径是绝对 UTF-8 路径（`"/Music/晴天.flac"`），最长 255 字节，不能有 `.`、`..` 段、反斜杠和控制字符。
  `/.bobo`（系统和所有应用的数据）读不到，根目录列表里也看不到。名字超过 255 字节的条目被跳过。
- 只读：写文件仍然只能写自己的应用目录（`bobo_file_write`）。同时最多 8 个文件、4 个目录；应用退出时宿主全部关掉。
- 列目录是卡上的顺序（不排序）；隐藏文件夹（`.` 开头）要不要扫由应用决定。

**音频输出**

```c
int bobo_audio_open(uint32_t sample_rate, int channels);   /* BOBO_AUDIO_OK 或 BOBO_AUDIO_ERR_* */
size_t bobo_audio_write(const int16_t* pcm, size_t frames); /* 交错 16 位 PCM，返回收下的帧数 */
size_t bobo_audio_space(void);        /* 现在能写多少帧 */
uint32_t bobo_audio_played(void);     /* open / flush / 换采样率以来真正播出的输入帧数 */
uint32_t bobo_audio_buffered_ms(void);
int bobo_audio_pause(bool paused);
void bobo_audio_flush(void);          /* 丢掉排队的音频（跳转、换歌） */
void bobo_audio_set_volume(int percent);
int bobo_audio_state(void);           /* CLOSED / PLAYING / PAUSED / INTERRUPTED */
int bobo_audio_route(char* name, size_t size); /* SPEAKER，或 HEADSET（name 是耳机名） */
void bobo_audio_close(void);
```

- 任意采样率（8–192 kHz）、1–8 声道。宿主混成单声道，用 48 抽头多相低通插值重采样到扬声器的采样率
  （`voice::voiceAudio().sampleRate()`，3.97 寸上是 16 kHz；连上蓝牙耳机时可能是别的值，宿主跟着变），
  经 `voice::VoiceAudio` 播出（蓝牙耳机也走这条路）。
- 写进去的音频先进宿主的 PSRAM 环形缓冲（单声道、原采样率，2^18 个采样：44.1 kHz 约 5.9 秒），
  由宿主任务（优先级 5）按时钟每 20 ms 送一块给扬声器，扬声器队列里只保持约 0.25 秒。所以应用任务
  画图、刷新墨水屏（FAST 约 0.5 秒、HALF 更久）、扫描文件、解码 JPEG 时音乐不断，只要在这些操作之间把缓冲填满
  （解码到 `bobo_audio_space()` 小于一帧为止）。一次阻塞不要超过约 4 秒。
- 第一次 `open` 要唤醒音频模块，约 0.8 秒：画好界面再调用。再次 `open` 只改输入格式；采样率变了会丢掉排队的音频，
  只改声道数不丢。同一格式的下一首可以直接接着写（无缝）；切到别的采样率先等 `buffered_ms` 降到 0。
- 播放位置 = 应用开始写的位置 + `bobo_audio_played()`（`flush` 后从 0 算）。暂停在 0.1 秒内停声，
  已排队没听到的部分保留，继续时从停下的地方接着放。
- **只在前台**：应用退出（返回、长按返回、回主页、休眠）时宿主关掉音频并恢复系统音量。
- 语音助手对话或闪念胶囊录音要用扬声器时，宿主暂停、保留位置，发 `BOBO_EV_AUDIO`（`button` =
  `BOBO_AUDIO_EV_INTERRUPTED`）；对方用完再发 `BOBO_AUDIO_EV_AVAILABLE`，应用调 `bobo_audio_pause(false)`
  继续（对方还在用时返回 `BOBO_AUDIO_ERR_BUSY`）。对话期间语音用系统音量，应用的音量只在播放时生效。
- 应用退出前不需要自己 `close`，但应该保存播放位置。

**图片**

```c
bool bobo_image_draw(const char* path, int x, int y, int w, int h, int flags);
bool bobo_image_draw_mem(const void* data, size_t size, int x, int y, int w, int h, int flags);
bool bobo_image_save(const char* path, uint32_t offset, uint32_t length, const char* name, int w, int h, int flags);
bool bobo_image_save_mem(const void* data, size_t size, const char* name, int w, int h, int flags);
```

- JPEG（基线；渐进式只按 1/8 精度解码）、PNG、BMP。用的是固件封面转换器（`JpegToBmpConverter` /
  `PngToBmpConverter` 的 1-bit Atkinson 版本，首页书封用的同一套），缩放到框里并抖动成黑白。界面帧只有黑白两色，
  不走阅读器的灰阶波形。`FIT` 整张放进框里，`FILL` 铺满框、居中裁掉多余部分。
- `path` 以 `/` 开头是 TF 卡路径（规则同 `bobo_sd_open`），否则是应用目录里的文件。
- 解码一张大 JPEG 要 0.1–1 秒（转换在宿主的 16 KB PSRAM 栈任务里跑，应用任务等它）。**在绘图帧外用
  `bobo_image_save` 转一次**，存成应用目录里的 1-bit BMP（`length > 0` 时取 `path` 的
  `[offset, offset + length)`，即音乐文件内嵌的封面），以后 `bobo_image_draw` 这个 BMP 只是拷贝像素，很快。
- **4 级灰**：`flags` 再或上 `BOBO_IMAGE_GRAY`，`bobo_image_save` 存 2-bit（4 级）BMP；`bobo_image_draw` 这种 BMP 时，
  宿主在这一帧的刷新里加一次灰阶处理（阅读器图片页的流程：底图刷新 + 灰阶波形，约 1 秒），之后不动它的 FAST 帧它保持灰阶。
  图片从屏上消失的那一帧宿主把 FAST 升成 HALF（否则会留灰点）。一屏只放一张大图用它（例：音乐播放页的唱片套）；
  夜间模式或不支持灰阶的屏上自动抖动成黑白。

**系统**

```c
void bobo_keep_awake(bool on);   /* 播放时不自动休眠（也不降频）；应用退出时自动取消 */
int bobo_draw_status_bar(void);  /* 只画系统状态行（时间、电量、Wi-Fi），返回其下方的 y */
```

- `bobo_draw_status_bar` 给自己排标题的页面用（不要系统标题栏）；状态行区域（y < 返回值）的点击打开控制中心，应用收不到。
- 从这一版起，**应用被控制中心、语音助手等遮住时，绘图调用不生效**（以前会画到对方的界面上）；回到应用时照常收到
  `BOBO_EV_REDRAW`。定时刷新（进度条等）不用自己判断是否被遮住。

## 5. 应用骨架

```c
#include <string.h>
#include "bobo_app.h"

static int px(int n) { return bobo_screen_width() > 600 ? n * 5 / 4 : n; }

static void draw(void) {
  const int w = bobo_screen_width();
  bobo_clear();
  int y = bobo_draw_header("示例") + px(16);
  bobo_draw_text(BOBO_FONT_BODY, px(24), y, "你好，墨水屏", true, false);
  bobo_refresh(BOBO_REFRESH_FAST);
}

int app_main(int argc, char *argv[]) {
  (void)argc; (void)argv;            /* argv[0] = id，argv[1] = 应用目录 */
  bool dirty = true;
  for (;;) {
    if (dirty) draw();
    dirty = false;
    bobo_event_t ev;
    if (!bobo_wait_event(&ev, 60000)) continue;   /* 超时：可在这里做定时刷新 */
    switch (ev.type) {
      case BOBO_EV_EXIT: return 0;
      case BOBO_EV_REDRAW: dirty = true; break;
      case BOBO_EV_BUTTON:
        if (ev.button == BOBO_BTN_BACK) return 0;   /* 有子页面时先回上一页 */
        break;
      case BOBO_EV_TAP: /* 命中测试，改状态，dirty = true */ break;
      case BOBO_EV_SWIPE: /* 翻页 */ break;
    }
  }
}
```

建议的结构：一个 `page` 枚举 + 每页 `draw_xxx()` / `on_tap_xxx()`；所有可点区域在绘制时记进一个小数组
（矩形 + 动作），点击时查表，避免绘制和命中测试的坐标不一致。返回键先回上一页，在首页才退出。

## 6. 界面规范（与系统一致）

- 每页顶部用 `bobo_draw_header`，标题用中文。
- 列表行：左边距 `px(24)`，行高不小于 `px(56)`，行间细线 `bobo_draw_line(..., 1, true)`；主文字 BODY，副文字 SMALL。
- 按钮：`bobo_draw_round_rect`（线宽 2，圆角 `px(10)`），主要按钮用 `bobo_fill_round_rect` 黑底白字。
- 选中/开关状态用黑底反白或实心/空心圆，不要用灰色。
- 空状态、加载中、出错都要有一句中文说明和下一步（「重试」「去登录」）。
- 不要在一次操作里连续刷新多次；点一下只刷新一次。
- 在两种屏幕上都截图检查（`bobo shot`）；只在一种屏上看过不算验证过布局。

## 7. 构建、上机、调试

工具都在 `tools/bobo.py`（下文 `bobo`），先跑一次 `bobo doctor`：它检查工具链、pyserial 和设备，
缺什么会给出安装方法。环境准备见 `docs/quickstart.md`，所有命令见 `bobo --help`，报错对照 `docs/errors.md`。

### 7.1 构建

```
bobo build apps/<id>            # 两个目标（s3 和 s31）都编译
bobo check apps/<id>            # 再按设备加载器的规则检查 ELF
```

两个目标都必须编译通过。结果在 `apps/<id>/dist/<target>/<id>/`（`dist/` 不进 git）。
构建链接固件导出表的存根（`host_symbols.json`）并带 `-z defs`：调用固件没有的函数在构建时就报
`undefined reference`；用到的符号需要的 API 级别高于 `app.json` 的 `"api"` 时构建失败并给出该写的数字。
未裁剪的 `app.debug.elf` 留在 `dist/build/<target>/` 和 `dist/symbols/`，崩溃定位用。

### 7.2 上机测试

设备上先打开 **设置 › 系统 › 开发者模式**（推送、安装、读写文件需要）。用数据线连电脑；设备休眠时 USB
口会消失，按电源键唤醒。`bobo` 通过询问每个 USB 串口的 `sys.info` 找到设备，多台时用 `--port`。

```
bobo push apps/<id> --run      # 按所连设备构建、上传、安装（保留 state.json、user/）、打开，约几秒
bobo shot -o out.png                   # 截图（竖屏：3.97 寸 480×800，Plus 684×1216）
bobo tap 240 400                       # 点击（截图里的坐标）；swipe left|right|up|down、key back、text "..."
bobo logs --seconds 20                 # bobo_log 输出和应用启动/退出事件
bobo state                             # 界面栈、前台应用
bobo stop                              # 让 app_main 返回，报告返回值和剩余栈
```

- 改完界面一定截图看一遍，两种屏都看。
- 协议细节（给脚本和 AI 用）：`docs/protocol.md`；`bobo --json <命令>` 输出 JSON。

串口文本命令（`CMD:` 前缀）仍然可用，`bobo cmd "<命令>" --wait 5` 发送并打印设备输出：

| 命令 | 作用 |
|---|---|
| `GO_APPS` / `GO_HOME` | 回到应用页 / 首页 |
| `APPS:LIST` | 重新扫描并列出应用（也会安装 `/apps/` 下侧载的应用） |
| `MCP:TOOLS` | 列出 AI 能看到的全部工具 |
| `MCP:STATUS` / `MCP:REFRESH` | MCP 服务状态 / 立即重建工具表 |
| `MCP:CALL:<工具名> <json 参数>` | 调用设备工具（音量、亮度等），打印返回 |
| `APPS:CLOUD` | 列出 BoBo 网站上的应用连接（状态、工具数） |
| `APPS:CALL:<工具名> <json 参数>` | 经云端调用应用工具，打印耗时、大小和结果结构（只有键和类型，不含值） |
| `APPS:CALLRAW:<工具名> <json 参数>` | 同上，并打印结果前 4000 个字符（写 `ui.json` 时看真实字段用） |
| `APPS:UI:<id>` | 检查已安装应用的 `ui.json`：首页、`kind`、`open` 指向的页面是否存在 |

未知命令回 `ERR:unknown`。**不要用的命令**：`BTN:CONFIRM`（会打开 AI 助手）、`REBOOT`、`WEREAD_SIGNOUT`、
`SET_LANG:`、`OTA_RELEASE:`、`FACTORY:`、`VOICE:*`、`WIFI_*`、`VCOM:` 等改设置或账号的命令。

### 7.3 数据文件

应用需要的数据（词库、图标表等）放在 `files/` 下，用 `tools/` 里的脚本从原始数据生成。
`build.py` 会把 `files/` 的内容原样复制进 `dist/<target>/<id>/`，`bobo push` 再把整个文件夹（含子目录）传上设备，
所以应用里用 `books/cet4.bin` 这样的相对路径就能读到。需要的子目录也在这里预先建好（运行时还不能建目录）。
商店包也带上它们：`pack.py` 把 `files/<路径>` 放进 zip，设备商店装成应用目录里的 `<路径>`，和侧载结果一样。
规则：最多一层子目录、路径不超过 64 个字符（`A–Z a–z 0–9 . _ -`，每段以字母或数字开头）、最多 16 个文件，
不能叫 `app.json`、`app.elf`、`mcp.json`、`icon.bin`、`state.json`、ui 文件名，也不能放在 `user/` 下；每块主板下载的文件合计不超过 2 MB。
（每个文件在设备的商店目录里占一条，目录有 96 KB 的读取上限，所以小文件请合并。）
详见 `docs/recipes/data-files.md`。

### 7.4 看日志排错

- 加载失败：屏幕显示「应用无法启动」或「此应用不支持本设备」（为另一块板子构建的 ELF），日志里有原因
  （`ELF needs unknown symbol ...`、`app.elf refused before relocation: ...`）。
- 应用崩溃会让整机重启。重启后 `bobo crash --symbolize`：崩溃的应用、版本、出错的源码文件和行号、调用者
  （见 `docs/recipes/debug-crash.md`）。
- `app_main returned 0, stack left N` / `bobo stop` 的 `stack_left`：退出时栈剩余字节，低于 2000 就要减栈。

## 8. AI 工具（`mcp.json`）

格式见 `docs/recipes/cloud-tools.md` 与 `docs/spec.md`。**工具在 BoBo 云端执行**：用户在 BoBo 网站「应用与连接」里添加应用、填写设置或授权
（API Key 或 OAuth，加密保存在服务器），阶跃与小智两条语音路线拿到的是同一套工具。设备上的应用只负责界面，
设备不再执行 `mcp.json`。要点：

- 工具名对模型显示为 `<prefix>_<name>`；一个账号全部应用合计最多 64 个工具，单个描述最多 600 字符，参数 schema 最多 3000 字符。
- 需要登录的应用在 `app.json` 里声明 `"auth": { "type": "oauth", "provider": "<管理员配置的 OAuth 客户端标识>" }`；
  授权后 `{{state.access_token}}` 就是令牌，过期前云端自动刷新。远程 MCP 服务器支持 MCP 标准授权时，用户在网页上直接授权即可。
- `{{device.id}}` 在云端是「账号 + 应用」的稳定 ID（与设备无关）。
- 描述写中文，说清楚什么时候用、参数含义和单位、返回什么；参数尽量少而明确（枚举优于自由文本）。
- 响应用 `select`（点路径）和 `max_chars`（默认 2000）裁剪，只把模型需要的字段交给它。
- `requires` 列出必须先存在的状态键（例如没登录就不提供工具）。
- 模板：`{{args.x}}`、`{{state.x}}`、`{{device.id}}`，可加 `|url`、`|json`。只能请求 `https://`。
- `tools` 里工具的 `description` 也可以用 `{{state.x}}` / `{{device.id}}`（例如把应用整理好的设备表告诉 AI）：
  建工具表时展开，`state.json` 一变就重建；`{{args.x}}` 原样保留。原文最多 600 字节，展开后最多 2000 字节
  （按 UTF-8 边界截断，超出部分丢掉，所以把重要的话写在模板前面）。`app.json` 里 `secret: true` 的设置项，
  以及名字含 `token`、`secret`、`password`、`passwd`、`cookie`、`key`、`auth`、`session` 的键一律展开为空：
  描述会发给语音服务商，凭据不能进去。远程服务器给的描述不展开。
- 单次调用 20 秒超时，描述里不要承诺更长的操作。云端只能访问公网 `https://` 地址（拒绝内网地址），回复最多 48 KB。
- 每次云端工具调用按管理员设定的单价从用户 BoBo 余额扣费。
- 验证：在 BoBo 网站「应用与连接」里打开应用，看到工具列表，用「测试」调通，再用语音实际问一次。

### 8.1 设备端界面（`ui.json`）

`mcp.json` 的工具在云端执行；`ui.json` 声明设备上的几屏界面，每屏的数据来自一次工具调用（经 BoBo 云，
用户自己操作不计费）。固件里的 `CloudAppActivity` 负责网络、缓存、分页、加载/出错/空状态和刷新，
应用只写数据，不写代码。完整规格见 `docs/recipes/ui-json-app.md`，正式例子是 `apps/mcd/ui.json`。

用户打开应用时，固件先查 BoBo 网站上的连接：还没添加、没设置好、授权过期时显示二维码（扫码直达网站对应页面）
和「刷新」「应用信息」按钮；连接就绪后显示 `home` 页。没有 `ui.json` 的应用显示自动生成的工具面板。

**屏幕种类**：`menu`（首页/菜单：顶部最多 4 张数字卡片 + 入口列表）、`list`（结果里的数组，分页、分类标签、
服务器翻页）、`detail`（键值行、分组、长文字）、`form`（文字/数字/选择/步进/开关，提交时调用工具或打开下一屏）、
`text`（markdown/HTML 转纯文字分页）、`json`（通用结果查看器）。

**完整示例**（一个查询天气、收藏城市的应用；工具在 `mcp.json` 里叫 `now` 和 `forecast`，前缀 `wx`）：

```json
{
  "schema": 1,
  "home": "home",
  "state": {"city": "北京"},
  "maps": {"wind": {"N": "北风", "S": "南风", "E": "东风", "W": "西风", "*": "风向不定"}},
  "screens": {
    "home": {
      "kind": "menu",
      "title": "天气 · {{state.city}}",
      "load": {"tool": "now", "args": {"city": "{{state.city}}"}, "cache": 600},
      "summary": [
        {"label": "气温", "value": "{{result.now.temp|suffix:°C}}"},
        {"label": "风", "value": "{{result.now.windDir|map:wind}}"}
      ],
      "items": [
        {"label": "城市", "value": "{{state.city}}", "open": "cities"},
        {"label": "未来 7 天", "open": "days"},
        {"label": "原始数据", "view": "result"}
      ]
    },
    "cities": {
      "kind": "menu",
      "title": "选择城市",
      "items": [
        {"label": "北京", "checked": "state.city == 北京", "set": {"city": "北京"}, "back": true},
        {"label": "上海", "checked": "state.city == 上海", "set": {"city": "上海"}, "back": true},
        {"label": "其他城市…", "open": "search"}
      ]
    },
    "search": {
      "kind": "form",
      "title": "其他城市",
      "fields": [{"key": "city", "label": "城市拼音", "type": "text", "required": true, "placeholder": "hangzhou"}],
      "submitLabel": "确定",
      "submit": {"set": {"city": "{{input.city}}"}, "back": 2, "message": "已切换到 {{input.city}}"}
    },
    "days": {
      "kind": "list",
      "title": "未来 7 天",
      "load": {"tool": "forecast", "args": {"city": "{{state.city}}", "days": 7}},
      "items": "daily",
      "row": {
        "title": "{{item.date|date}}",
        "subtitle": "{{item.text}}",
        "value": "{{item.min}}~{{item.max}}°C"
      },
      "tap": {"open": "day", "params": {"day": "{{item}}"}},
      "empty": "暂无预报"
    },
    "day": {
      "kind": "detail",
      "title": "{{params.day.date|date}}",
      "fields": [
        {"label": "天气", "value": "{{params.day.text}}"},
        {"label": "最高", "value": "{{params.day.max|suffix:°C}}"},
        {"label": "最低", "value": "{{params.day.min|suffix:°C}}"},
        {"label": "降水概率", "value": "{{params.day.pop|suffix:%}}"}
      ],
      "text": "{{params.day.summary}}"
    }
  }
}
```

**结构参考**（TypeScript 写法，`T` = 模板字符串，`Cond` = 条件，`Path` = 路径）：

```ts
type UiJson = { schema: 1; home?: string; state?: Record<string, string>;
                maps?: Record<string, Record<string, string>>; screens: Record<string, Screen> };
type Load   = { tool: T; args?: Value; select?: T[]; cache?: number /* 秒，默认 300 */ };
type Action = { label?: T; if?: Cond; confirm?: T; call?: Load; set?: Record<string, Value>;
                message?: T; back?: boolean | number; open?: T; params?: Value;
                view?: Path; url?: T; title?: T };
type Common = { title?: T; load?: Load; empty?: T; actions?: Action[] /* 最多 3 个按钮 */;
                requires?: (Action & { if: Cond; text: T })[] };
type Screen =
  | Common & { kind?: "menu"; summary?: (Action & { label: T; value: T })[];
               items: (Action & { label: T; subtitle?: T; value?: T; checked?: Cond })[] }
  | Common & { kind: "list"; items?: Path; lookup?: Path; filter?: Cond; tap?: Action;
               row?: { title?: T; subtitle?: T; value?: T; badge?: T; checked?: Cond };
               tabs?: { label: T; params?: Value }[];
               tabsFrom?: { items: Path; label?: T; params?: Value };
               page?: { start?: number; size?: number; more?: Cond } }
  | Common & { kind: "detail"; fields?: Field[]; text?: T;
               sections?: { title?: T; if?: Cond; fields?: Field[]; items?: Path;
                            row?: object; tap?: Action; text?: T }[] }
  | Common & { kind: "form"; description?: T; submit: Action; submitLabel?: T;
               fields: { key: string; label?: T; hint?: T; placeholder?: T; if?: Cond;
                         type?: "text" | "number" | "stepper" | "bool" | "choice";
                         required?: boolean; default?: T; secret?: boolean;
                         min?: number; max?: number; step?: number;
                         options?: ({ label: T; value: string } | string)[];
                         optionsFrom?: { load: Load; items?: Path; label?: T; value?: T } }[] }
  | Common & { kind: "text"; text?: T }
  | Common & { kind: "json"; path?: Path };
type Field = { label: T; value: T; if?: Cond };
```

模板要点（完整说明见平台文档）：

- `{{表达式}}`：`路径 ?? 路径 ?? '默认文字' | 过滤器:参数 | 过滤器`，取第一个不为空的。
- 命名空间：`params`（上一屏 `open` 传来的）、`state`（应用状态 `state.json`，没有时用 `ui.json` 的 `state`）、
  `input`（表单输入）、`item`（当前行）、`result`（本屏工具结果，或动作调用的结果）、`app`（`id`、`name`）；
  另有 `index`、`key`、`page`。
- 路径里数字是数组下标；`**.name` 找任意深度第一个 `name`；`*auto` 找第一个数组。
  结果字段不确定时多写几个候选：`{{item.storeName ?? item.name}}`。
- `items`、`lookup` 等路径不写命名空间时相对于 `result`，也可以带模板：`data.categories.{{params.ci}}.meals`。
- 过滤器：`minutes`（秒 → “N 分钟”）`km`（米 → “800 米 / 1.2 公里”）（这两个需要 build 193+）
  `default:x yuan fen money num int bool date datetime time trunc:N map:表名 len strip json parse
  prefix:x suffix:x first join`。`yuan` 把元格式化成「¥12.5」，`fen` 先除以 100；`money` 整数按分、小数和字符串按元。
- 工具参数里，只含一个 `{{…}}` 的字符串保留数值/对象类型，值为空时整个参数不发送；
  `{"if": "条件", "then": …, "else": …}` 选择分支。工具 `inputSchema` 里没有的参数会被丢掉，
  不确定参数名时可以同时写几个候选（`code`、`mealCode`）。
- 条件：`state.x`、`!state.x`、`state.mode == delivery`、`state.mode != pickup`。
- **BoBo 内置工具**：`load.tool` / `call.tool` 写成 `bobo.places_list`（用户在 BoBo 网站「我的地址」保存的家、公司、学校等地点）
  或 `bobo.weather_get`（常用城市的天气）时，固件原样发送、不加应用前缀（build 193 起）。只有这两个只读工具，其余 `bobo.` 工具云端拒绝。
  `bobo.places_list` 的结果：`places[]` 每项有 `id`、`label`、`kind`（home / work / school / other）、`address`、`city`、
  `lat`、`lng`（GCJ-02，高德、瑞幸直接用）、`location`（高德格式“经度,纬度”），另有 `home` / `work`（那种地点，没有时为 `null`）。
  需要位置的应用（门店、路线、周边）先列出它，再保留城市列表或手输经纬度作为后备。例子：`apps/luckin/ui.json` 的
  `location` 屏，`apps/amap/ui.json` 的首页（`result.home.location`）、`routeFrom` → `routeTo` → `transit`。

设计建议：

- **改东西的工具（领券、下单、取消）一定写 `confirm`**；花钱、扣积分的工具不要放进 `ui.json`，
  也不要放进 `mcp.json` 的 `include`。
- 数据大的工具用 `select` 只取需要的分支（服务器端裁剪，保留原来的层级）；结果超过 64 KB 会被截断。
- 键盘不能输入中文：需要中文的参数用 `choice` 给出选项（城市、分类）。
- 先用 `APPS:CALLRAW:<工具> <参数>` 看真实返回，再写路径；写完用 `APPS:UI:<id>` 检查，
  再在两种屏幕上截图看一遍。

## 9. 平台还缺的能力

不要为了一个应用去改固件或 SDK（固件仓库的 `src/`、`lib/`，SDK 的 `include/`、`build.py`、`pack.py`，服务器）。
需要新能力时写进应用的 `NEEDS.md`：要什么、精确的 C 签名或格式、为什么、暂时怎么绕过。

**API 5 已实现**（app.json 写 `"api": 5`，签名见 `include/bobo_app.h`）：

- `bobo_time()` / `bobo_tz_offset()`：日历时间；时钟从未同步过时 `bobo_time()` 返回 0。本地日期 = `(bobo_time() + bobo_tz_offset()) / 86400`。
- `bobo_text_advance()`：排版用的字宽（画完这段后笔的位置）。`bobo_text_width()` 量的是墨迹框，单个空格是 0，逐段相加会偏短，自己折行时要用 `bobo_text_advance()`。
- `bobo_file_rename()`：改名并替换已有的目标文件。FAT 上分两步，万一中途掉电，`from` 还在。
- 应用数据：应用目录下 `user/` 里的文件在更新、重装（侧载或商店）后保留，和 state.json 一样；`bobo_file_write` 会自动建文件夹；安装包里不要带 `user/`。

下面这些**已计划、尚未实现**，签名先定下来，可以照着设计，但在固件支持前设备上会加载失败：

```c
/* 硬件随机数已在 API 2 实现为 bobo_random_bytes()，不是 bobo_random()。 */

/* 文件 */
int32_t bobo_file_size(const char *name);                                         /* 不存在为 -1 */
int bobo_file_read_at(const char *name, uint32_t offset, void *buf, size_t size); /* 读到的字节数，或 -1 */
bool bobo_file_append(const char *name, const void *data, size_t size);
bool bobo_file_remove(const char *name);
bool bobo_dir_make(const char *name);
int bobo_dir_list(const char *dir, char *out, size_t out_size);  /* 每行一个名字，目录以 / 结尾；返回条目数或 -1 */

/* 网络：响应体直接流式写进应用文件，不占大缓冲；返回 HTTP 状态或 -1 */
int bobo_http_download(const char *url, const bobo_header_t *headers, size_t header_count,
                       const char *file_name, size_t max_bytes);
```

- libc 补充：`memchr strncat strcasecmp strncasecmp strspn strcspn sscanf`，ctype（`isalpha isdigit isalnum isspace
  isupper islower ispunct tolower toupper`），math（`floor ceil round fabs sqrt pow exp log log10 sin cos tan atan2 fmod`
  及其 `f` 版本）。

## 10. 第三方代码和数据

- 只引入 MIT / BSD / zlib / Apache-2.0 / 公共领域的 C 代码（例如 jsmn 解析 JSON、nayuki qrcodegen 生成二维码），
  放在 `src/third_party/<库名>/`，保留其 LICENSE，并在 README 里列出。
- 数据集必须写明来源、版本、许可和下载地址；需要署名的（如 CC BY）在应用「关于」页署名。
- 不要破解或绕过别人软件的加密、加固和数据保护；不要把别人的商业数据、图标、插画直接拷进应用。
- 密钥、token、账号、真实用户数据不进源码、不进 git、不写日志。测试用的 token 由用户在设备上输入。

## 11. 完成标准

- [ ] `bobo check` 对 s3 和 s31 都通过，编译无警告。
- [ ] 在真机上 `bobo push --run` 安装、打开、走完主要流程，`bobo stop` 显示 `clean` 且 `stack_left` > 2000，
      两种屏幕都截图检查过。
- [ ] 断网、未登录、接口出错、空数据时都有提示，不卡死；长按返回能退出。
- [ ] 有 `mcp.json` 的：`MCP:TOOLS` 能看到，`MCP:CALL` 调通。
- [ ] README 写清功能、数据来源与许可、测试步骤、已知限制；`NEEDS.md` 列出需要平台补的能力。
