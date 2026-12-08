# BoBo font transfer over USB (`font.*`)

Lets the BoBo website (the `/flash` page's font panel) list, install, update and remove the fonts on a
device's SD card over the USB cable, instead of the device downloading them over Wi-Fi during setup
(slow: the system font alone is ~10 MB through TLS to the card). It is part of the dev protocol
([protocol.md](protocol.md)): same `BOBO:` framing, same reply shape, but **none of the `font.*`
commands needs Developer Mode** — they only ever touch font families under the font root and every
file is checked (name, magic, size, SHA-256) before it replaces anything.

Device side: `src/debug/FontUsb.cpp` (dispatched from `DevProtocol.cpp`; the pure parts in
`FontUsbLogic.h`, tested by `test/font_usb/run.sh`), the progress screen
`src/activities/settings/UsbFontImportActivity.cpp`. Host side: the website's
`src/app/(portal)/flash/fonts/` (Web Serial); `app-sdk/tools/bobo_fonts.py` is a command-line host for
testing.

## Discovery

`sys.info` gains `"font_protocol": 1`. Firmware without it answers `font.info` with an
`unknown_cmd`-style error or not at all; hosts treat both as "this firmware cannot import fonts over
USB" and tell the user to update BoBoOS first.

## Framing additions

Requests and replies are the dev protocol's: `BOBO:{"id":..,"cmd":"font.x","args":{..}}` →
`BOBO:{"id":..,"ok":true,"data":{..}}` / `{"ok":false,"error":{"code":"..","msg":"..", ...}}`.
Errors may carry extra fields next to `code`/`msg` (e.g. `at` for `offset`).

**Binary payload (only `font.data`).** The request line is followed *immediately* (no delay) by exactly
`len` raw bytes. The device reads them straight from USB (not through the line buffer) before it
answers. Stop-and-wait: one `font.data` in flight at a time; the host sends the next one only after the
reply. Hosts send the line and the payload in one or more writes; no slicing/pacing is needed: for the
session the device enlarges its USB receive buffer to hold a whole request line plus a whole chunk
(see *USB receive buffer* below), so nothing is lost even while the device is busy elsewhere.

- `len` ≤ `chunk_max` from `font.begin` (the device picks it: 4096 on ESP32-S3 / ESP32-S31 normally,
  1024 or 128 when internal RAM is short; hosts must not exceed it).
- `crc` is zlib CRC-32 (`crc32` in protocol.md) of the payload, as an unsigned integer.
- If the bytes do not all arrive within 3 s of the request line, the device answers `short`
  (`got` = bytes read) and drops what it read. On `crc` the payload is dropped too. In both cases the
  host resends the same chunk.
- The payload is read even when the request itself fails (no session, wrong `off`, ...), so the next
  request line starts clean. Only a `len` that is missing, 0 or above 64 KiB is not read (`bad_args`).
- Bytes left over after a broken chunk may reach the line reader; they have no `BOBO:` prefix and are
  discarded like log noise.

Other `font.*` request lines are ordinary dev-protocol lines. Outside a session the device keeps its
normal 256-byte receive buffer, so protocol.md's pacing applies to long lines (a `font.begin` with a
long `display_name`: send it in ≤128-byte slices).

### USB receive buffer

The USB Serial/JTAG driver (Arduino `HWCDC`) moves every 64-byte USB packet from the hardware FIFO into
a byte queue in its interrupt and **drops whatever does not fit** — it never holds the host off. Its
queue is 256 bytes, which is why protocol.md asks for sliced, paced lines. A 4 KB chunk sent in one
write would lose bytes whenever the main loop is busy for a moment (a screen refresh, an SD write).
`font.begin` therefore resizes the queue to `chunk_max + 1024 + 64` bytes (request line + payload +
one packet; 5184 bytes for 4096-byte chunks, internal RAM) and the session's end puts the default 256
back; the receive interrupt is masked while the queue is swapped (the host is held off by the USB FIFO
meanwhile). When internal RAM is too short for that (less than the queue + 16 KB in one block),
`chunk_max` falls back to 1024, then to 128, which fits the default queue with its request line. The
CRC and the stop-and-wait retry stay as the backstop.

