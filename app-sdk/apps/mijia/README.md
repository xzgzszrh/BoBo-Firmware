# 米家 · BoBo ELF 应用

在黑白墨水屏上登录小米账号、按家庭 / 房间浏览设备，读取和控制 MIoT 属性，并向系统 AI 提供三个声明式云端工具。**这是非小米官方客户端，不包含小米商业图标、数据包或账号凭据。**

> **0.2.0 需要 API 2 配套固件；本次修改尚未烧录到设备。** 应用运行时同时检查 HTTP / MCP 日志隐私能力，缺任一项便停止网络请求，不再使用编译宏绕过。自动回调、真实登录和设备控制不能由 mock、编译或合成布局图代替验收。

## 功能与交互

- 区域：中国大陆（默认）、欧洲、印度、俄罗斯、新加坡、美国。区域与手机米家 App 保持一致。
- OAuth：手机与阅读器连接同一可信 Wi-Fi → 扫描二维码 → 手机授权 → 固件通过临时 `homeassistant.local:8123` 收件箱自动接收并校验 state → 应用登录。冲突、断网、超时等会停止自动接收并给出重试入口；保留用户明确选择的手工扫码 / 密码键盘输入 `code` 或完整链接。打开键盘前关闭自动收件箱。
- 家庭切换，按房间组织的分页设备列表；点击行进入详情，已取得布尔主状态的在线设备显示快捷开关。
- 详情按 MIoT 规格显示：布尔开关、数值步进、枚举选项、只读属性、无输入参数动作。覆盖灯 / 插座 / 空调温控 / 窗帘 / 风扇净化器 / 传感器的常见属性，不硬编码 siid / piid / aiid。
- 操作前检查在线和属性能力；写入后重新读取确认。未知不等于关闭，离线不启用控件。动作先二次确认，再执行并读回可读属性；读回不是“机械动作已完成”的保证。
- 设置：昵称、区域、重新同步、退出登录。退出前二次确认，清除登录信息和设备名单，保留一次生成的设备标识；存储清理未确认时保留专用“重试清理”入口和禁止 AI 控制的告警，不用普通重新登录提示掩盖。
- `bobo_draw_header` + `px()` + 实际屏幕宽高；所有触摸操作不依赖确认键。列表用分页，按键 / 滑动只是补充。
- 公共规格按完整 URN 缓存；账号设备名单与状态分离，token 只进入宿主状态库。

不做 MQTT 推送、摄像头、固件升级、自动化编辑。页面打开 / 翻页 / 手动刷新时才读取状态。

### 场景为何没有做

核对的官方 `ha_xiaomi_home v0.5.0` 中，`miot_cloud.py` / `miot_client.py` 没有手动场景枚举和执行接口。因此按任务允许跳过，不猜测其他项目的私有 `/scene/` 协议。设备的 MIoT action 不等同于米家手动场景。

## OAuth 注意事项

刚完成回跳后，旧 TCP 连接可能暂时占用 8123；可等约两分钟再重试，异常网络下可能更久。端口占用不一定意味着已有第三方服务，固件不会通过共享端口来抢占监听器；也可显式选择手工模式。

任务要求的 redirect 为 `http://homeassistant.local:8123`，授权和换 token 使用相同值。官方 HA 实际配置流程会在这个 base 后附加 `/api/webhook/<virtual_did>`。**裸地址是否被 OAuth 服务接受、真实 code 长度及手输体验必须用用户账号实测，本次协议研究不能证明这一点。**

自动模式正常情况下无需手工取码；它临时使用 mDNS 名称，不永久修改阅读器的 DHCP 名称。遇到同名 Home Assistant、访客隔离、跨网段或 mDNS 被阻断时，不保证回跳可达。只有明确选择手工模式时，才复制地址中的 code（不含 `code=`、后面的 `&state=...`）或输入完整链接；若局域网已有 Home Assistant，回跳可能被那个服务接收，应先排除冲突。不要把密码、token、code、完整回跳链接发到聊天、写入脚本或提交 Git。取消键盘不会自动重开收件箱，可重试自动接收或重新选择手工登录。

API 2 用硬件随机数生成新安装的 UUID v4 设备标识，失败不退回交互时序；已有有效标识继续保留。state 仍按官方 `sha1("d=" + device_id)` 生成，并非每次授权的新随机 nonce。接口仍无日历时间，不能实现官方 70% 有效期主动刷新。HTTP 401 只刷新一次并重试一次，失败要求重新登录。

## 架构与内存

