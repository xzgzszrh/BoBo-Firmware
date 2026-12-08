# BoBo 设备应用 SDK

这里是固件使用的应用 ABI、示例与开发工具，不是应用商店服务端。支持 Lua 轻应用、`ui.json` 声明式应用和按芯片编译的原生 ELF 应用。并非每块板都实现每个接口。

- 入门：[应用类型](docs/development.md)、[在设备上运行第一个应用](docs/quickstart.md)、[通过 TF 卡或设备网页本地导入](docs/recipes/local-import.md)。
- 接口：[应用规范](docs/spec.md)、[原生头文件](include/bobo_app.h)、[Lua API 7](docs/API7.md)、[API 8](docs/API8.md)、[USB 调试协议](docs/protocol.md)。
- 示例：[`examples/hello-ui`](examples/hello-ui/)、[`examples/devtest`](examples/devtest/)、[`apps/lua-2048`](apps/lua-2048/)。配套思澈构建还会使用这里的包格式、图标工具和指定演示应用；不要从不相干的版本复制生成物。

## 本地构建、检查与导入

在本目录使用 `bobo.cmd`（Windows）或 `./bobo`，也可以运行 `python tools/bobo.py --help`。`build.py` 使用目标芯片对应的交叉编译器；`pack.py` 生成可在阅读器本地导入的 zip；`tools/pkgcheck.py` 和 `tools/elfcheck.py` 可直接离线检查包和 ELF。USB 命令需要 pyserial。这个源码预览不提供托管商店发布或远程审核命令。

```text
bobo doctor --no-device
bobo check examples/hello-ui
bobo pack examples/hello-ui
bobo check path/to/package.zip
```

## 可选：Lua 桌面模拟器

此仓只提供源码，不附预编译 WASM。桌面 `bobo sim`、`preview`、Lua 源目录的 `check` 和基于 Node 的拼包需要先重建模拟器；设备固件编译不需要它。准备 Node.js 18+、Emscripten、GNU Make 和递归检出的 FreeInk SDK 后，从固件仓根目录运行：

```sh
make -C app-sdk/tools/luasim dist
python app-sdk/tools/gen_lua_api.py --check
```

只需原生主机模拟器时，在 Linux/WSL 运行 `make -C app-sdk/tools/luasim native`。模拟器和 API 生成器都读当前检出的 `lib/BoboLua`，无需私有分支或旧 Git 对象。检查器不能替代目标板的输入、内存、联网和功耗验收。
