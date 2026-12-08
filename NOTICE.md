# 第三方组件与许可说明

本仓库的 BoBoOS 原创代码与改动以 MPL-2.0 发布，见根目录的 [`LICENSE`](LICENSE)。上游 CrossPoint Reader 的 MIT 原件保留在 [`licenses/MIT-CrossPoint-Reader.txt`](licenses/MIT-CrossPoint-Reader.txt)，版权声明保持不变；派生自它的文件仍受 MIT 约束。

仓库和固件里还包含下面这些第三方组件。它们的著作权归各自作者，按各自的许可使用和分发。本文件只记录在仓库里能核实的内容：许可文件、文件头和来源说明。标了「待核对」的条目，是仓库里找不到完整的许可文本，或者需要项目所有者来做判断的，对外发布前请对照上游确认。各表的「义务与备注」一栏是摘要，不是法律意见。

**源码发布范围：** 根许可证（MPL-2.0）不替第三方数据或图片授权。[素材、表与波形的随附说明](docs/legal/source-assets.txt) 按锁定版本列出可随源码提供的许可原件，以及仍应排除的输入和派生物。下列组件的许可不等于含它们的整包或固件镜像已放行。

## 各类许可要做什么

| 许可 | 分发时的主要义务 |
|---|---|
| MIT、ISC | 保留版权声明和许可文本 |
| BSD-3-Clause | 同上。二进制分发时要在文档或随附材料里重现声明、条件和免责声明；不得用作者名为衍生产品背书 |
| Apache-2.0 | 保留许可和版权声明，附带上游的 NOTICE 文件（如有）；标明改过的文件 |
| OFL-1.1（字体） | 随字体附上版权声明和许可；修改版不能使用保留字体名称（Reserved Font Name）；字体不能单独售卖 |
| LGPL-3.0、GPL | 见第 5 节和第 6 节，需要项目所有者确认 |
| CC0、Unlicense、MIT-0 | 没有附加义务 |

## 1. 编进固件的第三方代码（`lib/`、`components/`）

