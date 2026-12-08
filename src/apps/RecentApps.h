#pragma once

#include <cstddef>

// The apps opened most recently (the Today page's 最近应用 module), newest
// first, at most kMax ids. Every launch goes through apps::makeAppActivity,
// which records it here. Kept in RAM and written to
// /.bobo/recent_apps.json a moment after the order last changed
// (tick()), so a burst of launches costs one SD write and reopening the front
// app costs none.
namespace apps::recent {

constexpr size_t kMax = 8;
// apps::validId caps an id at 48 characters.
constexpr size_t kIdCap = 49;

// Moves `id` to the front.
void touch(const char* id);
// The index-th most recent id (0 = newest); false past the end.
bool at(size_t index, char (&out)[kIdCap]);
// Main loop: writes a pending change once it has settled.
void tick();

}  // namespace apps::recent