## Session

One session at a time, for one family. `s` is an integer. A session nobody continues for 60 s is
aborted by the device (staging removed). While a session is open the device shows a full-screen
*从电脑导入字体* progress screen (family, file, percent); pressing Back there aborts it (the host's
next request gets `cancelled`); so does leaving the screen any other way (a long Back to Home). The
screen closes after `font.commit`/`font.abort`, returning to whatever was in front (including
onboarding's or the boot gate's 系统字库 screen, which then re-checks the font and moves on by itself
once it is installed). While a session is open the device starts no font download of its own.

```
font.info                                         -> what is on the card
font.begin  {family, display_name?, mode, total?} -> {s, chunk_max, free_bytes}
  font.open  {s, name, size, sha256}              -> per file
    font.data {s, off, len, crc} + <len bytes>    -> {off}   (repeat)
  font.close {s}                                  -> verified
font.commit {s}                                   -> installed
font.abort  {s?}                                  -> staging removed
font.rm     {family}                              -> removed
```

## Commands

| Command | Args | Idempotent | Data |
|---|---|---|---|
| `font.info` | – | yes | see below |
| `font.begin` | `family`, `display_name`?, `mode`: `"replace"` (default) \| `"add"`, `total`? (bytes of all files, for the progress screen) | no | `{s, chunk_max, free_bytes}` |
| `font.open` | `s`, `name`, `size`, `sha256` (64 hex) | yes (reopening a file restarts it) | `{s, name}` |
| `font.data` | `s`, `off`, `len`, `crc` + payload | yes (see `offset`) | `{off}` = bytes of this file now written |
| `font.close` | `s` | yes (repeated: the last file's data again) | `{name, size, sha256}` |
| `font.commit` | `s` | no | the family as in `font.info` (`family`, `display_name`, `system`, `files`, `reader`) plus `sysfont` (state after) |
| `font.abort` | `s`? | yes | `{}` |
| `font.rm` | `family` | no | `{family, sysfont}` |

`font.info` data:

```json
{
  "font_protocol": 1,
  "version": "2.5.1", "build": 215, "board": "metalio_eink4",
  "card": {"ready": true, "free_bytes": 1234567890, "total_bytes": 31914983424},
  "root": "/.fonts",
  "families": [
    {"family": "BoBoSerifSC", "display_name": "BoBo 宋体", "system": "standard",
     "files": [{"name": "BoBoSerifSC-Regular.ttf", "size": 10123456, "sha256": "e3b0…"}],
     "reader": true}
  ],
  "sysfont": {"state": "ok", "family": "BoBoSerifSC", "full_family": "BoBoSerifSC-Full"},
  "busy": null
}
```

- Works without a card: `card` is then `{"ready": false}` and `families` is empty. The first
  `free_bytes` after boot counts the card's free clusters, which takes a few seconds on a large card:
  give `font.info` a 15 s timeout.
- `display_name`: the family's `name.txt`, or `null` without one.
- `files[].sha256` is the family's `files.sha256` receipt for that file, or `null` without one (the device
  does not hash megabytes for `font.info`). Only font files and `LICENSE.txt` are listed.
- `system`: `"standard"` / `"full"` for the system font's two editions, else `null`.
- `reader`: the family is the current reading font.
- `sysfont.state`: `ok` `unverified` `missing` `corrupt` `no_card` `not_required` (`sysfont::State`).
- `busy`: `null`, or why `font.begin` would be refused right now: `"download"` (the device is
  downloading a font itself), `"setup"` (website setup running), `"session"` (another USB session).

### Rules the device enforces

- `family`: `FontInstaller::isValidFamilyName`, and not the firmware's built-in family name. `name`:
  `FontInstaller::isValidFontFilename`, or exactly `LICENSE.txt`. `display_name`: at most 255 bytes, no
  control characters (`name.txt` keeps the first 63 bytes). Font files must start with TrueType or
  `.cpfont` magic matching their extension (checked once the first 8 bytes are in; a font file under 8
  bytes is refused at `font.open`; CFF/collections are refused with `format`, which drops the file).
