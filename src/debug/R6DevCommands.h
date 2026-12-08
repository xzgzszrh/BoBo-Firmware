#pragma once

// Development-only serial commands (see R6DevCommands.cpp). Dev builds only.
class GfxRenderer;
class MappedInputManager;
namespace r6dev {
void goAi(const char* arg, GfxRenderer& renderer, MappedInputManager& input);  // GO_AI:<page>
void goVcom(GfxRenderer& renderer, MappedInputManager& input);                 // GO_VCOM
void aiKey(const char* arg);  // AIKEY:<arg>
void pet(const char* arg);    // PET:<arg>
void checkinTouch();          // CHECKIN_TOUCH
void timeSeed(const char* arg);  // TIME_SEED:<epoch>
}  // namespace r6dev
