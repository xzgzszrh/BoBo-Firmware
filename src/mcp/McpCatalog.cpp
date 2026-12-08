#include "McpCatalog.h"

#include <bobo/log.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>

#include <cstring>

#include "McpService.h"
#include "ai/VoiceTools.h"

namespace mcp {

Catalog::Catalog() = default;
Catalog::~Catalog() = default;

void Catalog::build() {
  list_ = std::make_shared<ToolList>();
  targets_.clear();
  size_t count = 0;
  const voice::Tool* all = voice::tools(count);
  for (size_t i = 0; i < count; ++i) {
    if (!all[i].available()) continue;
    Tool tool;
    tool.name = all[i].name;
    tool.description = all[i].description ? all[i].description : "";
    tool.schema = all[i].parameters ? all[i].parameters : R"({"type":"object","properties":{}})";
    list_->tools.push_back(std::move(tool));
    targets_.emplace_back(all[i].name);
  }
  LOG_INF("MCP", "%u device tools", static_cast<unsigned>(list_->tools.size()));
}

bool Catalog::call(const char* name, JsonObjectConst args, std::string& out, const uint32_t /*timeoutMs*/) {
  for (const auto& target : targets_) {
    if (target != name) continue;
    const bool ok = voice::callTool(target.c_str(), args, out);
    if (out.empty()) out = ok ? "{}" : R"({"error":"tool failed"})";
    LOG_INF("MCP", "tool completed (ok=%d, bytes=%u)", ok, static_cast<unsigned>(out.size()));
    return ok;
  }
  out = R"({"error":"unknown tool"})";
  return false;
}

void forgetRemoteTools(const std::string& /*appId*/) { invalidateCatalog(); }

}  // namespace mcp
