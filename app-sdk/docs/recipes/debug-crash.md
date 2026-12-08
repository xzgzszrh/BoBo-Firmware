# 调试崩溃

应用崩溃（空指针、越界、栈溢出）会让整机重启。固件把现场存进 RTC 内存，重启后写成
`/crash_report.txt` 和 `/crash_report.json`，里面有：应用 id、版本、app.elf 的 sha256、加载地址、
出错的 PC/RA/SP、异常原因、栈窗口和最后 16 行日志。

## 一条命令

```
bobo crash --symbolize
```

输出格式（示意：地址随设备和构建而变；`examples/devtest` 的「崩溃」按钮会产生这样的报告）：

```
panic: (exception, see registers)
pc 0x481006E6  ra 0x48100702  sp 0x4FF1C8A0  cause 7  addr 0x0000002A
app: bobo-devtest 0.1.0 (running) sha256 3bc336511a73e7f6  pc in app: True
  pc     0x481006e6 app.elf+0x6e6    crash_store  .../src/main.c:74
  ra     0x48100702 app.elf+0x700    crash_now    .../src/main.c:78
  stack  0x4810072c app.elf+0x72a    app_main     .../src/main.c:80
```

- `cause`：RISC-V `mcause`（5/7 = 读/写访问错误，2 = 非法指令）；Xtensa `EXCCAUSE`（28/29 = 读/写禁止地址）。
  `addr` 为 0 附近就是空指针。
- `pc in app: False`：崩在固件里（多半是传给 `bobo_*` 的参数有问题，看 `stack` 里的应用地址和最后的日志）。

## 它怎么找到源码行

`build.py` 每次构建都保留未裁剪的 `dist/build/<target>/app.debug.elf`，并按 app.elf 的 sha256 存一份
`dist/symbols/<target>-<sha前16位>.debug.elf`。`crash --symbolize` 按报告里的 sha256 找到同一次构建的
debug ELF（当前目录、`--app <目录>` 或 `--elf <文件>`），把运行地址换算成 app.elf 地址
（`地址 - region.addr + region.link`），再用工具链的 `addr2line`。所以：**推到设备上的那次构建的
`dist/` 不要删**；找不到时重新构建同一份源码（同样的源码和工具链得到同样的 sha256）。

## 常见原因

| 现象 | 原因 |
|---|---|
| 写/读地址接近 0 | 空指针（`malloc` 失败没检查、未初始化的指针） |
| 地址像随机数 | 越界写坏了指针、释放后使用 |
| `Stack protection fault`、深调用崩溃、`stack_left` 很小 | 栈溢出：大数组改 `static`/`malloc` |
| `TASK_WDT` | 长循环没有 `bobo_wait_event(&ev, 0)` |

## 不重启也能查的

- `bobo logs`：每条 `bobo_log` 完整一条事件；应用启动/退出（返回值、剩余栈、是否被强制停止）也是事件。
- `bobo state`：界面栈、前台应用、上次退出信息。
- `bobo crash --clear`：清掉旧报告，免得下次看错。
