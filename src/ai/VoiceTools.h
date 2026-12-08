#pragma once

#include <ArduinoJson.h>

#include <cstddef>
#include <string>

namespace voice {

// Device functions the voice agents may call: MCP tools on the xiaozhi route
// ("self." + name), function tools on StepFun realtime. Calls run on the
// assistant task.
struct Tool {
  const char* name;         // [a-z_]: valid as an OpenAI-style function name
  const char* description;  // for the model
  const char* parameters;   // JSON Schema of the arguments object
  // Fills `result` (sent back to the model as JSON); false marks a failed call.
  bool (*call)(JsonObjectConst args, JsonDocument& result);
  // Whether this board has the hardware behind the tool; null means always.
  bool (*supported)() = nullptr;

  // Only available tools are offered to the model.
  bool available() const { return !supported || supported(); }
};

const Tool* tools(size_t& count);

// Runs tool `name` and serializes its result (or an error) into `out`.
bool callTool(const char* name, JsonObjectConst args, std::string& out);

}  // namespace voice
