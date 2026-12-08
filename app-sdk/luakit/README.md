# luakit — S5 Lua 应用的公共约定、随机数与宿主测试

S5（BoBoOS 2.6「Lua 小游戏与小工具」）M1 的公共部分。应用逻辑在 `app-sdk/apps/<id>/engine.lua`，
界面层等 API 7 canvas 能力就绪后再写（M2）。API 能力清单见 `app-sdk/docs/API7.md`。

| 文件 | 作用 | 进应用包？ |
|---|---|---|
| `rng.lua` | 可设种子的确定性随机数（xoshiro256** + splitmix64），`int/float/chance/shuffle/pick/save/restore` | 是（需要随机的应用打包进 main.lua） |
| `bundle.lua` | 把一个应用的模块拼成单个 chunk（main.lua 的骨架），可去注释 | 否（宿主工具） |
| `testlib.lua` | 宿主测试：沙盒加载、静态检查、VM 指令计数、堆测量 | 否 |
| `run_tests.lua` | 测试入口，跑 `tests/` 与 `apps/*/tests/` | 否 |

## 模块写法（假设与理由）

1. **单文件模块**：每个 `engine.lua` 是一个返回表的 chunk；不 `require`、不建全局变量、不读写 `_G/_ENV`。
   S3 草案（`app-sdk/docs/API7.md` §1、§3）规定包里只有一个入口 `main.lua`（≤ 64 KiB），且「没有任意模块加载」。
   所以多个模块由 `bundle.lua` 包成 `local M_x = (function() ... end)()` 拼进 main.lua。`tests/test_bundle.lua`
   证明 13 个应用的模块拼接后都能在沙盒里加载、跑通，去注释后最大 15.8 KB（华容道，含关卡与解），给界面留 ≥ 48 KB。
   如果 S3 以后支持包内 `require`（只加载同包源码），模块无需改动。
2. **沙盒假设**（LUA-APPS.md「沙盒」+ API7.md §4）：只有 `string`（无 `dump`）、`table`、`math`（**无 `random/randomseed`**）、
   `utf8`、`coroutine` 和安全的基础函数；没有 `io/os/debug/package/load/loadfile/dofile/require/print/collectgarbage`。
   `testlib.load()` 用同样的严格环境加载模块（读未定义的全局即报错），所以测试本身就在验证这一点；
   `testlib.static_check()` 再扫一遍源码里的禁用调用。
3. **Lua 版本**：LUA-APPS.md 定的引擎是 Lua 5.5.1（int64 + double）；代码同时兼容 5.4：不给 `for` 循环变量赋值（5.5 起只读）、
   不用 `global` 作标识符（5.5 的保留字），依赖 64 位整数回绕（`rng.lua`、华容道状态码）。所有测试在 5.4.9 和 5.5.1 上各跑一遍。
4. **随机数注入**：引擎从参数拿 `rng` 对象（只用 `rng:int(lo, hi)` / `rng:shuffle` / `rng:chance`），不碰全局 `math.random`。
   种子由宿主给（建议 API 7 的 `random.seed`）；测试用固定种子，结果可复现。
5. **不读时钟**：时间相关引擎（倒数日、专注番茄）都由调用方传入 `now`（UTC 秒）和时区偏移。
6. **省内存**：热路径不在循环里建表（数独按深度复用数组、24 点全程不分配、华容道用 60 位整数作状态）；
   每个应用的存档都压成一个 ≤ 2048 B 的字符串（S2 的单值上限），集合类数据一项一键。
7. **工作量有界**：会搜索的引擎都有预算参数（数独 `budget`/分步 `generator:step()`、五子棋 `max_evals`、华容道 `max_states`），
   方便宿主按每次回调的指令预算切片（见 `app-sdk/docs/API7.md` §4）。

## 跑测试

使用本仓的 Lua 源码构建测试解释器，在固件根目录运行：

```sh
make -C app-sdk/tools/luasim hostlua
app-sdk/tools/luasim/.build/native/lua app-sdk/luakit/run_tests.lua app-sdk sudoku
```

输出的 `METRIC` 行是宿主（x86-64）上测得的：`module_kb`（模块载入后占用）、`*_instr`（VM 指令数，±1000）、
`alloc_kb`（关掉 GC 时一次操作的分配总量，即峰值上限）、`retained_kb`（操作后仍可达的内存）。
设备是 32 位指针、int64，同样结构通常更小；换算成毫秒需要 S3 在真机上给出每秒 VM 指令数。
