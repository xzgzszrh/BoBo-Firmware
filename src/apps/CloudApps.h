#pragma once

#include <ArduinoJson.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "mcp/McpTool.h"

// Apps whose tools run in BoBo Cloud (docs/apps-platform.md, "Cloud apps"):
// the connections the user set up on the BoBo website, and tool calls made
// through the cloud for the app's screens. Calls that touch the network block
// for up to ~35 s: run them on a worker task, never on the UI or render task.
namespace apps::cloud {

enum class Status : uint8_t { Ready, NeedsSetup, AuthRequired, Error, Disabled, Missing };

struct Tool {
  mcp::PsramString name;  // full cloud name, "<prefix>_<tool>"
  mcp::PsramString description;
  mcp::PsramString schema;  // inputSchema as JSON text
};

struct Connection {
  std::string id;
  std::string app;  // store app id, empty for remote MCP connections
  std::string name;
  std::string prefix;
  std::string manageUrl;
  bool remote = false;
  bool enabled = true;
  Status status = Status::Error;
  std::vector<Tool, mcp::PsramAllocator<Tool>> tools;  // only when Ready

  const Tool* tool(const std::string& name) const;
};

struct Snapshot {
  std::vector<Connection> connections;
  std::string addUrl;
  uint32_t fetchedMs = 0;

  // The connection whose "app" is the installed app's id.
  const Connection* forApp(const std::string& appId) const;
};
using SnapshotPtr = std::shared_ptr<const Snapshot>;

enum class ListOutcome : uint8_t { Ok, Offline, NotBound, Failed };

// GET /apps/cloud, published as the new cached() snapshot on success.
ListOutcome refresh(SnapshotPtr& out);
// The last successful refresh (any task), or null.
SnapshotPtr cached();

Status parseStatus(const char* status);
// User-facing status line (tr()).
const char* statusText(Status status);
// Where the user adds `appId` on the website: addUrl?app=<id>.
std::string addUrlFor(const Snapshot& snapshot, const std::string& appId);
// "<prefix>_<tool>" unless `tool` already carries the prefix.
std::string fullToolName(const std::string& prefix, const std::string& tool);
// BoBo's own read-only tools ("bobo.places_list", "bobo.weather_get"): a ui.json
// names them with this prefix and they are sent as they are, never with the
// app prefix (bobo-cloud docs/API.md 6.10; the cloud refuses write tools).
constexpr const char* kBuiltinToolPrefix = "bobo.";
bool isBuiltinTool(const std::string& tool);

// --- tool calls ----------------------------------------------------------

enum class CallError : uint8_t {
  None,
  Offline,        // no network / transport failure
  NotBound,       // the device has no BoBo account
  NotConfigured,  // unknown_tool: the app is not added or not set up in the cloud
  AuthRequired,   // the connection's OAuth expired
  RateLimited,
  ToolFailed,  // the tool ran and reported an error (message set)
  Failed,      // any other server error
};

// A tool result: parsed JSON when the text is JSON, otherwise the text.
struct Result {
  Result();
  JsonDocument json;
  mcp::PsramString text;
  bool isJson = false;
  bool truncated = false;
};
using ResultPtr = std::shared_ptr<const Result>;

struct CallOutcome {
  ResultPtr result;  // on success
  CallError error = CallError::None;
  std::string message;  // server message for ToolFailed and errors
};

// POST /apps/call. `argsJson` is a JSON object, `selectJson` a JSON array of
// dot paths or empty.
CallOutcome call(const std::string& tool, const std::string& argsJson, const std::string& selectJson);
// Wraps `text` as a Result (JSON parsed when it is JSON).
ResultPtr makeResult(const char* text, size_t len, bool truncated);
// User-facing error line (tr()).
const char* errorText(CallError error);

}  // namespace apps::cloud
