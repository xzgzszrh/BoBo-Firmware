# BoBo dev protocol (USB serial)

The device-side half is `src/debug/DevProtocol.cpp`; the host-side half is `app-sdk/tools/bobo.py`.
Version 1 (`sys.info` → `"protocol": 1`), firmware API level 6.

## Framing

- Transport: the board's USB serial port (USB Serial/JTAG, any baud rate). Open it with DTR and RTS
  **off** before `open()`, or the board may reset.
- One request per line, ASCII (escape non-ASCII as `\uXXXX`), at most **1023 bytes** including the prefix:

  ```
  BOBO:{"id":17,"cmd":"app.run","args":{"id":"bobo-notes"}}\n
  ```

  `id` is any JSON value; it comes back unchanged. `args` may be omitted.
- Every reply is one line, written in a single USB write, so log text never lands inside it:

  ```
  BOBO:{"id":17,"ok":true,"data":{...}}
  BOBO:{"id":17,"ok":false,"error":{"code":"not_installed","msg":"no app x (app.list shows the installed ones)"}}
  ```
- Device-pushed events carry `ev` instead of `ok`: `BOBO:{"ev":"log",...}`.
- The same port carries the plain log (`[12345] [INF] [APPS] ...`) and the older `CMD:` text
  commands. Find `BOBO:{` anywhere in a line (a log line written without a newline can precede it)
  and parse from there; everything else is log text.
- Pacing: the device buffers 256 bytes of USB input. Send long lines in slices of ≤128 bytes with
  ~2 ms between slices, and wait for each reply before the next request. After a request, the device
  reads whole lines for 8 s (`devproto::hostActive`); before the first long line after a pause, send a
  short request (`sys.info`).
- Damaged or lost lines: a request that gets no reply within its timeout can be sent again (with a new
  `id`) for every command marked *idempotent* below. A reply line that was cut short is not valid
  JSON: drop it and resend.
- Requests whose `cmd` starts with `sys.` `ui.` `screen.` `blob.` `input.` `fs.` `app.` `log.`
  `crash.` `font.` belong to this protocol; other `BOBO:` commands are the BoBo website's setup protocol
  (`WebSetupService`). Every dev request counts as user activity (the device does not auto-sleep).
- `font.*` is the font transfer the BoBo website's flash page uses: [font-protocol.md](font-protocol.md).
  Its `font.data` carries raw bytes after the request line; during its session the device's receive
  buffer holds a whole chunk, so that payload needs no pacing.

## Developer Mode

Commands marked **dev** need 设置 › 系统 › 开发者模式 (Settings › System › Developer mode) on the
device; otherwise they fail with `dev_mode_off`. The switch is on the device only (not on the web
settings page). Everything else works with it off.

## Commands

`sys.commands` returns this table (generated from the same `kCommands` table that dispatches).

