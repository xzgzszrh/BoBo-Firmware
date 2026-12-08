"""Chinese text of docs/reference/api.md (read by gen_api_docs.py; not a source of truth).

What exists, its signature and its API level come from include/bobo_app.h and host_symbols.json only.
This file adds the Chinese wording: groups, descriptions, parameter meanings, notes and examples.
gen_api_docs.py checks it against the header (unknown functions, parameter names, bobo_*/BOBO_* names
in examples), so it cannot invent API. Wording that is not in the header's comments (inferred from the
names or the firmware's implementation) carries "（推断）"; better: add the fact to bobo_app.h's comments.

Examples are C fragments compiled as the body of `int example(void)` (or as a whole file when
'example_scope' is 'file') after <stdio.h>, <stdlib.h>, <string.h> and bobo_app.h:
python app-sdk/tools/gen_api_docs.py --check --cc <gcc> compiles them all.
"""

TITLE = '原生应用（ELF）API 参考'

INFER = '（推断）'

# Overview text. {api} {total} {n_bobo} {n_libc} {n_gcc} are filled in by gen_api_docs.py.
INTRO = [
    '本页由 `app-sdk/tools/gen_api_docs.py` 根据 [`include/bobo_app.h`](../../include/bobo_app.h)（声明、注释、分节）'
    '和 [`host_symbols.json`](../../host_symbols.json)（固件实际导出的符号与等级）生成，不要手改；改了头文件或导出表后重新运行'
    '这个脚本，`--check` 会核对两者是否一致。',
    '固件 API 等级 {api}：ELF 应用一共只能调用 {total} 个符号，即 {n_bobo} 个 `bobo_*` 宿主函数、{n_libc} 个 libc 函数和 '
    '{n_gcc} 个编译器辅助函数；其他符号链接时报 `undefined reference`。坐标是竖屏逻辑像素，原点在左上角。',
    '每个函数的代码块是头文件里的原文（英文注释 + 声明），下面是中文说明。标有「（推断）」的内容不在头文件注释里，'
    '是根据命名或固件实现推断的，以实际行为为准。',
    '相关文档：[应用规范](../spec.md)（§5 API 等级、§6 能力与权限、§7 资源限制、§8 界面规范、§9 生命周期）、'
    '[ELF 应用做法](../recipes/elf-app.md)、[`app.json` 字段](app-json.md)、示例 [`examples/notes`](../../examples/notes/src/main.c) '
    '与 [`examples/devtest`](../../examples/devtest/src/main.c)。',
]

LEVELS_INTRO = ('每个等级新增的符号如下。首个固件构建号取自 [应用规范](../spec.md) §5.1，那里没有记录的写「—」。'
                '编译器辅助函数和 libc 只列个数，名单见文末两节。')

COMPAT_TITLE = '兼容规则'
COMPAT = [
    '`app.json` 的 `"api"` 必须不小于应用导入的所有符号中最高的 API 等级（见上表和每个函数的「API 等级」）；'
    '`build.py` 会算出这个数字，商店检查不符时报 `api_mismatch`。',
    '`"api"` 应该等于这个最高等级，不要写得更高：固件 API 等级低于 `"api"` 的设备，商店里不显示、也不安装这个应用。',
    '设备拒绝 `"api"` 高于自身等级的应用：注册表跳过它，本地导入报「需要 API N」，`bobo push` 报 `needs_api`。',
    '商店只接受不高于已发布固件最高等级的 `"api"`（`api_too_new`）。SDK 可能比已发布固件新一级：用到新等级的应用要等'
    '对应固件发布后才能上架，在这之前可以本地导入到装了新固件的设备上测试。',
    '不调用新等级的函数时，可以在运行时用 `bobo_capabilities()`（API 2）判断可选能力。',
    '固件只增不减：符号一旦在某个等级导出，以后不会删除，也不改签名与语义；新功能只以新函数、新等级的形式出现。',
]
COMPAT_SOURCE = '以上摘自 [应用规范](../spec.md) §5.2、§5.3，以规范为准。'

CONST_TITLE = '常量、枚举与结构体'
CONST_INTRO = ('头文件里的枚举、宏和结构体。「API」列是常量所在头文件分节（或它的注释）标明的等级；常量本身在编译时展开，'
               '不占导出符号，但它所配合的函数需要相应的 `"api"`。')

LIBC_TITLE = 'libc 子集'
LIBC_INTRO = ('固件导出的 C 标准库函数，用通常的头文件声明（`<string.h>`、`<stdio.h>`、`<stdlib.h>`），语义同标准 C。'
              '没有 `printf`（日志用 `bobo_log`）、没有文件 I/O（用 `bobo_file_*` / `bobo_sd_*`）、没有数学库'
              '（`sqrt`、`sin`、`pow`、`floor` 需要自己写，或在 `NEEDS.md` 里申请）。')
LIBGCC_TITLE = '编译器辅助函数'
LIBGCC_INTRO = ('编译器把 `double` 运算、浮点与整数转换、64 位整数除法/取模/移位和位计数编译成对这些 libgcc 函数的调用，'
                '应用代码不直接调用它们。固件从 API 6 起导出它们：直接写普通的 C 运算即可，但只要编译结果用到其中任何一个，'
                '`app.json` 就要写 `"api": 6`（或更高），`build.py` 会报告哪个符号需要哪一级。')

OTHER_GROUP = {
    'name': '其他',
    'brief': '尚未归入功能分组的函数',
    'intro': '下列函数在 `gen_api_docs.py` 的分组表（`api_docs_zh.py` 的 `GROUPS`）里还没有归属，说明直接取自头文件注释。',
}

NO_ZH = '尚无中文说明，以上面代码块里的头文件注释为准。'
NO_EXAMPLE = '暂无示例。'

# Parameter meanings used only for functions without an entry in FUNCS (always shown with（推断）).
GENERIC_PARAMS = {
    'x': '横坐标（像素）', 'y': '纵坐标（像素）', 'w': '宽度（像素）', 'h': '高度（像素）',
    'black': '`true` 画黑色，`false` 画白色', 'font': '字体，`BOBO_FONT_*`', 'utf8': 'UTF-8 文字',
    'bold': '是否粗体', 'out_size': '`out` 的字节数',
}

# ---------------------------------------------------------------------------------------------
# Groups, in page order. A function belongs to the first group that lists it in 'funcs' or whose
# 'prefixes' match its name; the rest go to OTHER_GROUP (gen_api_docs.py --check warns).

