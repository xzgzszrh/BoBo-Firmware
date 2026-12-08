# ELF 应用（自己画界面）

完整接口：`../reference/api.md`；语义：`../../include/bobo_app.h`；界面规范：`../../GUIDE.md` 第 3、6 节。

## 结构

```c
#include "bobo_app.h"
static int px(int n) { return bobo_screen_width() > 600 ? n * 5 / 4 : n; }

int app_main(int argc, char* argv[]) {      /* argv[0] = id, argv[1] = 应用目录 */
  draw(BOBO_REFRESH_HALF);                  /* 第一屏用 HALF */
  for (;;) {
    bobo_event_t ev;
    if (!bobo_wait_event(&ev, 60000)) continue;     /* 超时：定时任务 */
    switch (ev.type) {
      case BOBO_EV_EXIT: return 0;                   /* 3 秒内返回 */
      case BOBO_EV_REDRAW: draw(BOBO_REFRESH_HALF); break;
      case BOBO_EV_BUTTON: if (ev.button == BOBO_BTN_BACK) return 0; break;  /* 有子页先回上一页 */
      case BOBO_EV_TAP: /* 命中测试 → 改状态 → draw(BOBO_REFRESH_FAST) */ break;
      case BOBO_EV_SWIPE: /* 翻页 */ break;
    }
  }
}
```

- 页面用枚举 + 每页 `draw_x()` / `tap_x()`；可点区域绘制时记进数组，点击时查表（坐标永远一致）。
  启动时把按钮矩形 `bobo_log` 出来，脚本和 AI 就能不看截图直接 `bobo tap`（见 `examples/devtest`）。
- 绘图从第一次调用到 `bobo_refresh` 之间独占显示：网络、文件操作放在帧外。
- 长任务（下载、解析）里每隔一会儿 `bobo_wait_event(&ev, 0)`，看到 `BOBO_EV_EXIT` 就收尾。

## 数值

- `double`、`int64_t` 的乘除、取模、转换由固件提供的 libgcc 函数完成（API 6）：直接写普通 C 运算，
  `app.json` 写 `"api": 6`。不再需要自写 64 位除法或浮点兼容文件。
- 没有数学库：`sqrt`、`sin`、`pow`、`floor` 自己写（牛顿迭代、查表），或在 `NEEDS.md` 申请。
- S3 的 `float` 运算有硬件，`double` 是软件实现（慢几十倍）：循环里优先 `float` 或定点数。

## 内存

- 栈 12 KB：局部数组 ≤ 1 KB，大缓冲用 `static` 或 `malloc`（优先 PSRAM，几 MB 没问题）。
- `bobo stop` 和 `app_main returned N, stack left M` 都报告剩余栈，低于 2000 字节就要减栈。

## 调试循环

```
bobo push <app> --run && bobo logs --seconds 8
bobo shot -o s.png ; bobo tap X Y ; bobo shot -o s2.png
bobo stop                       # clean: true，code 是 app_main 的返回值
```
崩溃：`debug-crash.md`。