```
src/main.c       页面、触摸命中、二维码与控件
src/cloud.c      OAuth、家庭房间设备分页、属性控制、账号缓存、AI 表
src/spec.c       MIoT 规格 / 简体中文标签 / 公共精简缓存
src/json.c       jsmn 包装、严格 JSON 和 Unicode 解码
src/util.c       有界 UTF-8 拷贝、JSON / URL 编码、哈希和 SHA-1
src/third_party/ MIT 依赖与原始许可证
tests/           仅主机测试，不参与 ELF 构建
tools/           测试、包检查和原创图标生成工具
```

设备数组、规格、HTTP 响应和 JSON tokens 使用可失败的堆分配，避免占用 12 KB 应用任务栈。HTTP 响应上限为 256 KiB；满缓冲按可能截断处理，不把部分 JSON 当作成功。上限为 32 家庭、512 设备、每规格 40 属性 / 16 动作、每属性 16 枚举项，达到上限会标记截断。上限不是小米服务本身的限制。

同步保留家庭 / 房间 DID 归属，再查询设备详情。缓存有版本 / 身份 / 长度 / 校验保护；损坏缓存重新拉取，不信任文件中的索引和数量。恢复的账号缓存只用于浏览，不把历史在线标记当作新观测：启动时自动同步，失败后显示“待同步”并禁用控制，首页刷新会重新同步。公共 spec 缓存不带 OAuth 信息。大响应、缓存和测试产物不进状态库，也不进安装包。

## AI 工具

> **米家暂不支持 AI 调用（需要设备在线常驻，后续支持）。** 小米账号登录在设备上、由设备执行控制；云端 AI 要用这些工具，
> 得把指令发给设备、由常驻的米家应用执行，目前还没有这样的常驻应用。所以 `app.json` 声明 `"ai": false`：BoBo 云端
> 不把下面的工具提供给阶跃、小智或外部 Agent，网站「应用与连接」里不能添加米家（显示同一句说明）；设备上的应用照常可用。
> 下面的 `mcp.json` 保留给以后的常驻版本。

| 工具 | 参数 | 请求 |
|---|---|---|
| `mijia_get_props` | `did`, `siid`, `piid` | `POST /app/v2/miotspec/prop/get` |
| `mijia_set_props` | 上述参数 + JSON 原类型 `value` | `POST /app/v2/miotspec/prop/set` |
| `mijia_action` | `did`, `siid`, `aiid`, 值数组 `in` | `POST /app/v2/miotspec/action` |

三个工具要求 `access_token` 和 `sync_ready`，共享应用登录与同步提交状态；Authorization 严格为 `Bearer{{state.access_token}}`（无空格），不覆盖 Host。响应只选 `code` / `result`，不能只看 HTTP 200 就宣布控制成功。

应用将包含家庭、房间、设备名称 / DID、属性格式 / 单位 / 约束的完整记录组成简表写入 `state.devices`，控制设备优先，限制为 **1800 UTF-8 字节**（比 1800 字符更保守，适应宿主单值 4 KiB 限制）。工具描述引用 `{{state.devices}}`，但当前固件尚未展开 description 模板，**AI 自动选设备仍受平台阻塞**。人工验证工具时必须使用用户自己确认的真实 did / siid / piid；不猜测，不把示例 ID 作为真实设备调用。工具运行时 ELF 未打开，不能刷新 token；失效时提示用户打开“米家”重新登录。

## 构建

在仓库根目录运行（PowerShell）：

```powershell
& python app-sdk\build.py app-sdk\apps\mijia --target s3
& python app-sdk\build.py app-sdk\apps\mijia --target s31
& python app-sdk\apps\mijia\tools\check_package.py
```

安装目录：`dist/s3/mijia/`、`dist/s31/mijia/`。以上命令仅构建应用，无需初始化子模块，也不会烧录。自动回调另需配套 API 2 固件；本预览尚未验证真实登录或设备控制。

浮点与 64 位整数运算的编译器辅助函数（`__divdf3`、`__clzsi2` 等）从 API 6 起由固件导出（`app-sdk/host_symbols.json`），S3 / S31 都在加载时解析到固件，因此 `app.json` 声明 `"api": 6`，原先的应用内 `src/compat_fp.c` 已删除。以下为删除前的历史说明：S31 工具链的 `libgcc.a(divdf3.o / _clzsi2.o)` 含非 PIC 重定位，不能直接链接为应用 ELF。`src/compat_fp.c` 曾以应用内 PIC C 实现这两个运行时入口：binary64 除法使用精确整数长除法及余数，支持五种舍入模式和 IEEE 异常标志；CLZ 不使用查表。仅 S31 替换入口，S3 保留原 libgcc。该兼容实现为原创 v1，没有复制 LLVM / GCC / SoftFloat 实现，也不增加第三方许可证依赖；规范与 ABI 研究来源见文件头。该 PIC 兼容方案本身不依赖修改 SDK、链接选项、工具链或固件，也没有用近似浮点运算绕过构建；本轮 API 2 固件改动是另一个独立事项。`tools/test_compat.py --cross` 可复现独立大整数参考、主机浮点 / 异常标志差分、ASan / UBSan、严格 PIC 编译及双目标整包审计。