GROUPS = [
    {
        'name': '生命周期与事件',
        'brief': '入口 `app_main`、事件循环、保持唤醒',
        'intro': [
            'ELF 应用的入口是 `int app_main(int argc, char* argv[])`：`argv[0]` 是应用 ID，`argv[1]` 是应用目录。'
            '用户打开应用时固件把它载入 PSRAM，在应用自己的任务（栈 12 KB）里运行 `app_main`，应用在此期间占有屏幕；'
            '从 `app_main` 返回即关闭应用。',
            '主循环是「`bobo_wait_event` → 画 → `bobo_refresh`」。收到 `BOBO_EV_EXIT` 后要在 3 秒内返回，否则系统强制停止；'
            '不等待事件连续占用 CPU 超过约 1 秒会触发看门狗重启（[应用规范](../spec.md) §7、§9）。每次打开都是冷启动，'
            '需要恢复的位置和选择存进 `bobo_state_set` 或 `user/` 文件。',
        ],
        'example_scope': 'file',
        'example': r'''static void draw(int mode) {
  bobo_clear();
  const int top = bobo_draw_header("便签") + 16;
  bobo_draw_text(BOBO_FONT_BODY, 24, top, "点一下开始写。", true, false);
  bobo_refresh(mode);
}

int app_main(int argc, char* argv[]) {      /* argv[0] = 应用 ID，argv[1] = 应用目录 */
  (void)argc;
  bobo_log("started in %s", argv[1]);
  draw(BOBO_REFRESH_HALF);                  /* 第一屏用 HALF */
  for (;;) {
    bobo_event_t ev;
    if (!bobo_wait_event(&ev, 60000)) continue;                     /* 超时：可做定时任务 */
    if (ev.type == BOBO_EV_EXIT) return 0;                          /* 3 秒内返回 */
    if (ev.type == BOBO_EV_BUTTON && ev.button == BOBO_BTN_BACK) return 0;
    if (ev.type == BOBO_EV_REDRAW) draw(BOBO_REFRESH_HALF);
    if (ev.type == BOBO_EV_TAP) draw(BOBO_REFRESH_FAST);            /* 命中测试 → 改状态 → 重画 */
  }
}''',
        'funcs': ['bobo_wait_event', 'bobo_keep_awake'],
        'prefixes': [],
    },
    {
        'name': '绘制与刷新',
        'brief': '屏幕尺寸、图形、页头、刷新',
        'intro': [
            '绘制先写进帧缓冲，调用 `bobo_refresh` 才显示到墨水屏。从第一个绘制调用到 `bobo_refresh` 之间应用独占显示：'
            '这段要短，网络和文件操作放在帧外。',
            '只有黑白两色：`black` 为 `true` 画黑（墨），`false` 画白（纸）。`x, y, w, h` 是框的左上角与宽高。'
            '两种机型的屏幕尺寸不同，一律用 `bobo_screen_width()` / `bobo_screen_height()` 读取，不要写死；'
            '刷新方式与页头规则见 [应用规范](../spec.md) §8。',
        ],
        'funcs': ['bobo_screen_width', 'bobo_screen_height', 'bobo_clear', 'bobo_fill_rect', 'bobo_draw_rect',
                  'bobo_fill_round_rect', 'bobo_draw_round_rect', 'bobo_draw_line', 'bobo_draw_bitmap',
                  'bobo_draw_header', 'bobo_draw_status_bar', 'bobo_refresh'],
        'prefixes': [],
    },
    {
        'name': '文字与字体',
        'brief': '量宽、行高、画文字',
        'intro': [
            '字体有三档：`BOBO_FONT_SMALL`、`BOBO_FONT_BODY`、`BOBO_FONT_TITLE`，`bold` 选粗体；文字一律 UTF-8。'
            '系统字体包含 Latin-1、常用汉字与界面符号，没有 IPA 和 emoji，生僻字可能缺字形（[应用规范](../spec.md) §8）。',
            '`bobo_draw_text` 只画一行、不自动换行；换行的写法见 [`examples/notes`](../../examples/notes/src/main.c) 的 '
            '`draw_wrapped`。',
        ],
        'funcs': ['bobo_text_width', 'bobo_text_advance', 'bobo_line_height', 'bobo_draw_text'],
        'prefixes': [],
    },
    {
        'name': '图片',
        'brief': 'JPEG/PNG/BMP 解码、抖动、转存（API 4）',
        'intro': [
            '解码 JPEG（基线；渐进式会降低细节）、PNG 和 BMP，用固件画书封面的同一套转换器抖动成黑白（Atkinson），'
            '或用 `BOBO_IMAGE_GRAY` 显示 4 级灰。`path` 可以是 TF 卡路径（如 `/Music/cover.jpg`，规则同 `bobo_sd_open`），'
            '也可以是应用目录里的文件（如 `art/a.bmp`）。',
            '解码大 JPEG 要 0.1–1 秒：先在帧外用 `bobo_image_save` 转一次，以后画保存下来的 BMP（快速拷贝）。'
            '需要 API 4；运行时可查 `bobo_capabilities() & BOBO_CAP_IMAGE`。',
        ],
        'funcs': [],
        'prefixes': ['bobo_image_'],
    },
    {
        'name': '输入与按键',
        'brief': '屏幕键盘；按键约定',
        'intro': [
            '按键、点按、滑动都以事件形式由 `bobo_wait_event` 送达（见「事件类型」与 `bobo_event_t`），这里是需要应用主动调用的输入功能。',
            '按键约定（[应用规范](../spec.md) §8）：`BOBO_BTN_BACK` 返回上一页，在第一页时退出；长按返回由系统处理。'
            '`BOBO_BTN_CONFIRM` 可能永远不会到达（触摸机型上它打开 AI 助手），不能作为唯一入口；所有功能都必须能只用触摸完成。',
        ],
        'funcs': ['bobo_keyboard'],
        'prefixes': ['bobo_buttons_'],
    },
    {
        'name': '阅读引擎、阅读统计与首页书籍',
        'brief': '保存引擎位置、记录阅读时长、维护首页最近阅读（API 8）',
        'intro': [
            '这些函数只在应用任务里调用。应用在 `app.json` 的 `permissions` 中按需声明 `reader.engine`、`reading.stats`、'
            '`home.books`。权限可被用户关闭：检查每次调用的返回值；记录时长或写首页失败时，仍应允许用户读书。',
            '系统带书启动阅读引擎时 `argc == 4`，`argv[2]` 是书的 TF 卡路径，`argv[3]` 是上次保存的位置（没有时为空串）。'
            '从本应用放上首页的条目启动时也是四个参数，但 `argv[2]` 为空串，`argv[3]` 是条目的 ref。'
            '读取这两个参数前先判断 `argc`。引擎声明、权限和完整例子见 [API 8 说明](../API8.md)。',
        ],
        'funcs': [],
        'prefixes': ['bobo_book_', 'bobo_reading_', 'bobo_home_book_'],
    },
    {
        'name': '存储与文件',
        'brief': '状态库、应用目录文件',
        'intro': [
            '应用自己的存储有两种：状态库 `bobo_state_*`（小键值；`mcp.json` 模板用 `{{state.key}}` 读取，登录页把令牌存在这里，'
            '应用不运行时 AI 工具也能用）和应用目录里的文件 `bobo_file_*`。',
            '文件名相对应用目录，只能用 `[A-Za-z0-9._-/]`，最长 96 字节，不能含 `..`，也不能是 `app.json`、`mcp.json`、'
            '`app.elf`、`state.json`。`user/` 下的文件和状态库在应用更新、重装（推送、侧载、商店）后保留；安装包里不要带 `user/`。'
            '随包分发的只读数据见 [data-files 配方](../recipes/data-files.md)，TF 卡上的文件见「TF 卡（只读）」。',
        ],
        'funcs': ['bobo_state_get', 'bobo_state_set', 'bobo_file_read', 'bobo_file_write', 'bobo_file_rename'],
        'prefixes': ['bobo_state_', 'bobo_file_'],
    },
    {
        'name': 'TF 卡（只读）',
        'brief': '读卡上的文件与目录（API 4）',
        'intro': [
            '路径是卡上的绝对 UTF-8 路径（如 `/Music/a.mp3`），最长 255 字节，不能有 `.`、`..` 段和反斜杠；'
            '`/.bobo`（系统与应用数据）不可访问，根目录列表里也看不到。这里没有写操作：写文件只能写自己的应用目录（`bobo_file_write`）。',
            '同时最多打开 8 个文件、4 个目录，应用退出时仍打开的由宿主关闭。需要 API 4；运行时可查 '
            '`bobo_capabilities() & BOBO_CAP_SD_READ`。更多见 [sd-files 配方](../recipes/sd-files.md)。',
        ],
        'funcs': [],
        'prefixes': ['bobo_sd_'],
    },
    {
        'name': '网络与云工具',
        'brief': 'Wi-Fi、HTTPS、本应用的云端工具（API 3）',
        'intro': [
            '`bobo_http` 直接访问 HTTPS 接口；`bobo_cloud_call_*`（API 3）调用本应用 `mcp.json` 里的工具，工具在 BoBo 云端执行，'
            '使用用户在 BoBo 网站上填写的设置与授权。网络调用都放在绘制帧之外。',
            '用到网络要在 `app.json` 的 `permissions` 里写明访问的域名与用途（[应用规范](../spec.md) §6）；'
            '云端工具的写法见 [cloud-tools 配方](../recipes/cloud-tools.md)。',
        ],
        'funcs': ['bobo_wifi_connected', 'bobo_http', 'bobo_mcp_refresh'],
        'prefixes': ['bobo_cloud_call_'],
    },
    {
        'name': '登录授权（本地 OAuth 收件箱）',
        'brief': '在局域网里接收 OAuth 回调（API 2）',
        'intro': [
            '应用打开一个十分钟有效、归它所有的收件箱，地址是 `http://homeassistant.local:8123`；用户在同一 Wi-Fi 下的手机上授权后，'
            '回跳请求里的授权码直接送到设备。需要已连接的 STA Wi-Fi；调用都在应用任务里、绘制帧之外。',
            '需要 API 2；运行时可查 `bobo_capabilities() & BOBO_CAP_AUTH_INBOX`。实际用法见 `apps/mijia`。',
        ],
        'funcs': [],
        'prefixes': ['bobo_auth_inbox_'],
    },
    {
        'name': '音频',
        'brief': 'PCM 输出、暂停、音量、路由（API 4）',
        'intro': [
            '输出交错的 16 位 PCM，采样率 8–192 kHz、1–8 声道；宿主混成单声道并重采样到扬声器的采样率（Metalio 机型为 16 kHz；'
            '蓝牙耳机可能是别的采样率，宿主自动跟随）。写入的音频先进宿主缓冲（44.1 kHz 时约 5 秒），由宿主任务播放：'
            '只要应用及时把缓冲补满（`bobo_audio_space`），绘制、刷新屏幕和读文件都不会打断声音。',
            '只在前台：关闭应用就关闭音频。别的程序要用扬声器（AI 语音对话、胶囊录音）时，宿主暂停并保留位置，发来 `BOBO_EV_AUDIO`'
            '（`button` 为 `BOBO_AUDIO_EV_INTERRUPTED`），扬声器空出来后再发 `BOBO_AUDIO_EV_AVAILABLE`，'
            '调用 `bobo_audio_pause(false)` 继续。所有调用都在应用任务里。',
            '需要 API 4；主板没有扬声器时 `bobo_capabilities()` 不含 `BOBO_CAP_AUDIO`。完整例子：`apps/music`，'
            '另见 [audio 配方](../recipes/audio.md)。',
        ],
        'funcs': [],
        'prefixes': ['bobo_audio_'],
    },
    {
        'name': '时间',
        'brief': '计时、延时、日历时间与时区',
        'intro': [
            '`bobo_millis` 是开机以来的毫秒数，用来计时；`bobo_time`（API 5）是日历时间（UTC Unix 秒），'
            '加上 `bobo_tz_offset` 得到本地时间。对 `int64_t` 做除法或取模会用到 API 6 的编译器辅助函数；'
            '只想要求 API 5 时，先转成 32 位再算。',
        ],
        'funcs': ['bobo_millis', 'bobo_delay', 'bobo_time', 'bobo_tz_offset'],
        'prefixes': [],
    },
    {
        'name': '系统信息与工具',
        'brief': '能力查询、电量、语言、随机数、日志',
        'intro': [
            '运行时查询固件与主板提供的能力、电量和界面语言，取随机数，写日志。',
        ],
        'funcs': ['bobo_capabilities', 'bobo_has_capability', 'bobo_battery_percent', 'bobo_locale',
                  'bobo_random_bytes', 'bobo_random_seed', 'bobo_log'],
        'prefixes': [],
    },
]

# ---------------------------------------------------------------------------------------------
# Functions. params: header parameter name -> meaning (must match the declaration exactly).
# returns: omitted for void. notes: capability, limits, pitfalls. example: C fragment.

