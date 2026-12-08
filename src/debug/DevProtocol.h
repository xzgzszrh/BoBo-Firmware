#pragma once

class GfxRenderer;
class MappedInputManager;

// The USB dev protocol for app developers and AI agents
// (app-sdk/docs/protocol.md; the host side is app-sdk/tools/bobo.py).
//
// A request is one line `BOBO:{"id":<any>,"cmd":"<ns>.<verb>","args":{...}}`
// (main.cpp's BOBO: handling). Every answer is one line
// `BOBO:{"id":<same>,"ok":true,"data":...}` or
// `BOBO:{"id":<same>,"ok":false,"error":{"code":"...","msg":"..."}}`, and what
// the device pushes on its own (log lines, screenshot chunks, app start/exit)
// is `BOBO:{"ev":"...",...}`. Each frame goes out in a single write, so log
// text from other tasks never lands inside one. The commands live in one table
// (DevProtocol.cpp kCommands), which sys.commands returns with its argument
// schemas. Writing files and installing or removing apps needs 设置 › 系统 ›
// 开发者模式 on the device; the font transfer (font.*, FontUsb.h) does not. The
// older CMD: lines keep working unchanged.
namespace devproto {

// The protocol version sys.info reports.
inline constexpr int kVersion = 1;

// Answers a request whose cmd belongs to the dev protocol (true). Anything else
// (the website's setup commands) is left to WebSetupService (false). Sets
// userActivity for every dev request: a host at work keeps the device awake.
bool handle(const char* json, GfxRenderer& renderer, MappedInputManager& input, bool& userActivity);

// Main loop, every pass: app operations waiting for a screen to close or open,
// subscribed log and app events, abandoned uploads.
void loop(GfxRenderer& renderer, MappedInputManager& input);

// A host sent a request in the last few seconds: main.cpp then takes whole
// request lines from USB per pass instead of 256 bytes.
bool hostActive();

// Any task: one bobo_log message of the running app (log.subscribe).
void appLog(const char* appId, const char* message);

}  // namespace devproto
