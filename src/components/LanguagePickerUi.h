#pragma once

#include <I18n.h>

#include "components/themes/BaseTheme.h"

class GfxRenderer;

// The language list of the first-run guide's first page and of 设置 › 语言: one
// card, a row per language with its name and a greeting written in that
// language (whatever the interface's is), and a radio on the right, filled for
// the one in use.
namespace langui {

constexpr int kCount = 3;

// Top to bottom: 简体中文, 繁體中文, English.
Language at(int index);
// The row of `language`; -1 when it is not listed.
int indexOf(Language language);
// One row's height (the card is kCount of them).
int rowHeight();
// The card and its rows from (area.x, area.y), area.width wide; `selected` is the
// filled radio. rows[i] gets row i's rect (the tap targets) when given.
void draw(const GfxRenderer& r, const Rect& area, int selected, Rect* rows = nullptr);

}  // namespace langui