`tools/make_icon.py` 用 Pillow 生成原创黑白“房屋 + 电源”图标；不使用小米商标图形。`tools/render_ui.py` 使用本机 CJK 字体绘制测试 trace，字体不复制、不打包。

## 来源与许可

协议参考（仅照公开接口重新实现 C 客户端，不移植官方 Python 代码）：

- [Xiaomi 官方集成 v0.5.0](https://github.com/XiaoMi/ha_xiaomi_home/releases/tag/v0.5.0)，固定 commit [`75b3acb6325a3a8d295688b13904737d6738a6a5`](https://github.com/XiaoMi/ha_xiaomi_home/commit/75b3acb6325a3a8d295688b13904737d6738a6a5)。官方仓库的 [LICENSE.md](https://github.com/XiaoMi/ha_xiaomi_home/blob/75b3acb6325a3a8d295688b13904737d6738a6a5/LICENSE.md) 是限定非商业 Home Assistant 用途的定制许可，并非 MIT / Apache；本应用没有复制或移植其 Python 实现，只按公开请求 / 响应协议独立实现 C 客户端。部署和发布仍需遵守小米服务条款，不应将接口可访问等同于官方授权或背书。
- [const.py](https://github.com/XiaoMi/ha_xiaomi_home/blob/75b3acb6325a3a8d295688b13904737d6738a6a5/custom_components/xiaomi_home/miot/const.py)、[miot_cloud.py](https://github.com/XiaoMi/ha_xiaomi_home/blob/75b3acb6325a3a8d295688b13904737d6738a6a5/custom_components/xiaomi_home/miot/miot_cloud.py)、[miot_spec.py](https://github.com/XiaoMi/ha_xiaomi_home/blob/75b3acb6325a3a8d295688b13904737d6738a6a5/custom_components/xiaomi_home/miot/miot_spec.py)、[config_flow.py](https://github.com/XiaoMi/ha_xiaomi_home/blob/75b3acb6325a3a8d295688b13904737d6738a6a5/custom_components/xiaomi_home/config_flow.py)。
- 规格数据由 `https://miot-spec.org/miot-spec-v2/instance?type=<完整URN>` 与 `https://miot-spec.org/instance/v2/multiLanguage?urn=<完整URN>` 运行时取得；不是仓库附带的数据集。未主张公共服务响应具有允许再分发的开源数据许可，不批量打包或再分发云规格。
- JSON：[zserge/jsmn](https://github.com/zserge/jsmn)，MIT，保留许可证于 `src/third_party/jsmn/`。
- QR：[nayuki/QR-Code-generator](https://github.com/nayuki/QR-Code-generator)，C 版本，MIT，保留许可证于 `src/third_party/qrcodegen/`。
- SHA-1、编码辅助及图标为本应用实现，不引入其他加密库或商业素材；SHA-1 仅用于与官方 OAuth state 格式兼容，不作为凭据加密。

第三方具体版本和必要本地适配以 `src/third_party/` 中的来源记录为准。所有测试 fixture 都是合成数据。

## 已知限制 / 发布前阻塞

- 未获得真实账号测试不能宣称登录或控制通过；裸 redirect 方案待验证。
- 本轮新增硬件随机数与局域网回调 API，但尚未部署 / 实机验收。日历时间、可取消 HTTP、MCP 描述展开等能力仍缺。
- 同步 HTTP 最长可能占用当前调用约 20 秒，期间 EXIT 无法被应用及时消费；调用之间会轮询退出。
- 没有官方 HA 的 MQTT、LAN、本地设备过滤 / 修正规则和完整标准术语翻译库；部分特殊设备仅提供通用属性，标签可能回退到英文 / URN 名称。
- 对带输入参数的 MIoT action，触摸界面只说明需要参数，不猜值执行；AI 摘要及 action schema 也仅开放零输入操作（`in: []`），不臆测参数结构。
- 列表和属性数量有明确内存上限；大账号或复杂规格会截断，需要后续按实际账号规模扩展。
- 触摸步进使用 double，只允许安全整数范围内的 int64 / uint64；超出时拒绝计算和发送，改用米家 App。枚举保留原始 JSON literal，不经过该步进转换。
- 4.7 寸只做代码与主机布局检查，不连接该项目的 Plus；主机字体与真机字体不同，预览不等于真机排版验收。
- 宿主 state 是混淆存储，不等于硬件加密密钥库。退出登录不能保证 SD 介质历史数据的安全擦除。
