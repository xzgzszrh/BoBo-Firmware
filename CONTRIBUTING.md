# 参与贡献

感谢你愿意改进 BoBoOS。本文说明怎么报告问题、怎么提交改动、提交之前要检查什么。

第一次构建可以从[开发环境](docs/contributing/getting-started.md)开始，了解代码布局见[架构概览](docs/contributing/architecture.md)。第三方组件的归属和分发注意事项见 [NOTICE.md](NOTICE.md)。

## 报告问题

- 先搜索本仓库已有的议题。报告故障时请在模板中选择板型，附固件版本、构建号（自编译时附提交号和环境名）、复现步骤、预期和实际表现。
- 日志或截图先去除账号、Wi-Fi 信息、设备标识、登录二维码及令牌。安全问题请走[私密报告](SECURITY.md)，不要在公开议题或 PR 里附细节。
- 提议新功能时，请说明用户场景、适用设备以及对内存、闪存和续航的影响。应用平台已能做到的功能，优先考虑作为应用实现。

## 提交改动

### 准备

1. 克隆 BoBoOS 固件仓库，运行 `git submodule update --init --recursive`。若从自己的 fork 检出，需确保相对地址 `../freeink-sdk.git` 指向含固定提交的配套 SDK；不要改用某个分支的最新版本。
2. 从 `main` 拉一个分支，一个拉取请求只做一件事。分支命名：
   - `feature/<简述>`：新功能
   - `fix/<议题号>-<简述>`：修问题
   - `refactor/<组件>`：重构
   - `docs/<主题>`：文档
3. 可选：启用仓库自带的提交钩子，提交前自动格式化：`git config core.hooksPath .githooks`（需要 Bash 和 clang-format 21）。

### 提交说明

一行摘要，加一段正文：

```text
<范围>: <改了什么>

<为什么改>
<怎么验证的>
```

- 摘要要让人在一行里看懂改的是哪里、改了什么，例如 `wifi picker: join timeouts per platform`。也接受 `<类型>: <摘要>` 的写法，类型取 `feat`、`fix`、`refactor`、`docs`、`test`、`chore`、`perf`。
- 正文写原因和验证：编了哪些环境、跑了哪些测试、上板的结果、`firmware.bin` 大小和静态内部 RAM 的变化。真机没测就写没测。
- 不要在提交里给 AI 工具加 `Co-authored-by`、`generated-by` 之类的尾注。是否借助了 AI 工具，在拉取请求模板里如实回答。

### 拉取请求

- 目标分支是 `main`。
- **标题必须是 `<类型>: <摘要>`**（例如 `fix: avoid crash when opening malformed epub`）。仓库的标题检查会拦下不符合的标题，类型见上一节。
- 按模板列出测试方法、实测板型，以及未验证的部分。
- 改动可能影响另一块板子的，在描述里列出来（见下一节）。

## 提交前的检查

### 格式

```sh
./bin/clang-format-fix -g
```

只格式化改动过的 C/C++ 文件，需要 clang-format 21。

### 主机测试

不接板子就能跑的测试有两类，后一类需要 POSIX shell：

```sh
# CMake + GoogleTest 的套件，首次配置时会下载 googletest v1.17.0
cmake -S test -B build/test
cmake --build build/test
ctest --test-dir build/test --output-on-failure -j

# 各目录自带的独立套件：直接用 c++ 编译，不依赖固件头文件和 PlatformIO
sh test/s4_buttons/run.sh
```

测试都在 `test/` 下，说明见 [`test/README`](test/README)。改动涉及哪个模块，就跑对应的套件；修了问题的话，最好先补一个能复现它的测试。

### 编译两块板子

```sh
PLATFORMIO_CORE_DIR="$HOME/.platformio-s3" pio run -e metalio_eink4
PLATFORMIO_CORE_DIR="$HOME/.platformio-s31" pio run -e metalio_eink4plus
```

对固件的任何改动，两个环境都要能编译通过（构建方法见 [`README.md`](README.md)）。手头只有 3.97 寸的开发板时，至少编过 `metalio_eink4`，并在拉取请求里列出可能影响 4.7 寸的改动。

### 静态检查

```sh
PLATFORMIO_CORE_DIR="$HOME/.platformio-s3" pio check -e metalio_eink4 --fail-on-defect low --fail-on-defect medium --fail-on-defect high
```

### 不要提交生成文件

界面字符串表（`lib/I18n/I18nKeys.h`、`I18nStrings.h`、`I18nStrings.cpp`）、`*.generated.h`、`platformio.local.ini` 等文件在构建时生成，或者只对本机有效，已经写在 `.gitignore` 里。提交前看一眼 `git status`。

## 改共享代码时的要求

### 硬件抽象层（`lib/bobo-hal`）

让同一份应用代码能跑在 ESP32 和思澈（SiFli）两个平台上的，是 `lib/bobo-hal` 这一层抽象：接口只有一份，每个平台一个后端，由构建选择。它的前提是**不带来开销**，所以改它、或者改它包着的调用时，要守下面几条（全文见 [`lib/bobo-hal/README.md`](lib/bobo-hal/README.md)）：

- 后端在编译期选择，不用虚函数、函数指针表和 `std::function`。
- ESP32 的包装函数是 `inline __attribute__((always_inline))` 的一行代码，编译出来的指令要和它替代的 FreeRTOS、heap_caps 调用一致，IRAM 里的代码也一样。
- 类型、标志和常量直接用原生类型。
- 包装函数自己不分配内存、不拷贝、不加锁。

**门槛。** 这类改动的验收标准是：改动前后，两块板的 `firmware.bin` 大小和静态内部 RAM 不变，被改到的热点路径的指令不变。维护者会比较改动前后的构建，提交说明里请写上你量到的结果。

### 其它约定

固件通过 HAL 访问硬件，界面文字使用 `tr()`，活动在 `onExit()` 释放持有的资源，布局用 `UiDensity.h` 适配屏幕尺寸。参见[架构说明](docs/contributing/architecture.md)和[触控与界面开发](docs/contributing/touch-and-ui.md)。

## 持续集成

[固件 CI](.github/workflows/ci.yml) 对 `main` 的推送和以 `main` 为目标的 PR 检查变更的固件源码格式、运行 cppcheck 和主机单元测试，并在独立运行器中分别构建 `metalio_eink4` 和 `metalio_eink4plus`。CI 的产物用于验证这个提交，不是正式发行包；它不会发布固件或字体。[PR 标题检查](.github/workflows/pr-formatting-check.yml) 只读取 PR 元数据。

## 交流

讨论对事不对人：直截了当，保持技术性，尊重对方，默认对方出于好意。
