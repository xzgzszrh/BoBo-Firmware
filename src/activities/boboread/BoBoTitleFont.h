#pragma once

class GfxRenderer;

// BoBo阅读's large page titles (主页 / 书库 / 搜索 / 设置, UI.md 3.1): BoBo 宋体 at
// 17 pt (S3) / 23 pt (Plus), drawn through the UI_12 face's FreeType face
// (TtfEpdFont::shareFacesFrom): no second face, only a small PSRAM glyph arena
// for the few title characters. Built when BoBo阅读 opens, released when it
// closes. BoBoLite (no PSRAM) and a failed load fall back to UI_12.
namespace boboread {
// Under the caller's render lock (registering a face while the render task
// draws would race the renderer's font tables).
void attachTitleFont(GfxRenderer& renderer);
void releaseTitleFont(GfxRenderer& renderer);
// The title face's id, UI_12_FONT_ID while it is not loaded.
int titleFont();
}  // namespace boboread
