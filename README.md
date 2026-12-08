# BoBoOS 墨水屏固件

BoBoOS 让一块墨水屏既是离线阅读器，也是随手记事的地方：在 TF 卡里放一本 EPUB 或 TXT 就能开始读；联网后，可以下载微信读书章节、同步阅读进度，或把一段语音记成闪念胶囊。BoBo 账号和云服务用于联网功能，不是阅读本地文件的前提。本仓库只提供设备固件、[应用 SDK](app-sdk/README.md) 和本地开发工具。BoBoCloud 服务端、网页部署和托管商店的发布工具不在此源码预览内。

## 先找到你的设备

| 设备 | 构建目标 | 从哪里开始 |
| --- | --- | --- |
| Metalio E-Ink 4 · 3.97 英寸 · ESP32-S3 | `metalio_eink4` | 本仓库，PlatformIO |
| Metalio E-Ink 4 Plus · 4.7 英寸 · ESP32-S31 | `metalio_eink4plus` | 本仓库，PlatformIO；工具链与上一行不同 |
| 墨云芯 · 思澈 SF32LB57 | `project-ab` | 配套仓 `bobo-sifli` 的 README 和 `tools/build-unified.ps1` |

**版本状态：2.5.7（build 215）源码集成预览，不是刷机包。** 本次以 Metalio Plus 的出货版 b215 为基线，合入乐鑫与思澈共用的应用入口。FreeInk SDK 版本由本提交的 `freeink-sdk` 子模块锁定；运行 `git ls-tree HEAD freeink-sdk` 可查看完整提交号。Plus 保留锁屏后的 30 分钟待机窗口、到期的电池关机／USB 供电分流，以及跨深睡的电量记录。相同版本号不代表它是先前发布的 Plus 镜像；旧版构建记录也不能代替本次三板编译或真机验收。简书 Y1 和两款 E39P1 有独立内测线，不在本表的验收范围里。不要仅凭屏幕尺寸、版本号或芯片名互刷镜像。具体验证项和结果记录方式见[设备预览版验证清单](docs/testing/developer-preview.md)。

## 构建 Metalio 固件

需要 Git、Python（建议与 CI 相同的 3.13）和 [pioarduino](https://github.com/pioarduino/platformio-core) 版 PlatformIO Core。以下命令从本仓库根目录运行，不会连接或写入设备。建议在独立 Python 虚拟环境中安装构建工具。

```sh
git submodule update --init --recursive
python -m pip install "pioarduino==6.1.19" -r requirements.txt
```

`freeink-sdk` 是固定提交的子模块。仓库采用并列布局：`bobo-firmware.git` 和 BoBo 使用的 `freeink-sdk.git` 放在同一命名空间下。请通过 Git 克隆而不是下载源码 ZIP；若缺少 SDK 提交，检查该配套仓的地址和读取权限，**不要**使用 `git submodule update --remote` 或改用 SDK 的最新 `main`。

第一次构建需要下载工具链和依赖。Plus 还通过 ESP-IDF Component Manager 解析组件；只有锁文件或从别处复制的 `managed_components` 目录，不保证能离线配置。Windows 请在新建的环境中安装工具，不要直接搬动旧的 Python 虚拟环境。

两个 Metalio 目标使用不同代的 ESP 工具链。构建两者时，要给它们不同的 PlatformIO Core 目录，避免框架相互覆盖。例如在 PowerShell 中：

```powershell
$env:PLATFORMIO_CORE_DIR = "$HOME/.platformio-bobo-s3"
pio run -e metalio_eink4

$env:PLATFORMIO_CORE_DIR = "$HOME/.platformio-bobo-s31"
pio run -e metalio_eink4plus
```

在 Linux/macOS shell 中可把环境变量写在各条命令前，如 `PLATFORMIO_CORE_DIR="$HOME/.platformio-bobo-s3" pio run -e metalio_eink4`。平台版本和编译选项以 [`platformio.ini`](platformio.ini) 为准。默认的应用镜像是 `.pio/build/<目标>/firmware.bin`；它不是可在任意地址写入的整机镜像。

### 设备端云地址（可选）

默认构建不连接 BoBo 自营服务。要连接兼容的自托管服务，把本仓的 [`.env.example`](.env.example) 复制为根目录 `.env`，仅设置 `BOBO_CLOUD_URL`，例如 `https://reader.example.invalid:8443`（示意域名）。地址只接受 HTTPS 源站，不带账号、路径或查询参数。PlatformIO 也可用 `BOBO_DEVICE_ENV_FILE` 指定另一个文件；显式指定不存在或非法的文件会终止构建。思澈构建应从板仓用 `-EnvFile` 显式传入设备配置，不会自动从锁定源码旁查找 `.env`。

该地址在编译时写入固件，**不是秘密，也不是运行时切换账号的设置**。不要传服务端 `.env`、数据库口令、签名密钥、服务商 API key 或设备令牌。改域名或端口会切换设备的云身份；测试不同部署请使用独立测试设备或干净的数据卡，以免混用本地应用缓存。设备上的 OPDS、KOReader 和第三方账号仍按各自设置使用。没有 BoBo 云也不影响本地阅读和局域网传书。

## 改共享功能，还是做应用？

- **改固件**：阅读器、书库、事项和应用行为主要在 [`src/`](src/) 和 [`lib/`](lib/)。两个平台入口都调用 [`src/app/SharedApp.h`](src/app/SharedApp.h) 的应用层步骤。新增后台任务不要只接在乐鑫的 `loop()` 里。改完共享代码后，也要在 `bobo-sifli` 更新 `app/fwsrc.lock`，按它的 README 验证思澈目标；思澈不需要再给共享快照叠补丁。
- **做应用**：不必重新编固件。请从[应用 SDK 入口](app-sdk/README.md)选择快速上手、应用规范、示例及本地模拟器的构建说明。应用能调用哪些能力取决于机型和固件 API 版本。
- **了解设备功能**：[微信读书](docs/weread-app.md) · [局域网传书](docs/webserver.md) · [SD 卡字体](docs/sd-card-fonts.md) · [今日页和事项](docs/today-home.md)。

## 贡献、许可与致谢

改动和问题报告请走 [BoBoOS 贡献指南](CONTRIBUTING.md)；涉及凭据、个人数据或漏洞的报告，请使用[安全报告渠道](SECURITY.md)，不要附在公开议题里。

本仓库的 BoBoOS 原创代码以 MPL-2.0 发布，见 [LICENSE](LICENSE)；上游 CrossPoint Reader 的 MIT 原件见 [licenses/MIT-CrossPoint-Reader.txt](licenses/MIT-CrossPoint-Reader.txt)。随源码提供或在构建时链接的库、字体和厂商组件各有自己的许可，见 [NOTICE.md](NOTICE.md) 及相应组件随附的文件。根许可证不是整机镜像的统一分发许可。

- 感谢 [CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader) 的作者和贡献者。BoBoOS 的阅读器由该项目发展而来，沿用了 EPUB 阅读、文件传输和设置等基础实现；原作者的版权声明保留在许可证和相应源码中。
- 感谢 [FreeInk SDK](https://github.com/Free-Ink/freeink-sdk) 的维护者与社区提供墨水屏硬件支持，也感谢字体、排版和图形库的贡献者。第三方组件的完整归属以各自随附声明为准。
