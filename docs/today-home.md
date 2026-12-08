# Today page, 事项 and the BoBo 规划 apps

Firmware v1 of the BoBo planner on the device. The data lives in BoBo Cloud
(bobo-cloud `docs/API.md` §6.6, `/api/device/v1/planner/*`); the device draws
it and posts the user's choices back.

## Bottom bar

`MainTabs::values` = 最近阅读 (Recent), 事项 (Tasks), 我的 (Me), 应用 (Apps).
The first three share the width left of the Apps orb: a raised black disc at
the right end (white halo, solid black ball, white 2x2 tile
glyph; a thin outer ring when the Apps tab is open), pre-rendered to 1 bpp by
`scripts/generate_apps_orb_icon.py`. Its top rises
`MainTabs::orbRise` above the bar. Touch columns come from
`MainTabs::tabBounds()`, which ActivityManager and every tab screen use.
Icons: `scripts/generate_tab_icons.py` (the Tasks icon is a check box).

## 最近阅读 = Today (`components/TodayHomeUi`, `home/HomeActivity`)

Top: the book being read (the most recent book) as a large cover; beside it,
the upper half holds 正在读, title, author and progress, the lower half the
next books: unfinished 微信读书 shelf books by last opened, else the other
recent books. Covers draw from the card-size render when it exists, else the
shelf thumbnail; `HomeActivity` builds a missing card render
(`WeReadCoverUi::buildLargeCover`) between renders and redraws.

Below, the day from BoBo 规划:

1. heading: date, greeting, sync state (tap to refresh);
2. the first due reminder card with up to three choices (the options that need
   a date stay on the website);
3. 先做这一件: the task in progress, else the most urgent one, with its next
   small step and Start / Done;
4. today's events (time) and tasks (check circle, urgency stars), as many as
   fit, then "还有 N 件 · 查看全部" (opens 事项);
5. the inbox count and the start of yesterday's journal.

Signed out it asks to sign in; without data it shows the reason (offline,
syncing) and the reading footprint. A free day says so and lists what is
coming.

The overview is cached at `/.bobo/planner/today.json` and shown at once.
It refreshes on entry when older than 10 minutes (Wi-Fi up) or 30 minutes
(Wi-Fi is brought up for it and turned off again in offline network mode), and
every 10 minutes while the page stays open with Wi-Fi up. Done / Start / card
choices post, tick the row at once and refresh.

## Sleep screen

`SLEEP_SCREEN_MODE::TODAY_PAGE` (default; the former default BoBo wallpaper
migrates once) draws the same page from the caches, with a "已休眠" notice in
place of the clock.

## 事项 tab (`home/TasksActivity`)

Tabs 今天 / 接下来 / 以后 / 已完成, grouped by day; each list shows its cache
(`items-<view>.json`) first. A row opens `planner/PlannerItemActivity`: title,
time, status, location, small steps (tap to tick), notes and the moves for its
status (done, start, today, tomorrow, someday, let go, not done yet).

## Apps tab

Two sections, 内置应用 and 已安装 (with a note pointing to the store when
nothing is installed), paged when they do not fit. Built-ins: 微信读书, 手账,
记忆, 胶囊仓, AI 助手, 文件传输, 应用商店.

- 手账 (`planner/JournalActivity`): days with content; a day opens BoBo's diary,
  the day's timeline and the user's note (`PlannerTextActivity`).
- 记忆 (`planner/MemoryActivity`): recently updated notes and the folder tree;
  folders open their overview, notes and sub-folders; notes open in full.
  Read-only on the device.
- 胶囊仓 (`planner/CapsuleVaultActivity`): the captures with BoBo's reply and status.

Requests run on one worker task per screen (`planner/Planner`,
`activities/planner/PlannerFeed`), through `bobocloud::plannerRequest`
(verified TLS, PSRAM response buffer, 401 re-check-in).

## 我的

The account card with the avatar (`components/AvatarUi`: the cached account
picture, else a head-and-shoulders silhouette on a light gray disc), the
reading footprint, and the settings rows.