| 组件 | 位置 | 许可证 | 来源 | 义务与备注 |
|---|---|---|---|---|
| Lua 5.5.1 | `lib/BoboLua/lua/` | MIT | [lua.org](https://www.lua.org/) 的官方发布包，未修改 | 版权归 Lua.org, PUC-Rio；`lua/LICENSE` 里有来源、SHA-256 和许可全文 |
| libopus 1.5.2（定点子集：SILK 编码、SILK + CELT 解码） | `lib/opus/` | BSD-3-Clause | [Xiph.Org libopus](https://gitlab.xiph.org/xiph/opus)，由脚本裁剪生成 | 分发二进制时重现 `COPYING`；`COPYING` 还列出了 Opus 的免版税专利许可（Xiph.Org、Microsoft、Broadcom） |
| expat 2.7.3 | `lib/expat/` | MIT | [libexpat](https://libexpat.github.io/) | 目录里没有单独的许可文件，MIT 全文在各源文件头部；分发时保留 |
| miniz（只用了 tinfl 解压部分） | `lib/miniz/third_party/miniz.c`、`miniz.h` | MIT | [miniz](https://github.com/richgel999/miniz) | 版权声明在文件头（RAD Game Tools、Valve Software、Rich Geldreich、Martin Raiber）。本仓库做了裁剪和符号改名，见 `lib/miniz/src/MinizConfig.h` |
| uzlib 2.9.8 | `lib/uzlib/` | zlib 式宽松许可，全文在源文件头 | [pfalcon/uzlib](https://github.com/pfalcon/uzlib) | 不得声称是原作；改过的版本要标明；不得删掉声明 |
| minibidi（Unicode 双向算法 UAX #9） | `lib/MiniBidi/minibidi.c`、`minibidi.h` | MIT | Ahmad Khalifa（arabeyes.org）原作，[mintty](https://github.com/mintty/mintty) 的修改版（Thomas Wolff） | 文件头写明 MIT，仓库里没有单独的许可文件。字符数据表见第 8 节 |
| QRCode 0.0.1 | `lib/QRCode/` | MIT | [ricmoo/QRCode](https://github.com/ricmoo/QRCode) | `LICENSE.txt`；唯一的改动见该目录的 `README.md` |
| elf_loader 1.3.5 | `lib/elf_loader/` | Apache-2.0 | [esp-iot-solution](https://github.com/espressif/esp-iot-solution) 的 `components/elf_loader` | `LICENSE`；裁剪和改动见该目录的 `README.md` |
| ESP-IDF v5.5.5 的 USB 主机协议栈 | `lib/UsbHostIdf/` | Apache-2.0 | [esp-idf](https://github.com/espressif/esp-idf) 的 `components/usb`，未修改 | `LICENSE` |
| 4G 模块驱动：iot_eth 0.1.0、uart-uhci 0.2.2、uart-eth-modem 0.6.1 | `lib/Cellular/` | Apache-2.0；uart-eth-modem 另含厂商的修改，MIT（Copyright 2026 CloudZao） | espressif/iot_eth、[78/uart-uhci](https://github.com/78/uart-uhci)、[78/uart-eth-modem](https://github.com/78/uart-eth-modem) | 各子目录自带许可文件；改动清单在 `lib/Cellular/NOTICE` |
| TinyUSB | `components/arduino_tinyusb/tinyusb/` | MIT | [hathach/tinyusb](https://github.com/hathach/tinyusb)，commit `b80f1c10` | `tinyusb/LICENSE`。同一组件里的 `include/tusb_config.h` 也是 MIT（文件头）；`CMakeLists.txt`、`Kconfig.projbuild` 来自 [esp32-arduino-lib-builder](https://github.com/espressif/esp32-arduino-lib-builder)，Apache-2.0（待核对） |
| HTML 实体表 | `lib/Epub/Epub/htmlEntities.{cpp,h}` | 未放行 | 两个文件头均指向 [atomic14 原表（固定提交）](https://github.com/atomic14/diy-esp32-epub-reader/blob/2c2f57fdd7e2a788d14a0bcb26b9e845a47aac42/lib/Epub/RubbishHtmlParser/htmlEntities.cpp)；本仓改写了查找实现和条目 | 已随附[上游项目 MIT 全文](docs/legal/ATOMIC14-MIT.txt)；原表未单列输入数据来源，项目声明不等于独立权属证明。见随附说明 |

## 2. 应用里的第三方代码（`app-sdk/`）

这些代码编进的是应用自己的 `app.elf`，不在 `firmware.bin` 里。按 [`app-sdk/GUIDE.md`](app-sdk/GUIDE.md) 的约定，它们放在各应用的 `src/third_party/` 下，并自带许可和来源说明。

| 组件 | 位置 | 许可证 | 来源 | 义务与备注 |
|---|---|---|---|---|
| jsmn 1.1.0 | `app-sdk/apps/mijia/src/third_party/jsmn/` | MIT | [zserge/jsmn](https://github.com/zserge/jsmn) | `LICENSE`、`UPSTREAM.txt` |
| QR Code generator 1.8.0 | `app-sdk/apps/mijia/src/third_party/qrcodegen/` | MIT | [Project Nayuki](https://www.nayuki.io/page/qr-code-generator-library) | `LICENSE`、`UPSTREAM.txt` |
| dr_flac 0.13.4（dr_libs） | `app-sdk/apps/music/src/third_party/dr_libs/` | Public Domain（Unlicense）或 MIT-0，任选 | [mackron/dr_libs](https://github.com/mackron/dr_libs) | `LICENSE`、`UPSTREAM.txt` |
| minimp3 | `app-sdk/apps/music/src/third_party/minimp3/` | CC0-1.0 | [lieff/minimp3](https://github.com/lieff/minimp3) | `LICENSE`、`UPSTREAM.txt` |

轻应用开发模拟器以源码提供，本预览不分发预编译的 WebAssembly 包。自行构建并分发时，应保留所用 Lua 的许可；如包含 BoBo 宋体，还须随附其 OFL 文本（见第 3 节）。开发入口见 [应用 SDK](app-sdk/README.md)。

## 3. 字体

| 字体 | 位置 | 许可证 | 来源 | 义务与备注 |
|---|---|---|---|---|
| BoBo 宋体（BoBo Serif SC）基础字库 | `assets/fonts/BoBoSerifSC-Base.ttf`，编进固件的系统字体；由它渲染的数字点阵在 `lib/EpdFont/builtinFonts/bobo_digits_*.h` | OFL-1.1 | 思源宋体（Source Han Serif SC）2.003 的修改版，Copyright 2017-2022 Adobe（随附 OFL 文本） | 上游在 OFL 里保留了字体名 Source，所以这里的字重都改名为 BoBo Serif SC。`OFL.txt` 随字体分发；改动清单在 `UPSTREAM.txt` |
| Noto Sans | `lib/EpdFont/builtinFonts/source/NotoSans/` | OFL-1.1 | The Noto Project Authors | `OFL.txt` |
| OpenDyslexic | `lib/EpdFont/builtinFonts/source/OpenDyslexic/` | OFL-1.1，保留字体名 OpenDyslexic | Abbie Gonzalez | `OFL.txt`；不要给改过的版本用这个名字 |
| Noto Sans SC 2.004 | `lib/EpdFont/builtinFonts/source/NotoSansSC/`（只提交了许可和出处） | OFL-1.1 | [noto-cjk](https://github.com/notofonts/noto-cjk) 的 Sans2.004，Copyright 2014-2021 Adobe | `UPSTREAM.txt` 说明当前构建不使用它，只是 `scripts/generate_digit_fonts.py` 仍然固定这个来源 |
| PubSans 测试字体和 EPUB 中的字体子集 | `test/publisher_font/fixtures/` | Bitstream Vera / Arev 等条款，非 OFL | `make_fixture.py` 使用 SDK 的 DejaVu Sans | 纯固件源码包也须带 [DejaVu 许可全文](docs/legal/DEJAVU-LICENSE.txt)；见随附说明 |
| 云端字体库和 TF 卡上的系统字体 | 不在仓库里，由设备从 BoBo 云端下载 | 见右 | 见右 | 其中「BoBo 宋体」的标准版、完整版同样是思源宋体的修改版（OFL-1.1）。字体库里其他字体的许可以各自上游为准，**待核对** |

## 4. 图标

| 组件 | 位置 | 许可证 | 来源 | 义务与备注 |
|---|---|---|---|---|
| Lucide | `assets/icons/lucide/`（`layout-grid.svg`，0.468.0）；`src/components/icons/lucide-static/`（lucide-static 1.77.0 的 `music.svg`、`podcast.svg`） | ISC；其中源自 Feather 的部分为 MIT | [lucide.dev](https://lucide.dev) | 两处都附了 `LICENSE`。`src/components/icons/` 里由 `scripts/generate_ui_icons.py` 等脚本生成的图标头文件，是把 Lucide 的 SVG 渲染成的位图，SVG 取自子模块 `freeink-sdk` 里的 Lucide |

底部标签栏图标（`src/components/icons/tabIcons.h`，由 `scripts/generate_tab_icons.py` 生成）是本项目自己画的。

## 5. 子模块 `freeink-sdk`（独立仓库）

`freeink-sdk/` 是独立的 Git 子模块。硬件 SDK 派生自 [Free-Ink/freeink-sdk](https://github.com/Free-Ink/freeink-sdk)；构建本固件应从与固件仓库并列的 `../freeink-sdk.git` 取出本提交记录的版本，不以原项目分支替代。SDK 的许可及归属以该版本自带的 `LICENSE` 和 `NOTICE` 为准。按这两个文件：

- 整体是 MIT，Copyright (c) 2026 FreeInk；部分代码派生自 OpenX4 E-Paper Community SDK（MIT）。
- **例外：`libs/display/epdiy` 是 LGPL-3.0**（Free-Ink/epdiy 的 `esp32s31` 分支，基于 EPDiy 2.1.3，含 Metalio E-Ink 4 Plus 厂商的 ESP32-S31 移植）。其中只有 `my_gray8_gc16.h`、`my_gray8_gl16.h` 两个表在文件头明确标了 Apache-2.0；保留头注、`src/waveforms/LICENSE.gray8` 和 `licenses/Apache-2.0.txt`。`my_waveform_{du,gc,gl}.h` 按厂商的 MIT 许可（`licenses/Metalio-MIT.txt`）分发，厂商合作开发者已确认可随源码和固件分发。各素材的来源和条款见[随附说明](docs/legal/source-assets.txt)。
- 它还带着自己的第三方代码（expat、miniz、pngle、连字模式、FreeType、stb_truetype，以及 Lucide 的嵌套子模块等），清单在它的 `NOTICE` 和各目录的许可文件里。

**对固件分发的含义。** 4.7 寸的 `firmware.bin` 把 EPDiy 静态链接进了同一个可执行文件，而本仓库以 MPL-2.0 发布。MPL-2.0 允许与其他许可的代码组成较大作品（第 3.3 条），两者不矛盾；但这样得到的固件作为整体不能只按 MPL-2.0 对待：分发 4.7 寸固件的二进制时，还要满足 LGPL-3.0 对「把库合并进应用程序」的要求，主要是随二进制提供这个库对应的源码和许可文本，并让接收者能够用修改过的 EPDiy 重新链接出固件（LGPL-3.0 第 4 条）。公开全部源码和构建脚本通常是满足这些条件的方式。是否已经满足、发布包里还要附什么，**由项目所有者确认**。3.97 寸的固件不链接 EPDiy。

## 6. 构建时下载的依赖（不在仓库里）

下面这些库不随仓库分发。构建时 PlatformIO 按 [`platformio.ini`](platformio.ini) 的 `lib_deps` 和平台定义下载它们，并编进固件。这里只列名字、版本和仓库里能看出来的信息；许可以各自上游为准。

| 依赖 | 版本 | 许可 | 备注 |
|---|---|---|---|
| ArduinoJson | 7.4.2 | MIT | |
| SdFat | 2.3.1 | MIT | 构建时由 `scripts/patch_sdfat.py` 打补丁，补丁在 `scripts/sdfat_patches/` |
| links2004/WebSockets | 2.7.3 | LGPL-2.1-or-later；内含另行许可的组件 | 分发时保留库和内含组件各自的声明，并核对实际链接内容。 |
| bitbank2/PNGdec | 1.1.6 | 待核对 | |
| bitbank2/JPEGDEC | 固定提交 `86282979` | 待核对 | 构建时由 `scripts/patch_jpegdec.py` 打补丁，补丁在 `scripts/jpegdec_patches/` |
| Arduino-wolfSSL | 5.7.2 | **GPL 系许可，待核对** | 3.97 寸的 HTTPS 用它；`scripts/patch_wolfssl.py` 在构建时打补丁 |
| pioarduino 平台、Arduino-ESP32 核心、ESP-IDF 及其组件 | 见 `platformio.ini` | 以各自上游为准 | 包括 mbedTLS、lwIP、FreeRTOS、mdns、esp_websocket_client 等；3.97 寸的回声消除用预编译核心里的 esp-sr |

**wolfSSL 需要项目所有者确认。** wolfSSL 以 GPL 许可证发布（另售商业许可；具体条款以随库的 `COPYING` 为准）。GPL 代码被静态链接进固件，分发的 `firmware.bin` 作为整体就要按 GPL 的条款提供对应的源码。本仓库自己的源码是开放的，但这些第三方库的源码要靠 PlatformIO 从各自的上游获取。发布固件二进制时是否需要同时提供这些库的源码或获取方式，请项目所有者确认。4.7 寸的 HTTPS 走 ESP-IDF 的 mbedTLS，不链接 wolfSSL。

## 7. 第三方服务的客户端

| 组件 | 位置 | 许可证 | 义务与备注 |
|---|---|---|---|
| 微信读书客户端 | `lib/WeReadWebApi/`、`src/activities/weread/`、`app-sdk/apps/weread-skill/` | 本仓库自己的代码，随仓库按 MPL-2.0 发布 | 它是第三方服务的客户端，调用微信读书（腾讯）的网页版和客户端接口，与腾讯没有关系；「微信读书」是腾讯的商标。这些接口能不能这样用、阅读时长上报等功能是否合规，**由项目所有者确认** |
| 其他服务的客户端 | AI 对话：`src/ai/`（小智等）；米家：`app-sdk/apps/mijia/`；麦当劳、瑞幸咖啡、高德等：`app-sdk/apps/`、`app-sdk/examples/` | 同上 | 各服务的名称和商标归各自的所有者；依赖的服务条款由使用者和应用开发者自行确认 |

## 8. 数据表和素材

| 内容 | 位置 | 来源 | 备注 |
|---|---|---|---|
| Unicode 字符数据派生表 | `lib/MiniBidi/bidiclasses.t`、`bidi_pairs.t`；`lib/Utf8/Utf8ComposeTable.h`（由 Python 的 `unicodedata` 生成） | Unicode 字符数据库 | 未放行：三份表的版本证据不同。MiniBidi 实现的 MIT 不代替数据条款；按各自输入版本补 Unicode 版权及许可全文 |
| GBK / GB18030 到 Unicode 的映射表 | `lib/Txt/GbkTable.h` | `scripts/gen_gbk_table.py` 从 Python 的 gb18030 编解码表生成 | 未放行：缺生成时的解释器、映射输入版本及其适用许可；不因可重生成就按 MIT 或 Unicode 许可分发 |
| CA 根证书 | `lib/WeReadWebApi/src/WeReadTlsRoots.h` | 节选自 Mozilla 的 CA 证书包 | 证书本身是公开数据；文件头的说明为准 |
| 品牌图片、壁纸原图和宠物素材 | `src/images/bobo/`、`assets/pet/`、`docs/brand/` | 有供图、绘制及转换记录，未见逐组权利人授权 | 未放行：原图、裁剪/矢量图及生成的位图数组都须有依据；取得权利人可公开分发及改编的说明，或整组排除/替换。图标许可不延及这些素材 |

## 9. 需要项目所有者确认的事项

对外发布之前，下面几项需要有人拍板，本文件不替所有者下结论：

1. **EPDiy（LGPL-3.0）**静态链接进 4.7 寸固件，分发时要满足的条件（第 5 节）。
2. **wolfSSL（GPL 系）**静态链接进 3.97 寸固件，对固件二进制的分发有什么要求（第 6 节）。
3. HTML 实体表已补上游项目 MIT 声明，输入数据来源仍待核实；第 6 节里 PNGdec 和 JPEGDEC 的条款也须按实际采用的版本核对。
4. **微信读书客户端**的接口使用和功能合规（第 7 节）。
5. 云端字体库里上架的每个字体的许可（第 3 节）。
6. 品牌、壁纸、宠物的原件与派生物，以及 Unicode/GB 等生成表的分发依据（第 8 节）。
7. 面板专用波形须逐表核对：SDK 内的源码表与板仓外部波形/读取库分别处理（第 5 节及[随附说明](docs/legal/source-assets.txt)）。

改动了上面任何一项（新增第三方库、换字体、换图标来源）时，请同时更新本文件。
