# Errors and fixes

Find the message (build output, `bobo.py` output, device log line or screen text), apply the fix.
Device log lines come from `bobo.py logs --raw` (or any serial monitor).

## Build (`build.py`, `bobo.py build/check/push`)

| Message | Cause | Fix |
|---|---|---|
| `undefined reference to 'sqrt'` (any name) | The firmware does not export it (`host_symbols.json` is the whole list; there is no math library, no `printf`, `sscanf`, `memchr`, ctype). The link uses `-z defs`, so this fails here instead of on the device. | Write it yourself (Newton for `sqrt`, a table for `sin`), use an exported function, or ask for it in your app's `NEEDS.md`. `isdigit` etc. are macros over a missing table: compare characters. |
| `app.json says "api": 4 but __divdf3, ... need API 6: set "api": 6` | The code imports symbols added in a later API level (here: double division through the firmware's libgcc helpers). | Raise `"api"` in app.json to the level shown. The app then needs firmware with that level (`bobo.py info` → `api`). |
| `relocation R_RISCV_HI20 (...)` / `R_RISCV_LO12_I` / `R_XTENSA_32` | Non-position-independent code got into app.elf: a prebuilt `.a`, a file compiled without `-fPIC`, or a libgcc object the firmware does not export. The loader applies only `R_RISCV_{NONE,32,RELATIVE,JUMP_SLOT}` / `R_XTENSA_{RTLD,GLOB_DAT,JMP_SLOT,RELATIVE}`. | Build everything from source with build.py. If the symbol named is a libgcc helper (`__xxx`), it is missing from the export table: report it (the firmware can export it). |
| `elf32-xtensa.c:3301` linker assertion (S3) | Old SDK: libgcc's 64-bit division linked into the app. | Use this SDK (it imports `__udivdi3` etc. from the firmware, API 6). No more `udiv64` workarounds needed. |
| `xtensa-esp32s3-elf-gcc not found` / `riscv32-esp-elf-gcc not found` | No toolchain. | `bobo.py doctor` says where it looked and how to install; or set `BOBO_TOOLCHAIN_S3` / `BOBO_TOOLCHAIN_S31` to the toolchain's `bin` folder. |
| `icon.png: interlaced or 16-bit PNG` | The built-in PNG reader (used without Pillow) handles plain PNGs only. | `python -m pip install pillow`, or save the icon as a plain 8-bit PNG. |
| `app.json names "ui": "x" but the file is missing` / JSON error | ui.json missing or malformed. | Fix the file name or JSON. |
| `implicit declaration of function` | A function without a prototype (often a libc call not in the subset). | Include the header; if it is not in `host_symbols.json` it will not link anyway. |
| `app.elf may be at most 524288 bytes` | ELF larger than the loader accepts. | Move tables and data into `files/` and read them at run time (`bobo_file_read`). |

## Install (`bobo.py push`, `app.install`)

| Code / message | Cause | Fix |
|---|---|---|
| `dev_mode_off` | Writing files and installing need Developer Mode. | On the device: 设置 › 系统 › 开发者模式. |
| `needs_api: x needs app API 6, this firmware has 5` | app.json `"api"` is newer than the device firmware. | Update the device firmware, or (if the code allows) lower `"api"`. |
| `wrong_target` / screen **此应用不支持本设备** / log `app.elf refused before relocation: e_machine 94 ...` | An S3 (Xtensa) build on the Plus or an S31 (RISC-V) build on the 3.97", or a soft-float RISC-V build. | `bobo.py push` builds for the connected board; by hand use `--target s3` (3.97") or `--target s31` (4.7" Plus). |
| `bad_manifest: app.json id "X" is not a valid app id` | The id is not a store slug. | `[a-z0-9][a-z0-9-]{1,38}[a-z0-9]`; built-in ids (`weread`, `store`, ...) are reserved. |
| log `<id>: app.json id does not match its folder` | A hand-copied folder whose name is not the app id (the app is skipped). | Name the folder exactly like `"id"` (build.py's `dist/<target>/<id>/` already is). |
| log `<id>: needs app API N, firmware has M` | Same as `needs_api`, for side-loaded copies. | As above. |
| `sha256_mismatch` / `crc_mismatch` / `timeout` during push | USB trouble (cable, hub, a serial monitor reading the same port). | Close other serial programs, use a data cable directly on the PC; push again (it resumes per file). |
| `no BoBo device found` | Device asleep (USB port gone), charge-only cable, or old firmware without the dev protocol. | Press the power key; check the cable; `bobo.py doctor`; flash a firmware with protocol 1. |

## Local import (应用商店 › 导入, `bobo import`)

The device checks a package with the store's rules for its own board (`spec.md` §11). Each reason maps to a
`bobo check` issue code; `recipes/local-import.md` has the full table.

| Reason on the device | Code | Fix |
|---|---|---|
| 没有本机型的程序（elf/s31/app.elf） | `elf_missing` | Build both targets (`bobo pack` does); check `bobo doctor` for the S31 toolchain. |
| 需要 API N，本机固件是 API M | `api_too_new` | Update the device firmware, or lower `"api"` if the code allows. |
| 程序用到固件没有的函数 X | `elf_unknown_symbol` | Use an exported function (`reference/api.md`). |
| 程序用到 API N 的函数，app.json 只写了 api M | `api_mismatch` | Set `"api": N`. |
| 程序无法加载：relocation type … / e_machine … | `elf_reloc` / `elf_machine` | Build with the SDK's build.py for the right `--target`. |
| 应用 ID「x」不合规或是保留名 | `bad_id` / `reserved_id` | 3-40 of `a-z 0-9 -`, not a built-in id. |
| 界面文件 / mcp.json … 不是合法的 JSON | `ui_*` / `mcp_*` | Fix the JSON; `bobo check` names the file. |
| 数据文件不合规 | `files_*` | `files/`: 16 files, one folder deep, 64 characters. |
| 有 x MB，上限 2 MB | `install_too_large` / `package_too_large` | Shrink the ELF or `files/`. |
| `bobo import --to`: `HTTP 404` / connection refused | – | On the device open 应用商店 › 导入 and switch 网页导入 on (or open 传输); use the address it shows. |
| Web page: `Only .zip files named with …` | – | Rename the zip: letters, digits, `. _ -`, at most 64 characters. |

## Run time (screen, `bobo.py logs`, device log)

| What you see | Cause | Fix |
|---|---|---|
| Screen **应用无法启动**, log `ELF needs unknown symbol X` | An ELF built with an old SDK (no link stub) imports something this firmware lacks. | Rebuild with this SDK: the build then fails with the exact name. |
| `load_failed: ... relocation failed (-38)` | Same, or an unsupported relocation (log line above says which). | Rebuild; run `bobo.py check`. |
| Device reboots; log `Guru Meditation Error: Core 1 panic'ed (LoadProhibited / StoreProhibited / Load access fault / Store access fault)` | The app read or wrote a bad pointer (NULL, freed, out of bounds). | `bobo.py crash --symbolize`: file:line of the fault and the callers. See `recipes/debug-crash.md`. |
| `Guru Meditation ... (Stack protection fault / Unhandled debug exception)`, `stack left` small, or a crash in a deep call | Stack overflow: the app task has 12 KB. | Move arrays > 1 KB to `static` or `malloc`; avoid recursion. `app_main returned 0, stack left N` (or `app.stop` → `stack_left`) should stay above 2000. |
| `IllegalInstruction` / `Instruction access fault` with PC outside the app | Calling through a bad function pointer, or code corrupted by a buffer overrun. | `crash --symbolize`; check arrays written just before. |
| `TASK_WDT` / `INT_WDT` reset | The app (or a host call) blocked a CPU for seconds without waiting. | Call `bobo_wait_event(&ev, 0)` in long loops; do not spin. |
| App does not close, log `did not exit, stopping its task` | `BOBO_EV_EXIT` ignored for 3 s. | Return from `app_main` on `BOBO_EV_EXIT`; poll events during long work. |
| Drawing does nothing | Another screen covers the app (control center, AI sheet), or the app never calls `bobo_refresh`. | Redraw on `BOBO_EV_REDRAW`; end every frame with `bobo_refresh`. |
| `log.dropped` events | Logging faster than USB carries (dozens of KB/s). | Log less inside loops. |
| `bobo_http` returns -1 | No Wi-Fi, TLS failure, or internal RAM short during a voice session. | `bobo_wifi_connected()` first; show a retry. |
