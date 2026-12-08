#pragma once

#include <esp_heap_caps.h>

#include <cstddef>
#include <cstdlib>
#include <memory>
#include <new>
#include <string>
#include <vector>

#include "util/PsramString.h"

namespace mcp {

// The tool list stays cached for the whole uptime (mcp::Service), and its
// descriptions and schemas run to tens of KB: keep them in PSRAM so they do
// not take internal RAM that TLS needs.
template <typename T>
using PsramAllocator = psram::Allocator<T>;
using PsramString = psram::String;

struct Tool {
  PsramString name;  // as offered to the model
  PsramString description;
  PsramString schema;  // JSON Schema text of the arguments object
};

using ToolVector = std::vector<Tool, PsramAllocator<Tool>>;

// An immutable snapshot of the catalog's tools. Shared between tasks with
// std::shared_ptr: a rebuild publishes a new list and never edits one that
// someone may still be reading.
struct ToolList {
  ToolVector tools;
};

using ToolListPtr = std::shared_ptr<const ToolList>;

}  // namespace mcp
