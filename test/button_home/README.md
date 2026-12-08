# Button-board home previews (host)

Renders `TodayHomeUi::drawButtonHome` (the six-key home of the JianShu Y1 and
E39P1) to PNG on a PC, one image per state, at each board's logical size:
760×568 for the Y1 and 552×768 portrait for the E39P1.

    python test/button_home/restore_fonts.py   # once: puts the old bitmap UI faces in lib/EpdFont/builtinFonts
    python test/button_home/run_tests.py <output-dir>

Requires the ArduinoJson copy the app build already installed under
`.pio/libdeps/` and the same C++20 toolchain test/today_ui uses (g++ here, or
WSL Ubuntu on Windows).

`restore_fonts.py` recreates `lib/EpdFont/builtinFonts/bobo_ui_{8,10,12}.h` from
the last commit that still carried the bitmap UI faces (the firmware has since
moved to the embedded TrueType face, so these are only for the host renderer).
Text metrics are therefore those of the old faces, not the TTF ones: the
previews are for layout, not for judging exact glyph widths.