- `font.open` refuses a `size` that would leave less than 1 MiB free on the card (`card_full`, with
  `need` = size + 1 MiB and `free`) and sizes above 64 MiB (`too_large`). Opening a file while another
  one is unfinished drops the unfinished one; opening a name that was already checked replaces it.
- `font.close` checks the size and SHA-256 (computed while the data streamed in). Closing before all
  bytes arrived answers `offset` (`at`: continue there). A SHA-256 mismatch is `checksum` (with the
  `sha256` the card got); the file is removed from staging and can be sent again (`font.open` again).
- `font.commit` needs every opened file closed and verified, and at least one font file.
  - `replace` stages the whole family in `<root>/_dl_<family>/` and swaps it in as a set
    (`commitStaging`, `name.txt` from `display_name`, or the installed family's name when it is
    omitted); the files' hashes go into `files.sha256`; `metrics.txt` is dropped. Files of the installed
    family that the host did not send are gone after a replace — send the full set.
  - `add` stages in `<root>/_up_<family>/` and moves each file into the existing (or new) family
    (`commitUpload`; `LICENSE.txt` is moved with its hash), keeping its other files.
  - Both go through `FontDownloadJob::commit`, as a download does: open handles on the family are
    released first (`SdCardFontSystem::releaseFamily`), the registry and the UI's system-font fallback
    are refreshed. When the family is a system-font edition and every required (Regular) file of that
    edition's known spec came in this import with the spec's size and SHA-256, `sysfont::noteVerified`
    runs (what `noteInstalled` does after a download, without rewriting the remembered spec): the boot
    gate lifts and onboarding's font step is done; as after a download, styles the import did not bring
    (Bold) follow in the background once the device is online and knows the cloud catalog. A system
    edition whose Regular does not match the spec is still installed; `sysfont.state` in the reply
    tells the host.
- `font.rm` refuses to remove the last installed edition that satisfies the system font
  (`system_font_required`); other families (and the 完整版 while 标准版 is installed) can go. The
  reading-font setting falls back as with deletion on the device.
- `font.begin` and `font.rm` fail with `busy` (`reason` as in `font.info`'s `busy`) and `no_card`.
  Session requests fail with `no_session` for an unknown/expired `s`, `cancelled` after Back on the
  device. `font.abort` with the `s` of another session leaves that session alone.

### Error codes

`bad_args` `no_card` `busy` (`reason`) `no_session` `cancelled` `bad_name` `format` `too_large`
`card_full` (`need`, `free`) `offset` (`at` = the device's current offset in this file: continue from
there) `short` (`got`) `crc` `checksum` (`sha256`) `not_open` `incomplete` (commit with a file still
open, or without a font file) `sd_write` `no_memory` `system_font_required` `not_installed`.

## Host flow (website)

1. Open the port (115200, DTR/RTS off), `sys.info` until it answers (the device may still be booting),
   then `font.info`. `busy: "session"` right after connecting is a session left by a host that went
   away: `font.abort {}` ends it.
2. Read the cloud catalog `/api/fonts/v2/fonts.json` (same origin). Per family: installed and up to date
   (every manifest file present with the same size and receipt hash), update available, or not
   installed. Families whose `minFirmware` is above the device's version are shown but cannot be
   installed.
3. Install = download each file from the manifest's `baseUrl` + name in the browser, check its size and
   SHA-256 against the manifest, then `font.begin` (`replace`, `total` = the bytes to send) → per file
   `open`/`data…`/`close` → `LICENSE.txt` from the family's licence URL when it has one → `commit`. The
   system font first.
4. Retry rules: `crc`/`short` → resend the chunk; `offset` → continue at `at`; lost reply (timeout) →
   resend the same `font.data` (same `off`): the device answers `{off}` without writing it twice when
   it already has those bytes (only the last chunk counts as a repeat). `checksum`/`format` → the file
   is gone from staging: `font.open` it again. `no_session`/`cancelled` → the session is over (timed out
   or cancelled on the device): start again with `font.begin` if the user wants to. A lost
   `font.commit` reply: `font.info` shows whether the family was installed.