FUNCS = {
    # -- 生命周期与事件
    'bobo_wait_event': {
        'summary': '等待下一个事件，最多等 `timeout_ms` 毫秒；`timeout_ms` 为 0 时只查看队列、不等待。事件写进 `*ev`：'
                   '`type` 是 `BOBO_EV_*`，其余字段按事件类型填写（见「事件类型」）。',
        'params': {'ev': '接收事件', 'timeout_ms': '最长等待的毫秒数；0 = 不等待（轮询）'},
        'returns': '`true` 收到了事件；`false` 超时，此时 `*ev` 不被改写' + INFER + '。',
        'notes': [
            '事件队列最多 16 个，多出的丢弃。',
            '长任务（下载、解析、扫描目录）里每 100–200 ms 调用一次 `bobo_wait_event(&ev, 0)`，看到 `BOBO_EV_EXIT` 就收尾'
            '（[应用规范](../spec.md) §7）。',
        ],
        'example': r'''bobo_event_t ev;
if (bobo_wait_event(&ev, 0) && ev.type == BOBO_EV_EXIT) return 0;   /* 长任务中途检查退出 */''',
    },
    'bobo_keep_awake': {
        'summary': '打开时阻止自动休眠（以及 CPU 的空闲降频），例如播放期间。应用退出时自动解除。',
        'params': {'on': '`true` 保持唤醒；`false` 恢复自动休眠'},
        'notes': [
            '运行时可查 `bobo_capabilities() & BOBO_CAP_KEEP_AWAKE`。',
            '只在播放等确实需要时使用，并在 `permissions` 里说明（[应用规范](../spec.md) §6）。保持唤醒时设备不会因自动休眠而'
            '发来 `BOBO_EV_EXIT`（§9）。',
        ],
        'example': r'''if (bobo_audio_open(44100, 2) == BOBO_AUDIO_OK) bobo_keep_awake(true);   /* 播放时不自动休眠 */''',
    },

    # -- 绘制与刷新
    'bobo_screen_width': {
        'summary': '屏幕宽度（竖屏逻辑像素）。',
        'params': {},
        'returns': '宽度，像素。',
        'notes': ['两种机型：3.97 寸 480×800、4.7 寸 Plus 684×1216；间距按 `px(n) = width > 600 ? n * 5 / 4 : n` 缩放'
                  '（[应用规范](../spec.md) §8）。'],
        'example': r'''const int w = bobo_screen_width();
const int side = w > 600 ? 24 * 5 / 4 : 24;            /* px(24) */
bobo_fill_rect(side, 200, w - 2 * side, 1, true);     /* 左右留边的分隔线 */''',
    },
    'bobo_screen_height': {
        'summary': '屏幕高度（竖屏逻辑像素）。',
        'params': {},
        'returns': '高度，像素。',
        'example': r'''const char* hint = "返回键退出";
bobo_draw_text(BOBO_FONT_SMALL, 24, bobo_screen_height() - 56, hint, true, false);   /* 底部提示 */''',
    },
    'bobo_clear': {
        'summary': '把整个帧缓冲涂白，通常是一帧的第一个调用。只改帧缓冲，`bobo_refresh` 之后才显示。',
        'params': {},
        'example': r'''bobo_clear();
const int top = bobo_draw_header("便签");
bobo_draw_text(BOBO_FONT_BODY, 24, top + 16, "还没有内容", true, false);
bobo_refresh(BOBO_REFRESH_FAST);''',
    },
    'bobo_fill_rect': {
        'summary': '填充矩形。',
        'params': {'x': '左上角 x', 'y': '左上角 y', 'w': '宽（像素）', 'h': '高（像素）',
                   'black': '`true` 黑色；`false` 白色（可用来擦除一块区域）'},
        'example': r'''bobo_fill_rect(24, 200, bobo_screen_width() - 48, 1, true);   /* 1 像素高的分隔线 */''',
    },
    'bobo_draw_rect': {
        'summary': '画矩形边框。边框宽 `line_width` 像素，全部画在框内（从边缘向里）。',
        'params': {'x': '左上角 x', 'y': '左上角 y', 'w': '宽（像素）', 'h': '高（像素）',
                   'line_width': '边框粗细（像素）', 'black': '`true` 黑色；`false` 白色'},
        'example': r'''bobo_draw_rect(24, 120, 200, 80, 2, true);''',
    },
    'bobo_fill_round_rect': {
        'summary': '填充圆角矩形。`radius` 取 `h / 2` 得到胶囊形；正方形框取 `w / 2` 得到圆。',
        'params': {'x': '左上角 x', 'y': '左上角 y', 'w': '宽（像素）', 'h': '高（像素）',
                   'radius': '圆角半径（像素）', 'black': '`true` 黑色；`false` 白色'},
        'example': r'''const int x = 24, y = 120, w = 160, h = 48;
bobo_fill_round_rect(x, y, w, h, h / 2, true);                       /* 黑色胶囊按钮 */
bobo_draw_text(BOBO_FONT_BODY, x + 24, y + 12, "开始", false, false);  /* 白字 */''',
    },
    'bobo_draw_round_rect': {
        'summary': '画圆角矩形边框，边框画在框内（同 `bobo_draw_rect`）。',
        'params': {'x': '左上角 x', 'y': '左上角 y', 'w': '宽（像素）', 'h': '高（像素）',
                   'line_width': '边框粗细（像素）', 'radius': '圆角半径（像素）',
                   'black': '`true` 黑色；`false` 白色'},
        'notes': ['注意参数顺序：`line_width` 在 `radius` 前面。'],
        'example': r'''/* examples/devtest 的按钮：2 像素边框、10 像素圆角 */
bobo_draw_round_rect(24, 152, bobo_screen_width() - 48, 56, 2, 10, true);''',
    },
    'bobo_draw_line': {
        'summary': '从 (x1, y1) 到 (x2, y2) 画直线，两个端点都画。`line_width` 每多 1 像素，就把这条线向下平移 1 像素再画一遍，'
                   '所以粗线向下加厚。',
        'params': {'x1': '起点 x', 'y1': '起点 y', 'x2': '终点 x', 'y2': '终点 y',
                   'line_width': '粗细（像素）', 'black': '`true` 黑色；`false` 白色'},
        'example': r'''const int x = 40, y = 300, s = 24;   /* 画一个对勾 */
bobo_draw_line(x, y + s / 2, x + s * 2 / 5, y + s * 9 / 10, 3, true);
bobo_draw_line(x + s * 2 / 5, y + s * 9 / 10, x + s, y + s / 10, 3, true);''',
    },
    'bobo_draw_bitmap': {
        'summary': '画 1 位位图：每像素 1 位，每行从最高位开始，每行 `(w + 7) / 8` 字节。位为 0 的像素是「墨」，'
                   '画成 `black` 指定的颜色；位为 1 的像素不画，保持原样' + INFER + '。',
        'params': {'bits': '位图数据，`h` 行', 'w': '位图宽（像素）', 'h': '位图高（像素）',
                   'x': '左上角 x', 'y': '左上角 y', 'black': '墨的颜色：`true` 黑色；`false` 白色'},
        'notes': ['注意参数顺序：先宽高，后坐标。'],
        'example': r'''/* 8×8 的空心方块：0 位是墨 */
static const uint8_t kBox[8] = {0x00, 0x7E, 0x7E, 0x7E, 0x7E, 0x7E, 0x7E, 0x00};
bobo_draw_bitmap(kBox, 8, 8, 100, 100, true);''',
    },
    'bobo_draw_header': {
        'summary': '画系统页头：状态栏、标题，触摸机型上还有返回箭头。返回页头下方内容开始的 y。',
        'params': {'title': '标题（UTF-8）；NULL 当作空串' + INFER},
        'returns': '页头下方内容区开始的 y。',
        'notes': ['页头或 `bobo_draw_status_bar` 二选一；不要遮挡状态栏（点它会打开控制中心，[应用规范](../spec.md) §8）。'],
        'example': r'''bobo_clear();
const int top = bobo_draw_header("便签") + 16;
bobo_draw_text(BOBO_FONT_BODY, 24, top, "还没有内容，点一下开始写。", true, false);
bobo_refresh(BOBO_REFRESH_HALF);''',
    },
    'bobo_draw_status_bar': {
        'summary': '只画系统状态栏（时钟、电量、Wi-Fi），给自己排标题的界面用；返回状态栏下方的 y。点按这个 y 以上的区域会打开控制中心。',
        'params': {},
        'returns': '状态栏下方的 y。',
        'notes': ['运行时可查 `bobo_capabilities() & BOBO_CAP_KEEP_AWAKE`（同一位同时表示 `bobo_keep_awake`）。'],
        'example': r'''bobo_clear();
const int y = bobo_draw_status_bar();
bobo_draw_text(BOBO_FONT_TITLE, 24, y + 8, "正在播放", true, true);
bobo_refresh(BOBO_REFRESH_FAST);''',
    },
    'bobo_refresh': {
        'summary': '结束这一帧并显示到屏幕。点按反馈和翻页用 `BOBO_REFRESH_FAST`；第一屏和 `BOBO_EV_REDRAW` 之后用 '
                   '`BOBO_REFRESH_HALF`；`BOBO_REFRESH_FULL` 留给系统（系统自己清残影）。',
        'params': {'mode': '刷新方式，`BOBO_REFRESH_*`'},
        'notes': [
            '调用之后应用不再占着显示，网络、文件操作放在这之后。',
            '不要做动画或每秒刷新；进度类界面最多每 1–2 秒刷新一次（[应用规范](../spec.md) §8）。',
        ],
        'example': r'''bobo_clear();
bobo_draw_header("设置");
bobo_refresh(BOBO_REFRESH_HALF);   /* 第一屏、BOBO_EV_REDRAW 之后用 HALF */''',
    },

    # -- 文字与字体
    'bobo_text_width': {
        'summary': '量一段文字的墨迹宽度：从第一个字形的左边缘到最后一个字形的右边缘，所以单独一个空格宽 0。'
                   '一段一段地排版时用 `bobo_text_advance`（API 5）。',
        'params': {'font': '字体，`BOBO_FONT_*`', 'utf8': '文字（UTF-8）；NULL 时返回 0' + INFER, 'bold': '是否粗体'},
        'returns': '宽度，像素。',
        'example': r'''const char* hint = "点击或确认键编辑";
const int x = (bobo_screen_width() - bobo_text_width(BOBO_FONT_SMALL, hint, false)) / 2;   /* 水平居中 */
bobo_draw_text(BOBO_FONT_SMALL, x, bobo_screen_height() - 56, hint, true, false);''',
    },
    'bobo_text_advance': {
        'summary': '画完 `utf8` 之后下一个字符的起点（笔的前进量）。与 `bobo_text_width` 不同，各段的前进量相加等于整段的前进量，'
                   '适合一段一段地排版（如一行里混排粗体）。',
        'params': {'font': '字体，`BOBO_FONT_*`', 'utf8': '文字（UTF-8）；NULL 时返回 0' + INFER, 'bold': '是否粗体'},
        'returns': '前进量，像素。',
        'example': r'''int x = 24;
const int y = 200;
bobo_draw_text(BOBO_FONT_BODY, x, y, "温度 ", true, false);
x += bobo_text_advance(BOBO_FONT_BODY, "温度 ", false);   /* 空格也算宽度 */
bobo_draw_text(BOBO_FONT_BODY, x, y, "23°C", true, true);''',
    },
    'bobo_line_height': {
        'summary': '字体的行高（像素）。',
        'params': {'font': '字体，`BOBO_FONT_*`'},
        'returns': '行高，像素。',
        'example': r'''const int line_h = bobo_line_height(BOBO_FONT_BODY) + 6;   /* examples/notes 的行距 */
bobo_draw_text(BOBO_FONT_BODY, 24, 120, "第一行", true, false);
bobo_draw_text(BOBO_FONT_BODY, 24, 120 + line_h, "第二行", true, false);''',
    },
    'bobo_draw_text': {
        'summary': '在 (x, y) 画一行文字，`y` 是这一行的顶部。不自动换行。',
        'params': {'font': '字体，`BOBO_FONT_*`', 'x': '起点 x', 'y': '文字行顶部的 y', 'utf8': '文字（UTF-8）',
                   'black': '`true` 黑字；`false` 白字（画在黑底上）', 'bold': '是否粗体'},
        'example': r'''const int top = bobo_draw_header("天气") + 16;
bobo_draw_text(BOBO_FONT_TITLE, 24, top, "北京", true, true);
bobo_draw_text(BOBO_FONT_BODY, 24, top + bobo_line_height(BOBO_FONT_TITLE), "晴 23°C", true, false);''',
    },

    # -- 图片
    'bobo_image_draw': {
        'summary': '把图片画进框 (x, y, w, h)。`BOBO_IMAGE_FIT` 让整张图落在框内；`BOBO_IMAGE_FILL` 铺满框、居中裁掉多余部分。'
                   'JPEG 和 PNG 按框缩放（放大或缩小）；BMP 按原尺寸画，比框大时缩小。',
        'params': {'path': 'TF 卡路径（`/` 开头）或应用目录里的文件名', 'x': '框的左上角 x', 'y': '框的左上角 y',
                   'w': '框宽（像素）', 'h': '框高（像素）',
                   'flags': '`BOBO_IMAGE_FIT` 或 `BOBO_IMAGE_FILL`，可再或上 `BOBO_IMAGE_GRAY`（画 2 位灰度 BMP）'},
        'returns': '`true` 画了；`false` 没画：读不到或解不了，或应用正被别的界面盖住。',
        'notes': [
            '它是绘制调用，在帧内调用；大 JPEG 先用 `bobo_image_save` 转存。',
            '`BOBO_IMAGE_GRAY`：图片新出现的那一帧以及 HALF/FULL 刷新会多一次灰度刷新（约 1 秒），每屏只用于一张大图；'
            '夜间模式或不支持灰度的屏幕上改为黑白抖动。',
        ],
        'example': r'''const int size = 200;
if (!bobo_image_draw("covers/a.bmp", 24, 120, size, size, BOBO_IMAGE_FILL))
  bobo_draw_rect(24, 120, size, size, 1, true);   /* 没有封面时画个框 */''',
    },
    'bobo_image_draw_mem': {
        'summary': '同 `bobo_image_draw`，图片数据在内存里（`data` 开始的 `size` 字节）。',
        'params': {'data': '图片数据（JPEG、PNG 或 BMP）', 'size': '数据字节数', 'x': '框的左上角 x',
                   'y': '框的左上角 y', 'w': '框宽（像素）', 'h': '框高（像素）', 'flags': '同 `bobo_image_draw`'},
        'returns': '`true` 画了；`false` 没画。',
        'example': r'''static uint8_t img[64 * 1024];
const int n = bobo_file_read("art/logo.png", img, sizeof(img));
if (n > 0) bobo_image_draw_mem(img, (size_t)n, 24, 120, 160, 160, BOBO_IMAGE_FIT);''',
    },
    'bobo_image_save': {
        'summary': '把 JPEG 或 PNG 转成 1 位 BMP，存进应用目录（文件名规则同 `bobo_file_write`）。`BOBO_IMAGE_FILL` 生成铺满 '
                   '`w`×`h` 的图（画时也用 FILL 裁剪），`BOBO_IMAGE_FIT` 生成落在框内的图；或上 `BOBO_IMAGE_GRAY` 则写 2 位（4 级灰）BMP。'
                   '`length` > 0 时图片是 `path` 里 [offset, offset + length) 这段字节（例如音乐文件里嵌的封面）。',
        'params': {'path': '源图片：TF 卡路径或应用目录里的文件名', 'offset': '`length` > 0 时图片在文件中的起始字节',
                   'length': '图片字节数；0 = 整个文件', 'name': '保存到应用目录的文件名', 'w': '目标框宽（像素）',
                   'h': '目标框高（像素）', 'flags': '`BOBO_IMAGE_FIT` 或 `BOBO_IMAGE_FILL`，可再或上 `BOBO_IMAGE_GRAY`'},
        'returns': '`true` 已保存；其他格式（如 BMP）或失败时 `false`。',
        'notes': ['转换耗时（大 JPEG 0.1–1 秒），在绘制帧之外调用。'],
        'example': r'''/* apps/music 的做法：封面转一次，以后画 BMP */
if (bobo_image_save("/Music/cover.jpg", 0, 0, "user/cover.bmp", 200, 200, BOBO_IMAGE_FILL))
  bobo_log("cover saved");''',
    },
    'bobo_image_save_mem': {
        'summary': '同 `bobo_image_save`，源图片在内存里（`data` 开始的 `size` 字节）。',
        'params': {'data': '图片数据（JPEG 或 PNG）', 'size': '数据字节数', 'name': '保存到应用目录的文件名',
                   'w': '目标框宽（像素）', 'h': '目标框高（像素）', 'flags': '同 `bobo_image_save`'},
        'returns': '`true` 已保存。',
        'notes': ['在绘制帧之外调用。'],
        'example': r'''static char jpg[48 * 1024];
size_t len = 0;
const int st = bobo_http("GET", "https://example.com/a.jpg", NULL, 0, NULL, 0, jpg, sizeof(jpg), &len);
if (st == 200) bobo_image_save_mem(jpg, len, "user/a.bmp", 160, 160, BOBO_IMAGE_FIT);''',
    },

    # -- API 8：借键、阅读引擎、阅读统计与首页书籍（docs/API8.md）
    'bobo_buttons_claim': {
        'summary': '申请前台借键，替换上次的申请；两个掩码都传 0 归还全部键。需要 `buttons` 权限。',
        'params': {'keys': '`BOBO_KEY_*` 键位的组合；可或上 `BOBO_CLAIM_NARROW_BACK_EDGE`',
                   'gestures': '所需 `BOBO_GESTURE_*` 手势的组合，应用于每个请求的键'},
        'returns': '实际借出的键位掩码，不是手势掩码。无权限或一个键都没借到时为 0。',
        'notes': ['借到的键以 `BOBO_EV_KEY` 送达，不再另发 `BOBO_EV_BUTTON`。未借到时仍要提供普通按键或触摸入口。',
                  '上一页／下一页与上／下共用物理键，两组键名选一组。双击会推迟短按判定，不需要时不要申请。',
                  '被别的界面盖住时宿主收回按键，回到前台再自动借出。电源键、返回长按等系统手势不会出借。'],
        'example': '''uint32_t lent = bobo_buttons_claim(BOBO_KEY_PAGE_FORWARD, BOBO_GESTURE_SHORT);
if (!(lent & BOBO_KEY_PAGE_FORWARD)) bobo_log("use ordinary input");''',
    },
    'bobo_buttons_available': {
        'summary': '查询本板可以出借的键，不检查应用的 `buttons` 权限，也不实际借键。',
        'params': {}, 'returns': '可借键的 `BOBO_KEY_*` 位掩码，0 表示无可借键。',
        'example': '''if (bobo_buttons_available() & BOBO_KEY_CONFIRM) bobo_log("confirm key can be lent");''',
    },
    'bobo_buttons_gestures': {
        'summary': '查询本板对某一个键允许出借哪些手势。',
        'params': {'key': '单个 `BOBO_KEY_*` 键位，不是事件里的 `BOBO_BTN_*` 编号'},
        'returns': '`BOBO_GESTURE_*` 位掩码；不可借时为 0。',
        'example': '''if (bobo_buttons_gestures(BOBO_KEY_UP) & BOBO_GESTURE_DOUBLE) bobo_log("double tap available");''',
    },
    'bobo_book_position': {
        'summary': '为系统交给阅读引擎的这本书保存位置；需 `reader.engine` 权限及有效的带书启动上下文。',
        'params': {'ref': '应用定义的位置字符串，最长 255 字节；下次带书启动时在 `argv[3]` 收到',
                   'progress': '显示在首页的进度，0–100，未知传 -1'},
        'returns': '位置更新已入队为 `BOBO_OK`，否则是 `BOBO_ERR_*`；不是带书启动时为 `BOBO_ERR_UNAVAILABLE`（已授权时）。',
        'example': '''int rc = bobo_book_position("chapter-4:12", 25);
if (rc != BOBO_OK) bobo_log("position not saved: %d", rc);''',
    },
    'bobo_reading_begin': {
        'summary': '开始一本书的阅读统计，需要 `reading.stats`。已有会话时先结束上一本；正文显示后再报告可见。',
        'params': {'key': '应用内稳定的书籍标识：1–64 字节，只用英文字母、数字及 `. _ - : /`',
                   'title': '统计页显示的 UTF-8 书名，超过 63 字节时在字符边界截断'},
        'returns': '成功为 `BOBO_OK`，否则为 `BOBO_ERR_*`。',
        'example': '''int rc = bobo_reading_begin("book-42", "海边");
if (rc != BOBO_OK) bobo_log("reading without statistics: %d", rc);''',
    },
    'bobo_reading_page': {
        'summary': '向当前阅读统计会话报告一次翻页活动，不保存具体页码。需要 `reading.stats`。',
        'params': {}, 'returns': '成功为 `BOBO_OK`；无权限为 `BOBO_ERR_DENIED`，尚未开始会话为 `BOBO_ERR_UNAVAILABLE`。',
        'example': '''int rc = bobo_reading_page();  /* 正文实际翻页后 */
if (rc != BOBO_OK) bobo_log("page not counted: %d", rc);''',
    },
    'bobo_reading_visible': {
        'summary': '告诉宿主正文是否可见。仅在前台且正文可见时计时；菜单或目录盖住正文时传 `false`。需要 `reading.stats`。',
        'params': {'visible': '`true` 表示正文已显示，`false` 表示正文不可见'},
        'returns': '成功为 `BOBO_OK`；无权限为 `BOBO_ERR_DENIED`，尚未开始会话为 `BOBO_ERR_UNAVAILABLE`。',
        'example': '''int rc = bobo_reading_visible(true);  /* 会话已开始，正文已画好 */
if (rc != BOBO_OK) bobo_log("visibility not recorded: %d", rc);''',
    },
    'bobo_reading_finish': {
        'summary': '离开这本书时结束阅读统计；退出应用时宿主也会收尾。需要 `reading.stats`。',
        'params': {}, 'returns': '成功为 `BOBO_OK`，否则为 `BOBO_ERR_*`。',
        'example': '''int rc = bobo_reading_finish();
if (rc != BOBO_OK) bobo_log("finish: %d", rc);''',
    },
    'bobo_home_book_put': {
        'summary': '在首页「最近阅读」新增或更新本应用的书，并移到最前。每应用最多 3 条，添加第 4 条会挤掉本应用最旧的一条。需要 `home.books`。',
        'params': {'book': '指向 `bobo_home_book_t`；必填稳定的 `key` 和非空 `title`'},
        'returns': '更新已入队为 `BOBO_OK`，否则为 `BOBO_ERR_*`。',
        'example': '''const bobo_home_book_t b = {.key = "book-42", .title = "海边", .ref = "book-42:12", .progress = 25};
int rc = bobo_home_book_put(&b);
if (rc != BOBO_OK) bobo_log("home entry not updated: %d", rc);''',
    },
    'bobo_home_book_remove': {
        'summary': '从首页移除本应用指定的书，不删除书籍文件。需要 `home.books`。',
        'params': {'key': '放入条目时使用的应用内书籍标识'},
        'returns': '移除请求已入队为 `BOBO_OK`，否则为 `BOBO_ERR_*`。',
        'example': '''int rc = bobo_home_book_remove("book-42");
if (rc != BOBO_OK) bobo_log("home entry not removed: %d", rc);''',
    },
    'bobo_home_book_clear': {
        'summary': '清空本应用放到首页的全部书籍条目，不影响其他应用或系统的条目。需要 `home.books`。',
        'params': {}, 'returns': '清空请求已入队为 `BOBO_OK`，否则为 `BOBO_ERR_*`。',
        'example': '''int rc = bobo_home_book_clear();  /* 用户已确认清空本应用的条目 */
if (rc != BOBO_OK) bobo_log("home entries not cleared: %d", rc);''',
    },
    # -- 输入与按键
    'bobo_keyboard': {
        'summary': '弹出系统屏幕键盘，等用户输完或取消。会先结束当前绘制帧；键盘盖住过屏幕，关闭后应用会收到 `BOBO_EV_REDRAW`。',
        'params': {'title': '键盘上方的标题；NULL 当作空' + INFER, 'initial': '初始文字；NULL 当作空',
                   'out': '接收输入结果（UTF-8，以 NUL 结尾）', 'out_size': '`out` 的字节数；放不下时在字符边界截断',
                   'password': '`true` 为密码输入框'},
        'returns': '`true` 用户确认，`out` 是结果；`false` 用户取消，或系统正在关闭应用。',
        'example': r'''char typed[128];
if (bobo_keyboard("输入一段文字", "", typed, sizeof(typed), false))
  bobo_log("keyboard: %s", typed);''',
    },

    # -- 存储与文件
    'bobo_state_get': {
        'summary': '读状态库里的一个值，复制到 `out`（以 NUL 结尾，放不下时在字符边界截断）。',
        'params': {'key': '键名', 'out': '接收值的缓冲区', 'out_size': '`out` 的字节数'},
        'returns': '值的完整长度（字节；大于 `out_size - 1` 说明被截断了）；键不存在时 -1。',
        'example': r'''static char note[600];
if (bobo_state_get("note", note, sizeof(note)) < 0) note[0] = '\0';   /* 还没存过 */''',
    },
    'bobo_state_set': {
        'summary': '写状态库里的一个值；值为 `""` 时删除这个键。',
        'params': {'key': '键名（非空）', 'value': '值（UTF-8 文本）；`""` 删除'},
        'returns': '`true` 已保存；`key` 为空时 `false`' + INFER + '。',
        'notes': ['每次写都重写整个状态文件，适合几 KB 以内的小设置（[data-files 配方](../recipes/data-files.md)）。',
                  '`mcp.json` 模板用 `{{state.key}}` 读取这里的值；凭据不要写进日志。'],
        'example': r'''bobo_state_set("note", "买牛奶");
bobo_state_set("draft", "");   /* 删除这个键 */''',
    },
    'bobo_file_read': {
        'summary': '从头读取应用目录里的一个文件，最多 `size` 字节。',
        'params': {'name': '应用目录里的文件名', 'buf': '接收数据的缓冲区', 'size': '最多读多少字节'},
        'returns': '读到的字节数；文件不存在或文件名不合法时 -1。',
        'notes': ['只能从文件开头整体读；大文件用 `malloc` 的缓冲（优先 PSRAM，几 MB 没问题）。'],
        'example': r'''uint8_t* buf = malloc(64 * 1024);
const int n = buf ? bobo_file_read("books/cet4.bin", buf, 64 * 1024) : -1;
if (n < 0) free(buf);   /* 没有这个文件 */''',
    },
    'bobo_file_write': {
        'summary': '整体替换应用目录里的一个文件（不存在就新建，路径中缺少的文件夹自动建好）。',
        'params': {'name': '应用目录里的文件名', 'data': '要写入的数据', 'size': '字节数'},
        'returns': '`true` 全部写入；文件名不合法或写入失败时 `false`。',
        'notes': ['重要数据先写临时名、读回校验，再用 `bobo_file_rename`（API 5）替换正式文件。',
                  '`user/` 下的文件在应用更新、重装后保留。'],
        'example': r'''static const char kProgress[] = "level=3";
bobo_file_write("user/progress.txt", kProgress, sizeof(kProgress) - 1);''',
    },
    'bobo_file_rename': {
        'summary': '把应用目录里的文件 `from` 改名为 `to`（两个名字都按 `bobo_file_write` 的规则），替换已存在的 `to`。'
                   'FAT 没有原子替换：恰好在两步之间断电时，`to` 已删除，而 `from` 仍保存着新数据。',
        'params': {'from': '原文件名', 'to': '新文件名'},
        'returns': '`true` 成功；`from` 不存在或文件名不合法时 `false`' + INFER + '。',
        'example': r'''/* 保存方式：写临时文件，再改名替换 */
static const char data[] = "v2";
bool ok = bobo_file_write("user/progress.tmp", data, sizeof(data) - 1);
ok = ok && bobo_file_rename("user/progress.tmp", "user/progress.bin");''',
    },

    # -- TF 卡
    'bobo_sd_open': {
        'summary': '打开卡上的一个文件用于读取。',
        'params': {'path': '卡上的绝对路径（UTF-8）'},
        'returns': '句柄（> 0）；失败时 -1。',
        'example': r'''const int f = bobo_sd_open("/Music/a.flac");
if (f > 0) {
  bobo_log("size %ld", (long)bobo_sd_size(f));
  bobo_sd_close(f);
}''',
    },
    'bobo_sd_read': {
        'summary': '从当前位置读最多 `size` 字节。',
        'params': {'handle': '`bobo_sd_open` 返回的句柄', 'buf': '接收数据的缓冲区', 'size': '最多读多少字节'},
        'returns': '读到的字节数；0 表示已到文件结尾；-1 表示出错。',
        'example': r'''static uint8_t buf[4096];
const int f = bobo_sd_open("/Music/a.flac");
const int n = f > 0 ? bobo_sd_read(f, buf, sizeof(buf)) : -1;   /* 0 = 结尾，-1 = 出错 */
if (f > 0) bobo_sd_close(f);
bobo_log("read %d bytes", n);''',
    },
    'bobo_sd_seek': {
        'summary': '把读位置移到距文件开头 `offset` 字节处。',
        'params': {'handle': '`bobo_sd_open` 返回的句柄', 'offset': '距文件开头的字节数'},
        'returns': '`true` 成功；`offset` 超过文件末尾时 `false`。',
        'example': r'''static uint8_t buf[512];
const int f = bobo_sd_open("/Music/a.flac");
if (f > 0 && bobo_sd_seek(f, 1024)) bobo_sd_read(f, buf, sizeof(buf));   /* 从第 1024 字节读 */
if (f > 0) bobo_sd_close(f);''',
    },
    'bobo_sd_size': {
        'summary': '文件大小（字节）。',
        'params': {'handle': '`bobo_sd_open` 返回的句柄'},
        'returns': '文件大小；句柄无效时 -1。',
        'example': r'''const int f = bobo_sd_open("/Books/a.txt");
const int32_t size = f > 0 ? bobo_sd_size(f) : -1;
if (f > 0) bobo_sd_close(f);
bobo_log("size %ld", (long)size);''',
    },
    'bobo_sd_close': {
        'summary': '关闭 `bobo_sd_open` 打开的文件。应用退出时仍打开的文件由宿主关闭。',
        'params': {'handle': '`bobo_sd_open` 返回的句柄'},
        'example': r'''const int f = bobo_sd_open("/Music/a.flac");
if (f > 0) bobo_sd_close(f);''',
    },
    'bobo_sd_dir_open': {
        'summary': '打开卡上的一个目录，用 `bobo_sd_dir_next` 逐个列出。',
        'params': {'path': '目录的绝对路径（UTF-8），如 `"/Music"`'},
        'returns': '句柄（> 0）；失败时 -1。',
        'notes': ['大目录的扫描放在帧外，扫描中定期 `bobo_wait_event(&ev, 0)`（[sd-files 配方](../recipes/sd-files.md)）。'],
        'example': r'''const int dir = bobo_sd_dir_open("/Music");
bobo_sd_entry_t e;
while (dir > 0 && bobo_sd_dir_next(dir, &e)) bobo_log("%s %s %ld", e.is_dir ? "d" : "-", e.name, (long)e.size);
if (dir > 0) bobo_sd_dir_close(dir);''',
    },
    'bobo_sd_dir_next': {
        'summary': '取目录里的下一个条目，按卡上的顺序（不排序）。名字超过 `BOBO_SD_NAME_MAX` 的条目被跳过。',
        'params': {'handle': '`bobo_sd_dir_open` 返回的句柄', 'entry': '接收条目'},
        'returns': '`true` 取到一个条目；`false` 已经没有了。',
        'example': r'''const int dir = bobo_sd_dir_open("/");
bobo_sd_entry_t e;
int files = 0;
while (dir > 0 && bobo_sd_dir_next(dir, &e))
  if (!e.is_dir) ++files;
if (dir > 0) bobo_sd_dir_close(dir);''',
    },
    'bobo_sd_dir_close': {
        'summary': '关闭 `bobo_sd_dir_open` 打开的目录。应用退出时仍打开的目录由宿主关闭。',
        'params': {'handle': '`bobo_sd_dir_open` 返回的句柄'},
        'example': r'''const int dir = bobo_sd_dir_open("/Music");
if (dir > 0) bobo_sd_dir_close(dir);''',
    },

    # -- 网络与云工具
    'bobo_wifi_connected': {
        'summary': 'Wi-Fi 已连接时返回 `true`。无线按需运行：关闭时这个调用会把它打开（最多阻塞 10 秒），之后保持到应用退出。',
        'params': {},
        'returns': '`true` 已连接。',
        'notes': ['可能阻塞 10 秒：先把「正在连接」之类的界面刷新出来，再在帧外调用。'],
        'example': r'''if (!bobo_wifi_connected()) {
  bobo_log("no network");
  return 0;
}''',
    },
    'bobo_http': {
        'summary': '发起 HTTPS GET 或 POST 请求并等待结果。响应正文最多 `out_cap - 1` 字节写进 `out`（以 NUL 结尾），'
                   '`*out_len` 为写入的字节数。',
        'params': {'method': '`"GET"` 或 `"POST"`', 'url': '只能是 `https://` 地址',
                   'headers': '额外的请求头数组；没有时 NULL', 'header_count': '`headers` 的个数',
                   'body': '请求正文；没有时 NULL', 'body_len': '正文字节数',
                   'out': '接收响应正文', 'out_cap': '`out` 的字节数',
                   'out_len': '接收正文字节数；可以为 NULL' + INFER},
        'returns': 'HTTP 状态码；网络失败或参数无效时 -1。',
        'notes': [
            '20 秒超时；不返回响应头；正文超出 `out_cap - 1` 时截断（[应用规范](../spec.md) §7）。',
            '应用任务一直等到请求结束：在绘制帧之外调用，长请求前先刷新出「加载中」界面。',
            '在 `permissions` 里写明访问的域名与用途。',
        ],
        'example': r'''static char resp[8192];
size_t len = 0;
const bobo_header_t h[] = {{"Accept", "application/json"}};
const int st = bobo_http("GET", "https://api.example.com/v1/items", h, 1, NULL, 0, resp, sizeof(resp), &len);
bobo_log("HTTP %d, %u bytes", st, (unsigned)len);''',
    },
    'bobo_mcp_refresh': {
        'summary': '丢掉本应用远程 MCP 服务器的工具列表缓存；登录之后调用。',
        'params': {},
        'example': r'''/* 登录成功、令牌存好之后 */
bobo_state_set("access_token", "token-from-login");
bobo_mcp_refresh();''',
    },
    'bobo_cloud_call_start': {
        'summary': '开始调用本应用 `mcp.json` 里的一个工具。工具在 BoBo 云端执行，使用用户在 BoBo 网站上填写的设置与授权'
                   '（与 ui.json 界面调用的是同一套工具，不计费）。宿主自动加上本应用 `mcp.json` 的 `<prefix>_` 前缀，'
                   '所以只能调用自己的工具。请求在宿主任务里运行：等待期间应用任务照常处理事件（包括 `BOBO_EV_EXIT`）。'
                   '同一时间只能有一个调用。',
        'params': {'tool': '不带前缀的工具名，如 `"query-meals"`', 'args_json': '参数，JSON 对象；NULL 表示 `"{}"`',
                   'select_json': 'NULL，或 JSON 数组：云端保留的字段路径（点号分隔，见 '
                                  '[`docs/apps-platform.md`](../../../docs/apps-platform.md)）'},
        'returns': '句柄（> 0），或 `BOBO_CLOUD_ERR_*`。',
        'notes': [
            '应用要有 `mcp.json`；运行时可查 `bobo_capabilities() & BOBO_CAP_CLOUD_CALLS`。',
            '每分钟最多 60 次、每小时 600 次，结果最多 64 KB（[应用规范](../spec.md) §7）。',
        ],
        'example': r'''static char buf[16384];
bobo_event_t ev;
const int h = bobo_cloud_call_start("query-meals", "{\"city\":\"beijing\"}", NULL);
while (h > 0) {
  if (bobo_wait_event(&ev, 150) && ev.type == BOBO_EV_EXIT) { bobo_cloud_call_cancel(h); return 0; }
  size_t len = 0;
  const int r = bobo_cloud_call_poll(h, buf, sizeof(buf), &len);
  if (r == BOBO_CLOUD_PENDING) continue;
  if (r == BOBO_CLOUD_DONE) bobo_log("result: %s", buf);
  break;   /* NOT_SET_UP / AUTH：提示用户去网站「应用与连接」 */
}''',
    },
    'bobo_cloud_call_poll': {
        'summary': '查询调用结果。还在运行时返回 `BOBO_CLOUD_PENDING`。`BOBO_CLOUD_DONE` 时 `out` 是工具的结果文本'
                   '（通常是 JSON，以 NUL 结尾，`*out_len` 为长度），句柄随之结束。出错也会结束句柄，`BOBO_CLOUD_ERR_BUFFER` 除外：'
                   '这时 `*out_len` 是需要的大小，换更大的缓冲再 poll。',
        'params': {'handle': '`bobo_cloud_call_start` 返回的句柄', 'out': '接收结果', 'out_size': '`out` 的字节数',
                   'out_len': '接收结果长度（BUFFER 时为需要的大小）'},
        'returns': '`BOBO_CLOUD_PENDING`、`BOBO_CLOUD_DONE` 或 `BOBO_CLOUD_ERR_*`。`BOBO_CLOUD_ERR_TOOL` 时 `out` 是工具的错误信息。',
        'example': r'''static char small[256];
size_t need = 0;
bobo_event_t ev;
const int h = bobo_cloud_call_start("query-meals", NULL, NULL);
int r = h > 0 ? BOBO_CLOUD_PENDING : h;
while (r == BOBO_CLOUD_PENDING) {
  if (bobo_wait_event(&ev, 150) && ev.type == BOBO_EV_EXIT) { bobo_cloud_call_cancel(h); return 0; }
  r = bobo_cloud_call_poll(h, small, sizeof(small), &need);
}
if (r == BOBO_CLOUD_ERR_BUFFER) {   /* 句柄仍有效：换 need + 1 字节的缓冲再取 */
  char* big = malloc(need + 1);
  if (big && bobo_cloud_call_poll(h, big, need + 1, &need) == BOBO_CLOUD_DONE) bobo_log("%s", big);
  free(big);
}''',
    },
    'bobo_cloud_call_cancel': {
        'summary': '放弃这个调用；已经发出的请求仍会在宿主上完成，结果被丢掉。',
        'params': {'handle': '`bobo_cloud_call_start` 返回的句柄'},
        'example': r'''const int h = bobo_cloud_call_start("query-meals", NULL, NULL);
bobo_event_t ev;
if (h > 0 && bobo_wait_event(&ev, 150) && ev.type == BOBO_EV_EXIT) bobo_cloud_call_cancel(h);''',
    },

    # -- 登录授权
    'bobo_auth_inbox_open': {
        'summary': '打开收件箱，把确切的回跳地址（末尾没有斜杠）写进 `redirect_uri`；缓冲不够时失败，不会截断。'
                   '需要已连接的 STA Wi-Fi；不会改变设备长期使用的 DHCP 主机名。局域网里已有 mDNS 名字占用，'
                   '或发现了同名的 homeassistant 时，无法自动接收。不会记录回调内容。',
        'params': {'expected_state': 'OAuth 的 `state`：16–128 字节的 URL 安全 ASCII',
                   'redirect_uri': '接收回跳地址', 'redirect_cap': '`redirect_uri` 的字节数'},
        'returns': '句柄（> 0），或 `BOBO_AUTH_ERR_*`。',
        'example': r'''char redirect[64] = {0};
const int handle = bobo_auth_inbox_open("Zm9vYmFyLXN0YXRlLTEyMzQ1Njc4", redirect, sizeof(redirect));
if (handle <= 0) bobo_log("inbox error %d", handle);
else bobo_log("redirect_uri=%s", redirect);''',
    },
    'bobo_auth_inbox_poll': {
        'summary': '大约每 100 ms 调用一次，只做有限的非阻塞网络工作。返回 0 表示还在等；大于 0 表示收到了授权码：`code` 里是以 NUL '
                   '结尾的授权码，返回值是它的字节数，成功取走一次后就被消耗。`state` 不对或格式错误的请求不会消耗它。'
                   '`BOBO_AUTH_ERR_BUFFER` 时授权码保留，可以换更大的缓冲再取；其他错误会关闭会话。IP 变化、Wi-Fi 断开和超时都会使会话失效。',
        'params': {'handle': '`bobo_auth_inbox_open` 返回的句柄',
                   'code': '接收授权码（最长 `BOBO_AUTH_CODE_MAX` 字节，另加 NUL）', 'code_cap': '`code` 的字节数'},
        'returns': '0 还在等；> 0 授权码字节数；或 `BOBO_AUTH_ERR_*`。',
        'notes': ['过期与连接检查在 poll 时进行，没有专门的后台任务：应用停止 poll 时，资源要等到它下一次调用或退出时才清理。'],
        'example': r'''static char code[BOBO_AUTH_CODE_MAX + 1];
char redirect[64];
const int handle = bobo_auth_inbox_open("Zm9vYmFyLXN0YXRlLTEyMzQ1Njc4", redirect, sizeof(redirect));
const int n = handle > 0 ? bobo_auth_inbox_poll(handle, code, sizeof(code)) : handle;
if (n > 0) bobo_auth_inbox_close(handle);    /* 收到授权码：先关收件箱，再去换令牌 */
else if (n < 0) bobo_log("inbox error %d", n);''',
    },
    'bobo_auth_inbox_close': {
        'summary': '关闭收件箱；对已关闭的句柄重复调用无害。应用退出时也会关闭套接字与 mDNS，并清掉未取走的状态与授权码，'
                   '即使应用忘了调用。',
        'params': {'handle': '`bobo_auth_inbox_open` 返回的句柄'},
        'example': r'''char redirect[64];
const int handle = bobo_auth_inbox_open("Zm9vYmFyLXN0YXRlLTEyMzQ1Njc4", redirect, sizeof(redirect));
if (handle > 0) bobo_auth_inbox_close(handle);   /* 用户取消了登录 */''',
    },

    # -- 音频
    'bobo_audio_open': {
        'summary': '打开扬声器（第一次调用时音频模块唤醒，最多约 1 秒）；已经打开时改变输入格式，采样率变化会丢掉已排队的音频。'
                   '打开后处于播放状态（不是暂停）。',
        'params': {'sample_rate': '采样率，8000–192000 Hz', 'channels': '声道数，1–8（交错）'},
        'returns': '`BOBO_AUDIO_OK` 或 `BOBO_AUDIO_ERR_*`。',
        'notes': ['先把界面画好、刷新，再调用：第一次打开要等一会儿（[audio 配方](../recipes/audio.md)）。'],
        'example': r'''if (!(bobo_capabilities() & BOBO_CAP_AUDIO)) {
  bobo_log("no speaker on this board");
} else if (bobo_audio_open(44100, 2) != BOBO_AUDIO_OK) {
  bobo_log("audio busy or failed");
}''',
    },
    'bobo_audio_write': {
        'summary': '把最多 `frames` 帧交错 PCM 排进宿主缓冲（一帧 = 每个声道各一个样本），返回实际放进去的帧数；缓冲满时为 0。',
        'params': {'pcm': '交错的 16 位 PCM', 'frames': '帧数'},
        'returns': '放进去的帧数。',
        'example': r'''static int16_t pcm[1024 * 2];        /* 1024 帧立体声，由解码器填好 */
while (bobo_audio_space() >= 1024)
  if (bobo_audio_write(pcm, 1024) == 0) break;''',
    },
    'bobo_audio_space': {
        'summary': '`bobo_audio_write` 现在还能接受多少帧。',
        'params': {},
        'returns': '帧数。',
        'example': r'''static int16_t pcm[512];             /* 单声道，由解码器填好 */
if (bobo_audio_space() >= 512) bobo_audio_write(pcm, 512);''',
    },
    'bobo_audio_played': {
        'summary': '自打开、上次 `bobo_audio_flush` 或格式变化以来已经播出的输入帧数。播放位置 = 应用开始写入的位置 + 这个值。',
        'params': {},
        'returns': '帧数。',
        'example': r'''const uint32_t start_frame = 0;      /* 开始写入时在曲目中的帧位置 */
const uint32_t pos = start_frame + bobo_audio_played();
bobo_log("position %u s", (unsigned)(pos / 44100));''',
    },
    'bobo_audio_buffered_ms': {
        'summary': '已写入但还没播出的音频时长（宿主缓冲加扬声器队列）。',
        'params': {},
        'returns': '毫秒。',
        'example': r'''if (bobo_audio_buffered_ms() == 0) bobo_audio_pause(true);   /* 曲目放完了（apps/music） */''',
    },
    'bobo_audio_pause': {
        'summary': '暂停（约 0.1 秒内停声，保留已排队的音频）或继续。被打断后继续会重新启动扬声器；对方仍占用时返回 '
                   '`BOBO_AUDIO_ERR_BUSY`。',
        'params': {'paused': '`true` 暂停；`false` 继续'},
        'returns': '`BOBO_AUDIO_OK` 或 `BOBO_AUDIO_ERR_*`。',
        'example': r'''bobo_event_t ev;
if (bobo_wait_event(&ev, 20) && ev.type == BOBO_EV_AUDIO && ev.button == BOBO_AUDIO_EV_AVAILABLE)
  bobo_audio_pause(false);   /* 扬声器空出来了：继续播放 */''',
    },
    'bobo_audio_flush': {
        'summary': '丢掉所有已排队的音频（跳转、换曲），`bobo_audio_played` 从 0 重新计数。',
        'params': {},
        'example': r'''bobo_audio_flush();                  /* 跳转：丢掉旧位置的音频 */
const uint32_t start_frame = 30 * 44100;   /* 新位置：第 30 秒，从这里重新写入 */
bobo_log("seek to %u", (unsigned)start_frame);''',
    },
    'bobo_audio_set_volume': {
        'summary': '应用播放期间的扬声器音量；关闭时恢复系统音量。',
        'params': {'percent': '音量，0–100（超出时取边界值' + INFER + '）'},
        'example': r'''bobo_audio_set_volume(60);''',
    },
    'bobo_audio_state': {
        'summary': '当前状态：`BOBO_AUDIO_CLOSED`、`BOBO_AUDIO_PLAYING`、`BOBO_AUDIO_PAUSED` 或 `BOBO_AUDIO_INTERRUPTED`。',
        'params': {},
        'returns': '`BOBO_AUDIO_CLOSED` / `PLAYING` / `PAUSED` / `INTERRUPTED`。',
        'example': r'''if (bobo_audio_state() == BOBO_AUDIO_INTERRUPTED) bobo_log("the speaker is taken");''',
    },
    'bobo_audio_route': {
        'summary': '声音从哪里出；`name` 接收蓝牙耳机的名字（扬声器时为空串）。',
        'params': {'name': '接收耳机名字（UTF-8，以 NUL 结尾）', 'size': '`name` 的字节数'},
        'returns': '`BOBO_AUDIO_ROUTE_SPEAKER` 或 `BOBO_AUDIO_ROUTE_HEADSET`。',
        'example': r'''char route[64];
if (bobo_audio_route(route, sizeof(route)) == BOBO_AUDIO_ROUTE_HEADSET) bobo_log("headset: %s", route);''',
    },
    'bobo_audio_close': {
        'summary': '停止声音并释放扬声器，恢复系统音量。应用退出时也会自动关闭。',
        'params': {},
        'example': r'''bobo_audio_close();
bobo_keep_awake(false);   /* 不再播放：恢复自动休眠 */''',
    },

    # -- 时间
    'bobo_millis': {
        'summary': '开机以来的毫秒数（约 49 天后回绕）。',
        'params': {},
        'returns': '毫秒。',
        'example': r'''const uint32_t t0 = bobo_millis();
/* ……耗时操作…… */
bobo_log("took %u ms", (unsigned)(bobo_millis() - t0));   /* 无符号相减，回绕也正确 */''',
    },
    'bobo_delay': {
        'summary': '让应用任务睡眠 `ms` 毫秒。',
        'params': {'ms': '毫秒'},
        'notes': ['睡眠期间不处理事件；要等待又要能及时退出，用 `bobo_wait_event(&ev, ms)`。'],
        'example': r'''bobo_delay(200);   /* 短暂停顿 */''',
    },
    'bobo_time': {
        'summary': '日历时间：UTC Unix 秒。时钟从未设置过（还没有网络时间，也没有一直走着的时钟）时返回 0。',
        'params': {},
        'returns': 'Unix 秒，或 0。',
        'notes': ['对返回的 `int64_t` 做除法或取模会用到编译器辅助函数，应用随之需要 API 6；只做 32 位运算则 API 5 就够。'],
        'example': r'''const int64_t t = bobo_time();
if (t == 0) {
  bobo_log("clock not set");
} else {
  const uint32_t day = ((uint32_t)t + (uint32_t)bobo_tz_offset()) / 86400u;   /* 本地日序号，32 位运算 */
  bobo_log("local day %u", (unsigned)day);
}''',
    },
    'bobo_tz_offset': {
        'summary': '设备时区相对 UTC 的偏移（秒，含夏令时），跟随设备的时区设置。本地日序号 = '
                   '`(bobo_time() + bobo_tz_offset()) / 86400`。',
        'params': {},
        'returns': '秒（东八区为 28800）。',
        'example': r'''const uint32_t local = (uint32_t)bobo_time() + (uint32_t)bobo_tz_offset();
char hhmm[8];
snprintf(hhmm, sizeof(hhmm), "%02u:%02u", (unsigned)(local % 86400 / 3600), (unsigned)(local % 3600 / 60));''',
    },

    # -- 系统信息与工具
    'bobo_capabilities': {
        'summary': '返回 `BOBO_CAP_*` 位：这个固件与主板现在提供什么。',
        'params': {},
        'returns': '`BOBO_CAP_*` 位掩码。',
        'notes': ['不调用新等级函数时，可以用它在运行时判断可选能力（[应用规范](../spec.md) §5.2）。'],
        'example': r'''if (!(bobo_capabilities() & BOBO_CAP_AUTH_INBOX)) bobo_log("firmware too old for the auth inbox");''',
    },
    'bobo_has_capability': {
        'summary': '按名字查询能力：此时此地可用时返回 1（`"random.seed"`、`"locale"`、`"time"`、`"audio"`、`"api7"`），'
                   '未知、关闭或未授权时返回 0。每次使用前重新查询，不要缓存结果。',
        'params': {'cap': '能力名。API 8 新增 `api8`、`buttons`、`reader.engine`、`reading.stats`、`home.books`，'
                          '`key.<名字>` 查询本板可借键，`book` 查询当前是否可用带书启动上下文'},
        'notes': ['查询能力不能替代安装时的 API 等级检查：只要 ELF 导入 API 8 符号，就需要至少 API 8。'],
        'returns': '1 或 0。',
        'example': r'''if (bobo_has_capability("audio")) bobo_log("can play sound");''',
    },
    'bobo_battery_percent': {
        'summary': '电池电量百分比。',
        'params': {},
        'returns': '0–100。',
        'example': r'''char text[16];
snprintf(text, sizeof(text), "电量 %d%%", bobo_battery_percent());''',
    },
    'bobo_locale': {
        'summary': '界面语言：把 `"zh_CN"`、`"zh_TW"` 或 `"en"` 写进 `out`（以 NUL 结尾）。',
        'params': {'out': '接收语言代码', 'size': '`out` 的字节数'},
        'returns': '代码的长度（不含 NUL）。',
        'example': r'''char lang[8];
bobo_locale(lang, sizeof(lang));
const char* title = strcmp(lang, "en") == 0 ? "Notes" : "便签";
bobo_draw_header(title);''',
    },
    'bobo_random_bytes': {
        'summary': 'STA Wi-Fi 已连接时取硬件熵，1–64 字节。离线失败时把有效的输出缓冲清零；没有基于时间的替代方案。',
        'params': {'out': '接收随机字节', 'size': '字节数，1–64'},
        'returns': '`true` 成功；离线或参数无效时 `false`。',
        'notes': ['无线关闭时会先打开它，最多等 10 秒' + INFER + '。',
                  '只是游戏种子之类的用途时，用离线也能用的 `bobo_random_seed`（API 7）。'],
        'example': r'''uint8_t r[16];
const bool hw = (bobo_capabilities() & BOBO_CAP_RANDOM_BYTES) && bobo_random_bytes(r, sizeof(r));
if (!hw) bobo_log("no hardware randomness (offline)");''',
    },
    'bobo_random_seed': {
        'summary': '64 位随机数：硬件随机数发生器混合计时器。离线也能用（`bobo_random_bytes` 需要 Wi-Fi）；用于游戏种子，不要用于密码学。',
        'params': {},
        'returns': '64 位随机数。',
        'example': r'''const uint64_t seed = bobo_random_seed();
uint32_t state = (uint32_t)seed ^ (uint32_t)(seed >> 32);   /* 给自己的伪随机数发生器做种子 */
bobo_log("seed %u", (unsigned)state);''',
    },
    'bobo_log': {
        'summary': '写一条日志，printf 格式，最长 1023 字节（更长的截断）。串口日志显示为 `[APP] <id>: ...`，长消息在 `<id>+` 行继续；'
                   '开发协议的 `log.subscribe`（`bobo.py logs`）收到完整的一条。',
        'params': {'fmt': 'printf 格式串', '...': '格式参数'},
        'notes': ['不要把令牌、密码等凭据写进日志。'],
        'example': r'''bobo_log("button %d at %d,%d size %dx%d", 0, 24, 152, 432, 56);''',
    },
}

