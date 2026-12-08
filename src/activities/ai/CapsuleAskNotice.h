#pragma once

class GfxRenderer;

// A2-2: the light notice of a new question of BoBo's. When a planner-table sync brings an item
// that now waits for the user (turn = me, agent::secretary::takeNewQuestions), one popup
// 「BoBo 胶囊请求您的回答」 goes over the page in front and is repainted away after a moment.
// It never interrupts: it waits until a system prompt may show (ActivityManager::
// canShowSystemPrompt: home or a top-level tab, no reader on the stack, nothing busy). The
// question itself is on the Today page (an event row) and in 事项 (待你回答).
namespace capsuleask {

// Main loop, every pass. True while the popup is up (the device stays awake that long).
bool tick(GfxRenderer& renderer);

}  // namespace capsuleask
