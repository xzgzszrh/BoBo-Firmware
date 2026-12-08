#pragma once

class GfxRenderer;

// Registers the flash-resident reader and UI fonts with the renderer, plus the
// CJK fallbacks for the UI and default reader faces.
void registerBuiltinFonts(GfxRenderer& renderer);

// The SD system font (BoBo 宋体, the same design as the embedded base) as the UI
// faces' per-glyph fallback: a character the base lacks (GB2312 level 2, Roman
// numerals...) draws from it at the UI size, created on its first miss. `read`
// streams the file (FtFont::ReadFn); nullptr detaches it (SdCardFontSystem).
using UiFallbackRead = unsigned long (*)(void* ctx, unsigned long offset, unsigned char* buffer, unsigned long count);
void setUiSystemFallback(UiFallbackRead read, void* ctx, unsigned long fileSize);

// The built-in UI face behind SMALL / UI_10 / UI_12 (nullptr when it did not
// load): a page that sets another size of the same design draws it through
// this face's FreeType face (TtfEpdFont::shareFacesFrom) instead of opening one.
class TtfEpdFont;
TtfEpdFont* builtinUiFont(int fontId);