# ---------------------------------------------------------------------------------------------
# Constants. ENUMS is keyed by an enum's first member; CONSTS by member name (header comment used
# when missing). DEFINES by macro name. STRUCTS by typedef name.

ENUMS = {
    'BOBO_BTN_PAGE_BACK': {'title': '借用的翻页键编号', 'intro': '只用于 `BOBO_EV_KEY` 的 `button` 字段，不是借键请求掩码。'},
    'BOBO_OK': {'title': 'API 8 操作结果', 'intro': '阅读引擎、阅读统计和首页书籍函数的返回码；借键函数返回位掩码而不是这些错误码。'},
    'BOBO_KEY_UP': {'title': '可借键位', 'intro': '`bobo_buttons_claim` 与 `bobo_buttons_available` 使用的键位掩码。'},
    'BOBO_GESTURE_SHORT': {'title': '借键手势', 'intro': '请求时可组合，收到 `BOBO_EV_KEY` 时 `x` 是其中一个值。'},
    'BOBO_FONT_SMALL': {'title': '字体', 'intro': '`bobo_text_width`、`bobo_line_height`、`bobo_draw_text` 等的 `font` 参数。'},
    'BOBO_REFRESH_FAST': {'title': '刷新方式', 'intro': '`bobo_refresh` 的 `mode` 参数。'},
    'BOBO_EV_NONE': {'title': '事件类型', 'intro': '`bobo_event_t.type`；后面写明这种事件填写哪些字段。'},
    'BOBO_BTN_BACK': {'title': '按键', 'intro': '`BOBO_EV_BUTTON` 事件的 `bobo_event_t.button`。'},
    'BOBO_CAP_HTTP_LOG_PRIVACY': {'title': '能力位', 'intro': '`bobo_capabilities()`（API 2）返回的位。'},
    'BOBO_AUTH_ERR_INVALID': {'title': 'OAuth 收件箱错误码', 'intro': '`bobo_auth_inbox_open` / `bobo_auth_inbox_poll` 的负返回值。'},
    'BOBO_CLOUD_PENDING': {'title': '云工具调用结果', 'intro': '`bobo_cloud_call_start` / `bobo_cloud_call_poll` 的返回值。'},
    'BOBO_AUDIO_OK': {'title': '音频返回码', 'intro': '`bobo_audio_open`、`bobo_audio_pause` 的返回值。'},
    'BOBO_AUDIO_EV_INTERRUPTED': {'title': '音频事件', 'intro': '`BOBO_EV_AUDIO` 事件的 `bobo_event_t.button`。'},
    'BOBO_AUDIO_CLOSED': {'title': '音频状态', 'intro': '`bobo_audio_state()` 的返回值。'},
    'BOBO_AUDIO_ROUTE_SPEAKER': {'title': '音频输出路由', 'intro': '`bobo_audio_route()` 的返回值。'},
    'BOBO_IMAGE_FIT': {'title': '图片标志', 'intro': '`bobo_image_*` 的 `flags` 参数：`FIT` 与 `FILL` 二选一，可再或上 `GRAY`。'},
}

