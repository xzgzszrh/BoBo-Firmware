#pragma once

// The first-boot guide: language, the AI key, capsules, apps as the AI's
// abilities, Wi-Fi and the BoBo account, the AI service (OnboardingActivity).
namespace onboarding {

// True on a device that has not seen this firmware's guide: a new device, or
// the first start after an update whose guide shows something new (its version
// is above the one stored). Every user sees it once, set up or not: the Wi-Fi and
// account steps show what is done already.
bool needed();

// Replaces the current screen with the guide, from the language step. Ending
// or skipping it (跳过, a long Back) marks the guide done (NVS) and goes Home;
// a sleep on it does not, so it shows again after the wake.
void start();

// The same guide (from the language step too), opened by hand (设置 › 系统 ›
// 新手引导) over the current page; Back on its first step returns there. Ending
// or skipping it goes Home too; the stored version keeps its meaning.
void replay();

// The guide was finished or skipped: it is not shown at boot again (NVS: the
// done flag and this firmware's guide version).
void markDone();
// The guide version this device has seen (0: none); GUIDE:STATE.
int seenVersion();

// Serial debugging (GUIDE:STATE / GUIDE:RESET): the stored flag as it is, and clearing it.
bool doneStored();
void clearDone();

}  // namespace onboarding
