#pragma once

#include <cstdint>

// Development builds only (BOBO_DEV_TOOLS): stand-ins the control center shows instead of live state, so
// its states can be put on screen for screenshots without pairing a headset or leaving unsynced WeRead
// progress on an account. Display only: nothing connects, nothing is queued. Release builds compile
// the stand-ins out (every query answers "live").
//
//   CMD:CC:HEADSET:<name> / CMD:CC:HEADSET:OFF   the headset tile (and the card's chip) show <name> connected
//   CMD:CC:NOTICE:LOGIN|FAILED|PENDING:<n>|OFF    the WeRead notice line in that state
namespace ccpreview {

enum class Notice : int8_t { Live = -1, Login, Failed, Pending };

// False on a malformed argument.
bool command(const char* arg);
// Changes with every command (the control center repaints when it moves).
uint32_t revision();
// The stand-in headset name, or nullptr (live).
const char* headset();
// The stand-in notice (Live: the real sync state) and its count for Pending.
Notice notice(uint32_t& pending);

}  // namespace ccpreview