CONSTS = {
    'BOBO_EV_KEY': '已借按键的手势事件：`button` 是 `BOBO_BTN_*`，`x` 是一个 `BOBO_GESTURE_*`',
    'BOBO_BTN_PAGE_BACK': '已借的上一页键（按用户的侧键翻页设置命名）',
    'BOBO_BTN_PAGE_FORWARD': '已借的下一页键（按用户的侧键翻页设置命名）',
    'BOBO_OK': '操作成功',
    'BOBO_ERR_UNAVAILABLE': '本板或当前上下文不提供该操作',
    'BOBO_ERR_DENIED': '未声明所需权限，或用户已在「应用信息」关闭权限',
    'BOBO_ERR_INVALID': '参数不符合约束',
    'BOBO_ERR_BUSY': '宿主正忙，稍后再试',
    'BOBO_ERR_IO': '读写失败',
    'BOBO_ERR_LIMIT': '超过上限',
    'BOBO_KEY_UP': '上方向键', 'BOBO_KEY_DOWN': '下方向键',
    'BOBO_KEY_LEFT': '左方向键', 'BOBO_KEY_RIGHT': '右方向键',
    'BOBO_KEY_CONFIRM': '确认键',
    'BOBO_KEY_PAGE_BACK': '按翻页设置借用上一页键', 'BOBO_KEY_PAGE_FORWARD': '按翻页设置借用下一页键',
    'BOBO_GESTURE_SHORT': '短按', 'BOBO_GESTURE_LONG': '长按', 'BOBO_GESTURE_DOUBLE': '双击',
    'BOBO_FONT_SMALL': '小号（3.97 寸 8 pt，4.7 寸 Plus 10 pt）',
    'BOBO_FONT_BODY': '正文（10 pt / 12 pt）',
    'BOBO_FONT_TITLE': '标题（12 pt / 15 pt）',
    'BOBO_REFRESH_FAST': '快速刷新：点按反馈、翻页',
    'BOBO_REFRESH_HALF': '半刷新：第一屏、`BOBO_EV_REDRAW` 之后',
    'BOBO_REFRESH_FULL': '全刷新：留给系统清残影，应用不用',
    'BOBO_EV_NONE': '没有事件',
    'BOBO_EV_BUTTON': '按键：`button` 为 `BOBO_BTN_*`',
    'BOBO_EV_TAP': '点按：`x`、`y`',
    'BOBO_EV_LONG_TAP': '长按：`x`、`y`',
    'BOBO_EV_SWIPE': '滑动：`dx`、`dy` 为 -1、0 或 1',
    'BOBO_EV_REDRAW': '屏幕被盖住过（键盘、弹窗、控制中心）：用 HALF 重画整屏',
    'BOBO_EV_EXIT': '系统要关闭应用（主页手势、休眠、`bobo stop`、安装新版本）：保存必要状态，3 秒内从 `app_main` 返回',
    'BOBO_EV_AUDIO': '音频被打断或可用：`button` 为 `BOBO_AUDIO_EV_*`（`bobo_audio_open`）',
    'BOBO_BTN_BACK': '返回：回上一页，在第一页时退出',
    'BOBO_BTN_CONFIRM': '确认（触摸机型上可能永远收不到，不能作为唯一入口）',
    'BOBO_BTN_LEFT': '左',
    'BOBO_BTN_RIGHT': '右',
    'BOBO_BTN_UP': '上',
    'BOBO_BTN_DOWN': '下',
    'BOBO_CAP_HTTP_LOG_PRIVACY': '固件的 HTTP 日志隐私保护已生效' + INFER,
    'BOBO_CAP_MCP_LOG_PRIVACY': '固件的 MCP 日志隐私保护已生效' + INFER,
    'BOBO_CAP_AUTH_INBOX': '本地 OAuth 收件箱 `bobo_auth_inbox_*`',
    'BOBO_CAP_RANDOM_BYTES': '`bobo_random_bytes`',
    'BOBO_CAP_CLOUD_CALLS': '`bobo_cloud_call_*`',
    'BOBO_CAP_SD_READ': '`bobo_sd_*`',
    'BOBO_CAP_AUDIO': '`bobo_audio_*`，且主板有扬声器',
    'BOBO_CAP_IMAGE': '`bobo_image_*`',
    'BOBO_CAP_KEEP_AWAKE': '`bobo_keep_awake`、`bobo_draw_status_bar`',
    'BOBO_AUTH_ERR_INVALID': '参数无效',
    'BOBO_AUTH_ERR_NETWORK': '网络错误：没有 STA 连接、套接字失败、IP 或 Wi-Fi 变了' + INFER,
    'BOBO_AUTH_ERR_BUSY': '已经有一个收件箱在运行' + INFER,
    'BOBO_AUTH_ERR_CONFLICT': '端口或 mDNS 名字被占用，无法自动接收' + INFER,
    'BOBO_AUTH_ERR_EXPIRED': '十分钟已到，会话过期',
    'BOBO_AUTH_ERR_DENIED': '回调表示用户拒绝了授权' + INFER,
    'BOBO_AUTH_ERR_BUFFER': '`code` 缓冲太小；授权码保留，换更大的缓冲再取',
    'BOBO_AUTH_ERR_INTERNAL': '内部错误',
    'BOBO_CLOUD_PENDING': '还在运行',
    'BOBO_CLOUD_DONE': '完成：`out` 是结果',
    'BOBO_CLOUD_ERR_INVALID': '参数无效、句柄未知或没有 `mcp.json`',
    'BOBO_CLOUD_ERR_BUSY': '另一个调用还在运行',
    'BOBO_CLOUD_ERR_NETWORK': '没有 Wi-Fi、传输或服务器失败',
    'BOBO_CLOUD_ERR_NOT_SET_UP': '用户没在网站上添加或设置这个应用，或没有 BoBo 账号',
    'BOBO_CLOUD_ERR_AUTH': '应用的登录过期：去网站重新授权',
    'BOBO_CLOUD_ERR_RATE': '调用太频繁（每分钟 60 次）',
    'BOBO_CLOUD_ERR_TOOL': '工具报错：`out` 是错误信息',
    'BOBO_CLOUD_ERR_BUFFER': '`out` 太小：`*out_len` 是需要的大小，换缓冲再 poll',
    'BOBO_AUDIO_OK': '成功',
    'BOBO_AUDIO_ERR_INVALID': '格式或参数无效',
    'BOBO_AUDIO_ERR_UNSUPPORTED': '这块主板没有扬声器',
    'BOBO_AUDIO_ERR_BUSY': '语音对话或录音占着扬声器',
    'BOBO_AUDIO_ERR_NOMEM': '内存不足' + INFER,
    'BOBO_AUDIO_ERR_DEVICE': '音频模块没能启动',
    'BOBO_AUDIO_EV_INTERRUPTED': '别的程序占用了扬声器，宿主已暂停并保留位置',
    'BOBO_AUDIO_EV_AVAILABLE': '扬声器空出来了：`bobo_audio_pause(false)` 继续',
    'BOBO_AUDIO_CLOSED': '未打开',
    'BOBO_AUDIO_PLAYING': '播放中',
    'BOBO_AUDIO_PAUSED': '已暂停',
    'BOBO_AUDIO_INTERRUPTED': '被别的程序打断',
    'BOBO_AUDIO_ROUTE_SPEAKER': '扬声器',
    'BOBO_AUDIO_ROUTE_HEADSET': '蓝牙耳机',
    'BOBO_IMAGE_FIT': '整张图落在框内',
    'BOBO_IMAGE_FILL': '铺满框，居中裁掉多余部分',
    'BOBO_IMAGE_GRAY': '或上：`bobo_image_save` 写 2 位（4 级灰）BMP，`bobo_image_draw` 按灰度显示；每屏一张大图',
}

