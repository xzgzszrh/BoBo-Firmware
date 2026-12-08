// Built-in font IDs. The UI ids keep the values the former generator
// (build-font-ids.sh) hashed from the old UI font files.
#pragma once

#define UI_10_FONT_ID (1322569422)
#define UI_12_FONT_ID (1831230762)
#define SMALL_FONT_ID (1465627787)
#define CJK_UI_8_FONT_ID (0x434A4B08)
#define CJK_UI_10_FONT_ID (0x434A4B0A)
#define CJK_UI_12_FONT_ID (0x434A4B0C)
// Digits-only thin faces (Noto Sans SC Light: space, 0-9 : . % / - + U+00B7) for
// big numerals. Same ids on both boards; the
// face size is per board (BuiltinFonts.cpp).
#define DIGITS_DATE_FONT_ID (0x44494744)  // "DIGD"
#define DIGITS_STAT_FONT_ID (0x44494753)  // "DIGS"

// Font ID 0 is reserved as the "not found" sentinel.
// Guard against any hash accidentally producing 0.
static_assert(UI_10_FONT_ID != 0, "Font ID collision with sentinel");
static_assert(UI_12_FONT_ID != 0, "Font ID collision with sentinel");
static_assert(SMALL_FONT_ID != 0, "Font ID collision with sentinel");
static_assert(DIGITS_DATE_FONT_ID != 0, "Font ID collision with sentinel");
static_assert(DIGITS_STAT_FONT_ID != 0, "Font ID collision with sentinel");
static_assert(DIGITS_DATE_FONT_ID != DIGITS_STAT_FONT_ID, "Digits font IDs must differ");
