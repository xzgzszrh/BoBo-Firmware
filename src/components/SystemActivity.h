#pragma once
#include <cstddef>
namespace SystemActivity {
// Active work only. No I/O, allocation, history or pending/error states.
bool text(char* output, size_t size);
}  // namespace SystemActivity