DEFINES = {
    'BOBO_CLAIM_NARROW_BACK_EDGE': '或入借键的 `keys`：将系统左缘返回手势的起始区缩窄到屏宽最左 5%，不能关闭返回手势',
    'BOBO_APP_API': '这份头文件对应的 API 等级',
    'BOBO_AUTH_CODE_MAX': '授权码的最大字节数（缓冲至少再加 1 字节给 NUL）',
    'BOBO_SD_NAME_MAX': '`bobo_sd_entry_t.name` 的字节数（含 NUL）',
}

STRUCTS = {
    'bobo_home_book_t': {
        'intro': '`bobo_home_book_put` 接收的首页书籍条目。按字节而不是字符数检查长度。',
        'fields': {'key': '必填，1–64 字节的稳定书籍标识（字符集同 `bobo_reading_begin`）',
                   'title': '必填，非空 UTF-8 书名，最多 120 字节', 'author': '作者，最多 80 字节，可为 `NULL`',
                   'ref': '点开条目时作为 `argv[3]` 传回的字符串，最多 255 字节，可为 `NULL`',
                   'cover': '应用目录中 1 位 BMP 封面的相对路径，可为 `NULL`', 'progress': '进度 0–100，未知填 -1'},
    },
    'bobo_event_t': {
        'intro': '`bobo_wait_event` 取到的事件。',
        'fields': {'type': '`BOBO_EV_*`', 'button': '`BOBO_EV_BUTTON` 或 `BOBO_EV_KEY` 时为 `BOBO_BTN_*`；`BOBO_EV_AUDIO` 时为 `BOBO_AUDIO_EV_*`',
                   'x': '点按、长按的 x；`BOBO_EV_KEY` 时为一个 `BOBO_GESTURE_*`', 'y': '点按、长按的 y', 'dx': '滑动的水平方向：-1、0 或 1',
                   'dy': '滑动的垂直方向：-1、0 或 1'},
    },
    'bobo_header_t': {
        'intro': '`bobo_http` 的一个请求头。',
        'fields': {'name': '请求头名称，如 `"Authorization"`', 'value': '值'},
    },
    'bobo_sd_entry_t': {
        'intro': '`bobo_sd_dir_next` 取到的目录条目。',
        'fields': {'size': '字节数（目录为 0）', 'is_dir': '是否目录',
                   'name': 'UTF-8 名字，不含路径；更长的名字被跳过'},
    },
}