| Command | Args | Dev | Idempotent | Data |
|---|---|---|---|---|
| `sys.commands` | – | | yes | `[{name, args, dev_mode, help}]` |
| `sys.info` | – | | yes | `{protocol, font_protocol, board, target ("s3"/"s31"), chip, version, build, api, hardware_id, dev_mode, uptime_ms, screen{width,height,depth,orientation,panel_width,panel_height,night}, heap{internal_free,internal_largest,psram_free,psram_largest,psram_total}}` (`font_protocol`: the `font.*` version, [font-protocol.md](font-protocol.md)) |
| `ui.state` | – | | yes | `{stack:[activity names, bottom first], current, keyboard (bool), app:{id,kind:"elf",running,error?}\|null, last_exit:{id,code,stack_left,forced}?, screen{width,height,orientation}}` |
| `screen.capture` | `format`: `"pbm"` (default) or `"png"` | | yes | chunk events, then `{format,width,height,size,chunks,chunk_size,sha256}` |
| `blob.get` | `seq` | | yes | one chunk of the last capture / `fs.get` as a reply: `{seq,off,len,crc32,data}` |
| `input.tap` | `x`, `y`, `long`? | | no | `{x,y}` (logical portrait pixels, as in screenshots) |
| `input.swipe` | `dir` (`left/right/up/down`) or `x1,y1,x2,y2` | | no | the points used |
| `input.key` | `key`: `back confirm left right up down page_back page_forward home` | | no | `{key}` (`home` goes to the home screen; `confirm` may open the AI assistant on touch boards) |
| `input.text` | `text`, `submit`? | | no | types into the on-screen keyboard (error `no_keyboard` when none is open) |
| `fs.list` | `path` | dev | yes | `{entries:[{name,dir,size?}]}` |
| `fs.get` | `path`, `offset`?, `length`? (≤ 2 MB per request) | dev | yes | chunk events, then `{path,file_size,offset,size,chunks,chunk_size,sha256}` |
| `fs.put` | `op` + see below | dev | `data` yes | see below |
| `fs.rm` | `path`, `recursive`? | dev | yes | `{removed:true}` |
| `app.list` | `all`? | | yes | `[{id,name,version,elf,mcp,ui,icon}]` (built-ins with `all`) |
| `app.install` | `from` (a folder under `dev/`), `run`? | dev | no | `{id}`, or with `run` the `app.run` data |
| `app.run` | `id` | | no | `{id,kind,started,ms}` once the app runs (`load_failed` with the reason otherwise) |
| `app.stop` | `id`? | | no | `{id,ms,code,stack_left,forced,clean}` |
| `app.uninstall` | `id` | dev | no | `{id}` |
| `log.subscribe` | `app`? (only this id), `off`? | | yes | `{subscribed,app}`; then `log` and `app` events |
| `crash.get` | – | | yes | `{exists, report?}` (see Crash report) or `{exists, text}` for an old text-only report |
| `crash.clear` | – | dev | yes | `{cleared:true}` |
| `font.info` | – | | yes | font families on the card, the system font's state, `busy` ([font-protocol.md](font-protocol.md)) |
| `font.begin` | `family`, `display_name`?, `mode`?, `total`? | | no | `{s, chunk_max, free_bytes}`: a session for one family |
| `font.open` | `s`, `name`, `size`, `sha256` | | yes | `{s, name}` |
| `font.data` | `s`, `off`, `len`, `crc` + `len` raw bytes after the line | | yes | `{off}` |
| `font.close` | `s` | | yes | `{name, size, sha256}` |
| `font.commit` | `s` | | no | the installed family and the system font's state |
| `font.abort` | `s`? | | yes | `{}` |
| `font.rm` | `family` | | no | `{family, sysfont}` |

### Paths

`fs.*` and `app.install` see two roots only: `apps/<id>/...` (installed apps, the firmware's
`sdpaths::kAppsDir`) and `dev/...` (a scratch folder, `sdpaths::kDevDir`). Segments are
`[A-Za-z0-9._-]+`, no `.`/`..`, at most 200 bytes. Nothing else on the card is reachable.

### Chunked downloads (`screen.capture`, `fs.get`)

The device first sends one event per 3072-byte chunk, then the reply:

```
BOBO:{"ev":"chunk","id":5,"seq":0,"off":0,"len":3072,"crc32":"1c291ca3","data":"<base64>"}
...
BOBO:{"id":5,"ok":true,"data":{"format":"pbm","width":480,"height":800,"size":48011,"chunks":16,"chunk_size":3072,"sha256":"..."}}
```

`crc32` is zlib's CRC-32 (`zlib.crc32`) of the decoded chunk, 8 lowercase hex digits. A chunk that
is missing or fails its CRC: `blob.get {"seq":n}` (the device keeps the last blob until the next
capture or `fs.get`). Join the chunks and compare the SHA-256 with the reply's.

`screen.capture` returns what the user sees (orientation and night mode applied): PBM `P4` (1 = black,
rows padded to bytes) or PNG (1-bit grayscale, stored deflate blocks; recompress on the host).
Portrait UI: 480×800 on the 3.97", 684×1216 on the 4.7" Plus.

### Chunked upload (`fs.put`)

1. `{"op":"begin","path":"dev/pkg/x/app.elf","size":N,"sha256":"<64 hex>"}` → `{chunk_max:600}`
   (the file goes to `<path>.part`).
