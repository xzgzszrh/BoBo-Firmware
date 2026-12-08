# Architecture Overview

BoBoOS runs on the Metalio E-Ink 4 (ESP32-S3) and E-Ink 4 Plus (ESP32-S31). BoBo阅读 handles the local library, 微信读书 handles its own shelf and online reading, and the home screen connects reading, tasks, apps and the AI voice assistant.

The firmware uses an activity-driven application loop with persistent
settings/state, SD-card-first caching, and a rendering pipeline optimized for
e-ink constraints.

## System at a glance

```mermaid
graph TD
    A[Hardware: ESP32-S3/S31 + SD + E-ink + touch] --> B[freeink-sdk]
    B --> C[lib/hal wrappers]
    C --> D[src/main.cpp runtime loop]
    D --> E[Activities layer]
    D --> F[State and settings]
    E --> G[微信读书 app + reader]
    E --> H[Launcher, apps, settings]
    E --> I[File transfer web server]
    G --> J[lib/Epub parsing + layout]
    J --> K[SD cache in .bobo]
    E --> L[GfxRenderer]
    L --> M[E-ink display buffer]
```

## Runtime lifecycle

Primary entry point is `src/main.cpp` on ESP32. The shared application lifecycle is in [`src/app/SharedApp.h`](../../src/app/SharedApp.h).

```mermaid
flowchart TD
    A[Boot] --> B[Init GPIO and optional serial]
    B --> C[Init SD storage]
    C --> D[Load settings and app state]
    D --> E[Init display and fonts]
    E --> F{Resume reader?}
    F -->|No| G[Enter Home activity]
    F -->|Yes| H[Enter Reader activity]
    G --> I[Main loop]
    H --> I
    I --> J[Poll input and run current activity]
    J --> K{Sleep condition met?}
    K -->|No| I
    K -->|Yes| L[Persist state and enter deep sleep]
```

In each loop iteration, the firmware updates input, runs the active activity,
handles auto-sleep/power behavior, and applies a short delay policy to balance
responsiveness and power.

## Activity model

Activities are screen-level controllers deriving from `src/activities/Activity.h`
and managed by `ActivityManager` (see `docs/activity-manager.md`).

- `onEnter()` and `onExit()` manage setup/teardown
- `loop()` handles per-frame behavior
- `skipLoopDelay()` and `preventAutoSleep()` are used by long-running flows (for example web server mode)

Top-level activity groups:

- `src/activities/home/`, `src/activities/planner/`: home, tasks and 我的
- `src/activities/boboread/`: local library and book details
- `src/activities/weread/`: the 微信读书 app (发现 / 书架 / 我, book pages, sync)
- `src/activities/reader/`: the EPUB reader and its toolbar
- `src/activities/apps/`, `src/activities/ai/`: app launcher and AI assistant
- `src/activities/settings/`: settings menus and configuration
- `src/activities/network/`: Wi-Fi selection, AP/STA mode, file transfer server
- `src/activities/boot_sleep/`: boot and sleep transitions

## Reader and content pipeline

`src/activities/reader/ReaderActivity.h` opens `EpubReaderActivity`; 微信读书
books are EPUB caches (or native chapter descriptors, `reader.bobo`). EPUB
processing is implemented in `lib/Epub/`.

```mermaid
flowchart TD
    A[ReaderActivity onEnter] --> C[Create Epub object]
    C --> D[Epub load]
    D --> E[Locate container and OPF]
    E --> F[Build or load BookMetadataCache]
    F --> G[Load TOC and spine]
    G --> H[Load CSS cache or parse manifest/base-dir CSS]

    H --> I[EpubReaderActivity]
    I --> J{Section cache exists for current settings?}
    J -->|Yes| K[Read section bin from SD cache]
    J -->|No| L[Parse chapter HTML and layout text]
    L --> M[Apply typography settings]
    M --> N[Write section cache bin]

    K --> O[Build page model]
    N --> O
    O --> P[GfxRenderer draw calls]
    P --> Q[HAL display framebuffer update]
    Q --> R[E-ink refresh policy]
```

Notes:

- "section cache exists" depends on cache-busting parameters such as font,
  viewport size, paragraph alignment, spacing, embedded CSS, image rendering,
  and Focus Reading settings
- rendering favors reusing precomputed layout data to keep page turns responsive
- progress/session state is persisted so the reader can reopen at the last position after reboot/sleep

## State and persistence

Two singletons are central:

- `src/CrossPointSettings.h` (`SETTINGS`): user preferences and behavior flags
- `src/CrossPointState.h` (`APP_STATE`): runtime/session state such as current book and sleep context

Typical persisted areas on SD:

```text
/.bobo/
  epub_<hash>/
    book.bin
    css_rules.cache
    progress.bin
    cover.bmp
    sections/*.bin
    img_* cache files
  weread/            微信读书 store (shelf, books, session)
  settings.json
  state.json
```

`sections/*.bin` contains rendered pages plus anchor, paragraph, list-item, and
page-start visible-text-offset lookup tables. For binary cache formats, see
`docs/file-formats.md`.

## Networking architecture

File transfer is controlled by `src/activities/network/CrossPointWebServerActivity.h`
and served by `src/network/CrossPointWebServer.h`.

Modes:

- STA: join existing Wi-Fi network
- AP: create hotspot
- USB drive (both Metalio builds): the SD card as USB mass storage

Server behavior:

- HTTP server on port 80
- WebSocket upload server on port 81
- WebDAV handler on the HTTP server
- browser APIs for file management, settings, fonts, and saved Wi-Fi networks

Endpoint reference: `docs/webserver-endpoints.md`.

## Build-time generated assets

Some sources are generated and should not be edited manually.

- `scripts/build_html.py` generates `src/network/html/*.generated.h` from HTML files
- `scripts/gen_i18n.py` generates `lib/I18n/I18nKeys.h`, `I18nStrings.h`, and `I18nStrings.cpp`

When editing related source assets, regenerate via normal build steps/scripts.

## Key directories

- `src/`: app orchestration, settings/state, and activity implementations
- `src/network/`: web server, BoBo Cloud and OTA networking
- `src/components/`: theming and shared UI components
- `lib/hal/`: hardware abstraction wrappers around freeink-sdk
- `lib/Epub/`: EPUB parser, layout and CSS handling
- `lib/WeReadWebApi/`: 微信读书 client and store
- `lib/`: supporting libraries (fonts, text, filesystem helpers, etc.)
- `freeink-sdk/`: hardware SDK submodule (display, input, storage, battery)
- `docs/`: technical documentation

## Embedded constraints that shape design

- constrained internal RAM drives SD-first caching and careful allocations
- e-ink refresh cost drives render/update batching choices
- main loop responsiveness matters for input, power handling, and watchdog safety
- background/network flows must cooperate with sleep and loop timing logic