# libc: name -> (prototype, meaning)
LIBC = {
    'malloc': ('void* malloc(size_t size)', '分配内存，优先 PSRAM；失败返回 NULL，必须检查'),
    'calloc': ('void* calloc(size_t n, size_t size)', '分配并清零，优先 PSRAM'),
    'realloc': ('void* realloc(void* p, size_t size)', '调整大小，优先 PSRAM'),
    'free': ('void free(void* p)', '释放'),
    'memcpy': ('void* memcpy(void* d, const void* s, size_t n)', '复制内存'),
    'memmove': ('void* memmove(void* d, const void* s, size_t n)', '复制内存（可重叠）'),
    'memset': ('void* memset(void* d, int c, size_t n)', '填充内存'),
    'memcmp': ('int memcmp(const void* a, const void* b, size_t n)', '比较内存'),
    'strlen': ('size_t strlen(const char* s)', '字符串字节数'),
    'strcmp': ('int strcmp(const char* a, const char* b)', '比较字符串'),
    'strncmp': ('int strncmp(const char* a, const char* b, size_t n)', '比较前 n 字节'),
    'strchr': ('char* strchr(const char* s, int c)', '找字符第一次出现'),
    'strrchr': ('char* strrchr(const char* s, int c)', '找字符最后一次出现'),
    'strstr': ('char* strstr(const char* h, const char* n)', '找子串'),
    'abs': ('int abs(int v)', '绝对值'),
    'strcpy': ('char* strcpy(char* d, const char* s)', '复制字符串'),
    'strncpy': ('char* strncpy(char* d, const char* s, size_t n)', '复制最多 n 字节（不一定以 NUL 结尾）'),
    'strcat': ('char* strcat(char* d, const char* s)', '追加字符串'),
    'snprintf': ('int snprintf(char* out, size_t n, const char* fmt, ...)', '格式化到缓冲区'),
    'vsnprintf': ('int vsnprintf(char* out, size_t n, const char* fmt, va_list ap)', '同上，参数为 `va_list`'),
    'atoi': ('int atoi(const char* s)', '字符串转 int'),
    'strtol': ('long strtol(const char* s, char** end, int base)', '字符串转 long'),
    'strtoul': ('unsigned long strtoul(const char* s, char** end, int base)', '字符串转 unsigned long'),
    'strtod': ('double strtod(const char* s, char** end)', '字符串转 double；拿结果做运算或转换要用到 API 6 的编译器辅助函数'),
    'qsort': ('void qsort(void* base, size_t n, size_t size, int (*cmp)(const void*, const void*))', '排序'),
}

