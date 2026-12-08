# 快速上手：10 分钟把第一个应用装到设备上

规则先看一眼：[`spec.md`](spec.md)（《BoBo 应用规范 v1》：包结构、app.json、API 等级、界面、审核、安全）。

本页讲「应用」（ELF、ui.json）。还没选路线时先看 [development.md](development.md)；写轻应用（Lua）看 [lua-apps.md](lua-apps.md)。

命令里的 `bobo` 是 SDK 根目录的 `bobo.cmd`（Windows）/ `bobo`（macOS、Linux），等于 `python <SDK>/tools/bobo.py`。
把 SDK 目录加入 PATH 后在任何目录都能用；在固件仓库里是 `app-sdk/bobo.cmd`。

## 1. 准备环境

```
python --version                        # 3.9 或更新
python -m pip install pyserial          # USB 推送需要；只用 TF 卡或网页导入时可以不装
python -m pip install pillow            # 可选：图标缩放更好
bobo doctor --no-device                 # 检查 Python 与工具链，缺什么会告诉你怎么装
```

只有 **ELF 应用**（C 语言）需要编译器：`xtensa-esp32s3-elf-gcc`（3.97 寸，ESP32-S3）和 `riscv32-esp-elf-gcc`
15 或更新（4.7 寸 Plus，ESP32-S31）。用 ESP-IDF 的工具安装器或 PlatformIO（pioarduino 平台）装好后，把两个 `bin`
目录放进 PATH，或设置 `BOBO_TOOLCHAIN_S3` / `BOBO_TOOLCHAIN_S31`。**ui.json 应用不需要编译器。**

## 2. 新建

```
bobo new hello            # ELF 应用：app.json + src/main.c + icon.png
bobo new hello-ui --ui    # ui.json 应用：app.json + ui.json + icon.png（不写代码）
```

`hello-ui` 模板只用 BoBo 内置的只读工具（`bobo.weather_get`、`bobo.places_list`），不需要 `mcp.json`、不需要在网站添加，
装上就能运行（需要 API 6 的固件；设备已登录 BoBo 账号）。

## 3. 装到设备上（三选一）

| 方式 | 命令 / 操作 | 适合 |
|---|---|---|
| USB 推送 | 设备打开 **设置 › 系统 › 开发者模式**，USB 连电脑；`cd hello` → `bobo push --run` | 开发循环（改代码、看日志、截图） |
| TF 卡导入 | `bobo pack` → `bobo import --sd E:`（TF 卡所在盘符）→ 设备 **应用商店 › 导入** → 安装 | 没有 USB 数据线、给别人的设备装 |
| 网页导入 | 设备 **应用商店 › 导入 › 网页导入 › 开启**，屏幕上显示地址和二维码 → `bobo import --to 192.168.1.23`，或用浏览器打开地址拖入 zip → 在设备上点安装 | 同一 Wi-Fi 下无线安装 |

导入前设备会做和商店上传相同的检查（本机型的 ELF、API 等级、大小、文件规则），不能装的包会写明原因；
本地导入的应用在启动器上有「本地」角标，长按图标或在「应用信息」里卸载。详见 `recipes/local-import.md`。

USB 推送后：

```
bobo shot -o hello.png        # 截图（就是用户看到的样子），打开看一眼
bobo tap 240 300              # 点模板里的按钮（坐标是截图里的像素）
bobo logs --seconds 5         # bobo_log 的输出：  12.345 hello: tap 1
bobo stop                     # 让 app_main 返回：显示返回值和剩余栈
```

改代码后再 `bobo push --run`：旧进程先退出，`state.json` 和 `user/` 保留。

## 4. 检查与打包

```
bobo check
bobo pack
```

包写入应用的 `dist/`。安装步骤见[本地导入](recipes/local-import.md)。

## 5. 出错时

- 构建失败：看 `errors.md`，常见的是调用了固件没有导出的函数（`undefined reference`）
  或 `app.json` 的 `"api"` 太低（构建会告诉你该写几）。
- 导入时「不能装」：屏幕上的原因与 `bobo check` 的问题代码一一对应。
- 设备重启了：`bobo crash --symbolize`，直接给出崩溃的文件和行号（见 `recipes/debug-crash.md`）。
- 找不到设备：`bobo doctor`。

## 6. 两块屏都要看

3.97 寸逻辑分辨率 480×800，Plus 684×1216。尺寸用 `px()` 按宽度缩放（模板里有），在两种设备上各截一张图。
完成标准见 `spec.md` §12.3。
