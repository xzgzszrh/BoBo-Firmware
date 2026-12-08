#pragma once

#include <cstdint>

// Pulling 画报 from BoBo Cloud (GET /api/device/v1/posters, POST
// /api/device/v1/posters/{id} {"state"}). The device is powered off while it
// sleeps, so there is no push channel: it pulls in the check-in's network window
// (the first check-in of the boot, a poster_sync task, or every 30 minutes after
// that) and on 立即同步. The lock screen uses what is on the card and never waits
// for the network. One pull at a time runs on a short-lived worker task (12 KB
// stack, TLS); downloads stream to SD with a SHA-256 check, JSON and response
// buffers live in PSRAM.
namespace poster::sync {

enum class State : uint8_t { Idle, Running, Ok, Offline, NotBound, Failed };

// 立即同步 (and serial POSTER:SYNC): waits for Wi-Fi like the other apps. False when a pull runs;
// without internal RAM for it now the pull is queued, and tick() starts it once there is room.
bool start(bool userInitiated);
// From the BoBo check-in (its worker task, netMutex held): a check-in went
// through; task = the cloud sent a poster_sync task. Only sets flags.
void onCheckin(bool task);
// Main loop: starts a pull a check-in (or a queued 立即同步) asked for, once there is room.
void tick();

bool busy();
State state();
// Bumps when a pull starts or ends.
uint32_t generation();
// Posters the last pull brought.
int lastAdded();

}  // namespace poster::sync
