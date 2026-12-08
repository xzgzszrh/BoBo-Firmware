#include "HalBuiltinFont.h"

// Written before every build from assets/fonts/BoBoSerifSC-Base.ttf by
// scripts/embed_base_font.py (gitignored, like the other *.generated.h).
#include "BoBoBaseFont.generated.h"

static_assert(kBoBoBaseFontSize > 12 && kBoBoBaseFontSize + 1 == sizeof(kBoBoBaseFontBytes),
              "the embedded base font is missing or truncated");

bool HalBuiltinFont::begin() { return true; }

const uint8_t* HalBuiltinFont::data() { return reinterpret_cast<const uint8_t*>(kBoBoBaseFontBytes); }

uint32_t HalBuiltinFont::size() { return kBoBoBaseFontSize; }