# libgcc helpers: name -> meaning.
LIBGCC = {
    '__adddf3': '`double` 加法', '__subdf3': '`double` 减法', '__muldf3': '`double` 乘法', '__divdf3': '`double` 除法',
    '__negdf2': '`double` 取负', '__eqdf2': '`double` 比较（==）', '__nedf2': '`double` 比较（!=）',
    '__gtdf2': '`double` 比较（>）', '__gedf2': '`double` 比较（>=）', '__ltdf2': '`double` 比较（<）',
    '__ledf2': '`double` 比较（<=）', '__unorddf2': '`double` 是否有 NaN', '__divsf3': '`float` 除法',
    '__extendsfdf2': '`float` 转 `double`', '__truncdfsf2': '`double` 转 `float`',
    '__fixdfsi': '`double` 转 `int`', '__fixunsdfsi': '`double` 转 `unsigned`', '__fixdfdi': '`double` 转 `int64_t`',
    '__fixunsdfdi': '`double` 转 `uint64_t`', '__fixunssfsi': '`float` 转 `unsigned`', '__fixsfdi': '`float` 转 `int64_t`',
    '__fixunssfdi': '`float` 转 `uint64_t`', '__floatsidf': '`int` 转 `double`', '__floatunsidf': '`unsigned` 转 `double`',
    '__floatdidf': '`int64_t` 转 `double`', '__floatundidf': '`uint64_t` 转 `double`', '__floatdisf': '`int64_t` 转 `float`',
    '__floatundisf': '`uint64_t` 转 `float`', '__divdi3': '`int64_t` 除法', '__moddi3': '`int64_t` 取模',
    '__udivdi3': '`uint64_t` 除法', '__umoddi3': '`uint64_t` 取模', '__muldi3': '64 位乘法', '__ashldi3': '64 位左移',
    '__ashrdi3': '64 位算术右移', '__lshrdi3': '64 位逻辑右移', '__cmpdi2': '`int64_t` 比较', '__ucmpdi2': '`uint64_t` 比较',
    '__bswapsi2': '32 位字节序翻转', '__bswapdi2': '64 位字节序翻转', '__clzsi2': '32 位前导零个数',
    '__clzdi2': '64 位前导零个数', '__ctzsi2': '32 位末尾零个数', '__ctzdi2': '64 位末尾零个数',
    '__ffssi2': '32 位最低置位的位置', '__ffsdi2': '64 位最低置位的位置', '__popcountsi2': '32 位置位个数',
    '__popcountdi2': '64 位置位个数', '__paritysi2': '32 位奇偶校验', '__paritydi2': '64 位奇偶校验',
    '__powidf2': '`double` 的整数次幂', '__powisf2': '`float` 的整数次幂',
}
