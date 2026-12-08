# 应用（ELF 与 ui.json）

「应用」有两种写法：用 C 写、按芯片编译的 **ELF 应用**，和不写代码、由系统绘制的 **ui.json 应用**。
两者可以都带 `mcp.json`，把工具放到 BoBo 云端，给设备界面和 AI 语音助手共用。
和轻应用怎么选，见 [development.md](development.md)。规则以 [spec.md](spec.md) 为准。

## 入门

### 准备

```
python --version                  # 3.9 或更新
python -m pip install pyserial    # USB 推送需要
bobo doctor --no-device           # 检查 Python 与工具链，缺什么会告诉你怎么装
```

- **ui.json 应用**不需要编译器。
- **ELF 应用**需要两套编译器：`xtensa-esp32s3-elf-gcc`（3.97 寸，ESP32-S3）和 `riscv32-esp-elf-gcc` 15 或更新
  （4.7 寸 Plus，ESP32-S31）。放进 PATH，或设置 `BOBO_TOOLCHAIN_S3` / `BOBO_TOOLCHAIN_S31` 指向它们的 `bin` 目录。

完整的环境准备见 [quickstart.md](quickstart.md)。

### 新建

```
bobo new my-notes          # ELF 应用：app.json + src/main.c + icon.png
bobo new my-places --ui    # ui.json 应用：app.json + ui.json + icon.png
```

`--ui` 模板只用 BoBo 内置的只读工具（天气、我的地址），不需要 `mcp.json`，装上就能运行。

## 教程

### ELF 应用

1. 入口是 `int app_main(int argc, char *argv[])`。循环里 `bobo_wait_event` 等事件，画完 `bobo_refresh`。
2. 首屏和 `BOBO_EV_REDRAW` 之后用 `BOBO_REFRESH_HALF`，其余用 `FAST`，不要用 `FULL`。
3. 尺寸从 `bobo_screen_width()/height()` 取，按 `px(n) = width > 600 ? n*5/4 : n` 缩放。
4. 栈只有 12 KB：大缓冲用 `static` 或 `malloc`。收到 `BOBO_EV_EXIT` 后 3 秒内返回。
5. 只能调用固件导出的符号，构建时会检查。`app.json` 的 `api` 由 `build.py` 告诉你该写几。

逐步说明：[recipes/elf-app.md](recipes/elf-app.md)；界面和宿主接口的细节：[GUIDE.md](../GUIDE.md) 第 3 到第 7 节。

### ui.json 应用

1. 先写 `mcp.json` 的工具，在 BoBo 网站「应用与连接」里添加并测试（[recipes/cloud-tools.md](recipes/cloud-tools.md)）。
   只用内置工具（`bobo.weather_get`、`bobo.places_list`）时跳过这一步。
2. 看真实返回再写 `ui.json` 的路径。屏幕种类有 `menu`、`list`、`detail`、`form`、`text`、`json`。
3. 改东西的动作一定写 `confirm`；键盘不能输入中文，中文参数用 `choice`。

逐步说明：[recipes/ui-json-app.md](recipes/ui-json-app.md)；完整示例和结构参考：[GUIDE.md](../GUIDE.md) 8.1 节。

## 本地测试

设备打开「设置 › 系统 › 开发者模式」，USB 连电脑：

```
bobo push my-notes --run      # 按所连设备构建、上传、安装（保留 state.json 和 user/）、打开
bobo shot -o home.png         # 截图，就是用户看到的样子
bobo tap 240 300              # 点截图里的坐标
bobo logs --seconds 10        # bobo_log 输出和应用启动/退出
bobo stop                     # 让 app_main 返回，报告返回值和剩余栈
bobo crash --symbolize        # 设备重启后：崩溃的源码文件和行号
```

没有 USB 时：`bobo pack`，再 `bobo import --sd <TF 卡盘符>` 或 `bobo import --to <设备 IP>`，
在设备「应用商店 › 导入」里安装（[recipes/local-import.md](recipes/local-import.md)）。

两种屏幕都要截图看：3.97 寸 480×800，4.7 寸 Plus 684×1216。报错对照 [errors.md](errors.md)。

## API 参考

- ELF 可调用的全部函数和各自的 API 等级：[reference/api.md](reference/api.md)。
- 函数语义和限制：[include/bobo_app.h](../include/bobo_app.h)。
- `app.json` 字段：[reference/app-json.md](reference/app-json.md)。
- `ui.json` 屏幕与模板：[recipes/ui-json-app.md](recipes/ui-json-app.md)。
- `mcp.json` 云端工具：[recipes/cloud-tools.md](recipes/cloud-tools.md)。
- USB 开发协议：[protocol.md](protocol.md)。

## 示例

| 目录 | 写法 | 看点 |
|---|---|---|
| [examples/notes](../examples/notes/src/main.c) | ELF | 最小的事件循环、系统键盘、状态库 |
| [examples/devtest](../examples/devtest/src/main.c) | ELF | 开发工具走一遍：double 运算（API 6）、长日志、键盘、故意崩溃后 `bobo crash --symbolize` |
| [examples/hello-ui](../examples/hello-ui/ui.json) | ui.json | 只用内置工具，不需要 `mcp.json` |
| [examples/weather](../examples/weather/mcp.json) | mcp.json | 自己定义的 HTTP 工具 |
| [examples/mcd](../examples/mcd/mcp.json) | mcp.json | 接入远程 MCP 服务器，需要用户填令牌 |

## 本地安装

参照[本地导入](recipes/local-import.md)在阅读器上安装。此固件开发包不含商店上传或审核工具。
