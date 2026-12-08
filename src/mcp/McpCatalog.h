#pragma once

#include <ArduinoJson.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "McpTool.h"

namespace mcp {

// The tools the device itself offers the voice assistant: the ones that read
// or change the hardware (status, volume, frontlight, recent books).
//
// Apps' tools (their mcp.json) no longer run here: BoBo Cloud hosts them for
// the user's account and serves the same tools to both voice routes (the
// StepFun gateway merges them into the session, the Xiaozhi agent gets them
// over its own MCP endpoint). Apps on the device only provide their UI.
//
// Owned by mcp::Service, which builds and calls it on its own task only;
// nothing here is thread-safe except the published ToolList, which is
// immutable.
class Catalog {
 public:
  Catalog();
  ~Catalog();
  void build();
  // The tools as an immutable snapshot other tasks may keep (after build()).
  ToolListPtr toolList() const { return list_; }
  // Kept for mcp::Service: device tools never need a retry.
  bool incomplete() const { return false; }
  // Runs tool `name` and puts its result (or an error) into `out` as text for
  // the model.
  bool call(const char* name, JsonObjectConst args, std::string& out, uint32_t timeoutMs = 30000);

 private:
  std::shared_ptr<ToolList> list_;
  std::vector<std::string> targets_;  // device tool name per list entry
};

// bobo_mcp_refresh() for ELF apps: their tools live in the cloud now, so this
// only marks the catalog out of date.
void forgetRemoteTools(const std::string& appId);

}  // namespace mcp