2. `{"op":"data","offset":k,"data":"<base64 ≤ chunk_max bytes>","crc32":"<8 hex>"}` → `{written}`.
   Chunks are sequential. A repeat of the last chunk is acknowledged without writing it again; any
   other offset fails with `bad_offset` and `error.written` (resume there). `crc_mismatch`: send again.
3. `{"op":"commit"}` → `{size,sha256}`: checks the size and SHA-256, then renames `.part` into place.
   `sha256_mismatch` deletes the upload. `{"op":"abort"}` drops it; an upload idle for 60 s is dropped.

### App lifecycle

- `app.install {"from":"dev/pkg/<id>"}`: the folder is a built app (`dist/<target>/<id>/`: app.json,
  app.elf, icon.bin, ...). Checks app.json (`id`, `api` ≤ firmware level) and the ELF header (this
  board's CPU), stops the app if it runs, keeps the installed copy's `state.json` and `user/`, moves the
  folder into `apps/<id>`, rescans. With `"run":true` it then behaves like `app.run`.
- `app.run`: stops an ELF app in front first (one at a time), opens the app, and for an ELF app replies
  once `app_main` runs. A load failure (unknown symbol, wrong CPU, ...) replies `load_failed` with the
  screen's message; the log line before it has the cause.
- `app.stop`: posts `BOBO_EV_EXIT` (like a long Back press) and waits for `app_main` to return
  (`clean:true`, `code` = its return value, `stack_left` = unused stack bytes). An app that ignores it
  for 3.5 s is closed with its screen stack (the task is deleted after the firmware's 3 s grace;
  `forced:true`). No reboot either way.

### Events

| `ev` | Fields |
|---|---|
| `chunk` | see above |
| `log` | `app`, `t` (ms since boot), `msg` (one `bobo_log` message, up to 1023 bytes, whole) |
| `log.dropped` | `n`: messages lost because the host did not read fast enough |
| `app` | `app`, `state`: `started` / `load_failed` (`error`) / `exited` (`code`, `stack_left`, `forced`) |

`log` and `app` events flow only after `log.subscribe` (until `{"off":true}` or a reboot).

### Crash report

A panic reboots the device; at the next boot the firmware writes `/crash_report.txt` and
`/crash_report.json` (`sdpaths::kCrashReport*`). `crash.get` returns the JSON:

```json
{"version":"…","arch":"riscv","reset_reason":"PANIC (exception/abort)","panic_reason":"",
 "regs":{"pc":"0x4800A1B2","ra":"0x4800A1C0","sp":"0x4FF3D2C0","cause":7,"vaddr":"0x00000000"},
 "backtrace":["0x…"], "in_app":true,
 "app":{"id":"bobo-devtest","version":"0.1.0","sha256":"…","running":true,
        "regions":[{"addr":"0x4800A000","size":4096,"link":"0x00000294"}]},
 "stack":[{"sp":"0x…","words":["0x…", "…"]}], "logs":"…last 16 log lines…"}
```

- `regs`: the faulting PC, return address (`a0` on Xtensa), stack pointer, exception cause
  (`mcause` / `EXCCAUSE`) and fault address (`mtval` / `EXCVADDR`).
- `backtrace`: Xtensa only (unwound windowed frames: entry 0 is the PC, the rest call sites). RISC-V
  apps have no frame pointers: tools scan `stack` for addresses inside the app's code instead.
- `app`: the ELF app that ran (`running`: `app_main` had not returned), the SHA-256 of its `app.elf`
  and where the loader put it: `regions[0]` is the code (its run address), the others data. An address
  `A` inside a region maps to `A - addr + link` in `app.elf` / `app.debug.elf`. On Xtensa a return
  address has the call window in bits 30–31: use `(A & 0x3FFFFFFF) | (addr & 0xC0000000)`.
- `bobo.py crash --symbolize` does this mapping and runs `addr2line` on the matching
  `dist/symbols/<target>-<sha256[:16]>.debug.elf` (build.py keeps one per build).
