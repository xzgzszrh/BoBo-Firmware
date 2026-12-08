#pragma once

#include "ReaderThemes.h"

// The reader's three 自定义 theme slots and the light / night mode a theme took over
// (sdpaths::kReaderThemesFile, JSON). Read once on first use; saved on every change. Loop task only.
namespace readerthemes::store {

// The slots (kSlots), loaded on first use.
Slot* slots();
Restore& restore();
bool save();

// A slot's name as shown: its own, else 自定义一 / 二 / 三.
const char* displayName(int slot);

}  // namespace readerthemes::store
